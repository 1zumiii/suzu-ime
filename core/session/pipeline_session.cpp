#include "session/pipeline_session.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <mutex>
#include <optional>
#include <unordered_set>
#include <utility>
#include <vector>

#include "addons/addon_util.h"
#include "addons/cold_word_drop.h"
#include "logic/recent_words.h"
#include "logic/rerank_filter.h"
#include "logic/rerank_processor.h"
#include "logic/runtime_overrides.h"
#include "logic/switch_key.h"
#include "pipeline/formula_step.h"
#include "pipeline/recent_filter.h"
#include "pipeline/rerank_ledger.h"
#include "pipeline/runner.h"
#include "session/commit_aware_host.h"
#include "session/lunar.h"
#include "session/tool_name.h"

namespace suzu::session {

using input::Candidate;
using input::Output;
using logic::Cand;
using pipeline::Entry;

namespace {

constexpr int kEditModifiers = input::kControl | input::kAlt | input::kSuper;
constexpr size_t kHistory = 20;                  // 与 Rime 的上屏记录条数相同

const char * type_of(Candidate::Kind k) {
    switch (k) {
    case Candidate::Kind::Word: return "phrase";
    case Candidate::Kind::UserWord: return "user_phrase";
    case Candidate::Kind::Sentence: return "sentence";
    case Candidate::Kind::Completion:
    case Candidate::Kind::TableMore: return "completion";
    case Candidate::Kind::Table: return "table";
    case Candidate::Kind::UserTable:
    case Candidate::Kind::Made: return "user_table";
    case Candidate::Kind::Symbol: return "punct";
    default: return "tool";
    }
}

// 业务层按 Rime 的写法认按键：Control+j、BackSpace、a
std::string key_repr(int code, int mods) {
    static const std::map<int, const char *> kNames = {
        {input::kSpace, "space"}, {input::kBackspace, "BackSpace"}, {input::kTab, "Tab"}, {input::kReturn, "Return"},
        {input::kEscape, "Escape"}, {input::kHome, "Home"}, {input::kLeft, "Left"}, {input::kUp, "Up"}, {input::kRight, "Right"},
        {input::kDown, "Down"}, {input::kPageUp, "Page_Up"}, {input::kPageDown, "Page_Down"}, {input::kEnd, "End"},
        {input::kKeypadEnter, "KP_Enter"}, {input::kDelete, "Delete"}, {input::kShiftL, "Shift_L"}, {input::kShiftR, "Shift_R"},
        {input::kCapsLock, "Caps_Lock"}};
    std::string s;
    if (mods & input::kRelease) s += "Release+";
    if (mods & input::kShift) s += "Shift+";
    if (mods & input::kControl) s += "Control+";
    if (mods & input::kAlt) s += "Alt+";
    if (mods & input::kSuper) s += "Super+";
    const auto it = kNames.find(code);
    if (it != kNames.end()) return s + it->second;
    if (code > 0x20 && code < 0x7f) return s + static_cast<char>(code);
    char b[16];
    std::snprintf(b, sizeof b, "0x%04x", static_cast<unsigned>(code));
    return s + b;
}

}  // namespace

struct PipelineSession::Impl final : input::Extension {
    // 业务层看到的会话
    struct Host : logic::SessionHost {
        Impl * s;
        explicit Host(Impl * impl) : s(impl) {}
        std::string schema_id() const override { return s->env.schema_id; }
        const logic::ConfigReader & config() const override { return *s->env.config; }
        bool get_option(const std::string & n) const override { return s->option(n); }
        void set_option(const std::string & n, bool v) override { s->change_option(n, v); }
        void set_property(const std::string & n, const std::string & v) override { if (s->env.property) s->env.property(n, v); }
        std::string input() const override { return s->session.code(); }
        std::vector<logic::CommitRecord> commit_history() const override { return s->history; }
        std::optional<std::string> commit_text() const override { return s->session.preview(); }
        std::string confirmed_text() const override { return s->session.picked_text(); }
        std::string user_dir() const override { return s->env.user_dir; }
        std::string shared_dir() const override { return s->env.shared_dir; }
        std::optional<std::string> reverse_lookup(const std::string & dict, const std::string & ch) override {
            if (dict == "lua/lunar.db") return lunar_info(ch);
            if (dict != s->dict_name || !s->env.tables) return std::nullopt;
            std::string r = s->env.tables->readings(ch);
            return r.empty() ? std::nullopt : std::optional<std::string>(std::move(r));
        }
        std::vector<std::string> dict_lookup_texts(const std::string & schema, const std::string & code, int limit) override {
            return s->env.tables ? s->env.tables->by_parts(schema, code, static_cast<size_t>(std::max(0, limit))) : std::vector<std::string>();
        }
        std::vector<Cand> query(const std::string & code, logic::QuerySegment, int max_scan, bool & ok) override {
            std::vector<Cand> out;
            for (auto & c : s->session.lookup(code, 0, static_cast<size_t>(std::max(0, max_scan)))) {
                Cand k;
                k.text = std::move(c.text);
                k.type = type_of(c.kind);
                k.end = c.end;
                k.base = logic::BaseScore{c.score, c.slip, c.own};
                k.exact = c.exact;
                out.push_back(std::move(k));
            }
            ok = true;
            return out;
        }
        std::vector<ExactDictEntry> lookup_exact_phrase(const std::string & a, const std::string & b, int limit) override {
            std::vector<ExactDictEntry> out;
            std::vector<input::UserWords::Hit> user;
            s->core.words().lookup(a + " " + b, &user);
            for (const auto & u : user) out.push_back({u.text, std::nullopt, true, true});
            const input::WordIndex & lex = s->core.lexicon();
            const int x = lex.syllable_id(a), y = lex.syllable_id(b);
            if (x < 0 || y < 0) return out;
            const auto w = lex.words(lex.descend(lex.descend(lex.all_codes(), static_cast<uint16_t>(x)), static_cast<uint16_t>(y)));
            for (uint32_t i = 0; i < w.count && out.size() < static_cast<size_t>(std::max(0, limit)); i++) {
                std::string text = lex.word_text(w.begin + i);
                const auto same = std::find_if(out.begin(), out.end(), [&](const ExactDictEntry & e) { return e.text == text; });
                const double weight = std::log(std::max(1.0, static_cast<double>(lex.word_freq(w.begin + i))));
                if (same != out.end()) same->weight = weight;
                else out.push_back({std::move(text), weight, false, true});
            }
            return out;
        }
        std::optional<logic::BaseScore> base_score(const std::string & text) override {
            const auto r = s->session.resolve(text);
            return r ? std::optional<logic::BaseScore>({r->score, r->slip}) : std::nullopt;
        }
    };

    // 工具读的配置叠上设置应用的热更新
    struct Overlay final : logic::ConfigReader {
        const logic::ConfigReader * base = nullptr;
        std::unique_ptr<logic::OverlayConfigReader> over;
        const logic::ConfigReader & r() const { return over ? static_cast<const logic::ConfigReader &>(*over) : *base; }
        std::optional<bool> get_bool(const std::string & k) const override { return r().get_bool(k); }
        std::optional<int> get_int(const std::string & k) const override { return r().get_int(k); }
        std::optional<double> get_double(const std::string & k) const override { return r().get_double(k); }
        std::optional<std::string> get_string(const std::string & k) const override { return r().get_string(k); }
        std::vector<std::string> get_list(const std::string & k) const override { return r().get_list(k); }
        std::vector<std::string> get_keys(const std::string & k) const override { return r().get_keys(k); }
    };

    struct ToolSession final : Host {
        using Host::Host;
        const logic::ConfigReader & config() const override { return s->overlay; }
        bool get_option(const std::string & n) const override { return s->host->get_option(n); }
        std::optional<std::string> commit_text() const override { return s->host->commit_text(); }
    };

    struct Tools final : pipeline::ToolHost {
        Impl * s;
        ToolSession view;
        mutable pipeline::Item item;
        explicit Tools(Impl * impl) : s(impl), view(impl) {}
        logic::SessionHost & session() override { return view; }
        void commit_text(std::string_view text) override { s->tool_commit = std::string(text); }
        void set_input(std::string_view input) override { s->tool_input = std::string(input); }
        void clear_composition() override { s->tool_clear = true; }
        void refresh() override { s->tool_refresh = true; }
        const pipeline::Item * highlighted() const override {
            const size_t i = s->session.highlighted_index();
            if (i >= s->shown.size()) return nullptr;
            item.cand = s->shown[i].cand;
            item.origin = s->shown[i].origin;
            item.genuine = s->shown[i].genuine;
            return &item;
        }
        bool first_segment_has_tag(std::string_view tag) const override { return tag == (s->tag.empty() ? "abc" : s->tag); }
        // 数字后的分隔符由 input::Session 处理，送键的工具（digit_sep_cn）用不上
    };

    struct BaseSource final : pipeline::Source {
        Impl * s;
        explicit BaseSource(Impl * impl) : s(impl) {}
        std::vector<pipeline::Item> derived;         // 刚给出的候选派生出的 Emoji，倒序
        bool next(pipeline::Item & out) override {
            while (!derived.empty()) {
                out = std::move(derived.back());
                derived.pop_back();
                if (s->texts.insert(out.cand.text).second) return true;
            }
            const Candidate * c;
            do {                                     // 同一个词有几种读音或起止时只留最前面的
                if (!(c = s->base(s->base_pos))) return false;
            } while (!s->texts.insert(c->text).second && ++s->base_pos);
            out = {};
            out.cand = s->to_cand(*c, static_cast<int>(s->base_pos++));
            const Converter * emoji = s->env.tables && s->tag.empty() ? s->env.tables->emoji() : nullptr;
            if (!emoji || !s->option(emoji->option)) return true;
            for (auto & form : emoji->forms(c->text)) {
                if (form == c->text) continue;
                pipeline::Item e = out;
                e.origin = pipeline::Origin::Derived;
                e.genuine = c->text;
                e.cand.text = std::move(form);
                e.cand.type = "simplified";
                e.cand.comment.clear();
                e.cand.base.reset();
                derived.insert(derived.begin(), std::move(e));
            }
            return true;
        }
    };

    Impl(input::Core & c, logic::SessionState & st, Env e)
        : core(c), state(st), env(std::move(e)), session(c, this), tools_host(this), source(this) {
        overlay.base = env.config.get();
        dict_name = env.config->get_string("translator/dictionary").value_or("rime_ice");
        host = std::make_unique<CommitAwareHost>(std::make_unique<Host>(this));
    }

    void init() {
        logic::Shared & sh = logic::shared();
        try {
            proc = std::make_unique<logic::RerankProcessor>(*host, state, env.ai);
            proc->init();
            app = std::make_unique<logic::AppContext>(*host, state, env.ai);
            app->init();
            sh.overrides.refresh(env.user_dir);
            logic::OverlayConfigReader over(*env.config, sh.overrides.snapshot());
            const logic::RecentConfig rc = pipeline::read_recent_config(over);
            logic::PersonalPairs * pairs = nullptr;
            if (rc.pairs) {
                sh.pairs.init(env.user_dir + "/recent_pairs.tsv");
                pairs = &sh.pairs;
            }
            recent.init(env.user_dir + "/recent_words.tsv", rc, pairs);
            recent_ok = true;
        } catch (const std::exception &) {   // 与现有核心相同：组件初始化失败时只用基础候选
            proc.reset();
            app.reset();
            recent_ok = false;
        }
        const auto & cfg = *env.config;
        for (const auto & n : cfg.get_list("engine/filters")) {
            if (n == "suzu_native_slot@recent") {
                if (recent_ok) tools.add_filter(pipeline::make_recent_filter(*host, state, recent));
            } else if (auto name = tool_name(n, "filter")) {
                if (auto f = addons::make_filter(*name)) tools.add_filter(std::move(f));
                if (!cold && name->compare(0, 14, "cold_word_drop") == 0) cold = addons::make_cold_word_check(env.user_dir);
            }
        }
        for (const auto & n : cfg.get_list("engine/translators"))
            if (auto name = tool_name(n, "translator"))
                if (auto t = addons::make_translator(*name)) tools.add_translator(std::move(t));
        for (const auto & n : cfg.get_list("engine/processors"))
            if (auto name = tool_name(n, "processor"); name && *name != "digit_sep_cn")
                if (auto p = addons::make_processor(*name)) procs.push_back(std::move(p));
        refresh_tools();
    }

    // ---------------------------------------------------------------- 选项与配置
    bool option(const std::string & n) const {
        const auto & w = session.switches();
        if (n == "ascii_mode") return w.ascii;
        if (n == "ascii_punct") return w.ascii_punct;
        if (n == "full_shape") return w.full_shape;
        if (without_model && n == "ai_rerank") return false;
        const auto it = options.find(n);
        return it != options.end() && it->second;
    }
    Output change_option(const std::string & n, bool v) {
        const bool changed = option(n) != v;
        Output o = session.view();
        input::Switches w = session.switches();
        if (n == "ascii_mode" || n == "ascii_punct" || n == "full_shape") {
            (n == "ascii_mode" ? w.ascii : n == "ascii_punct" ? w.ascii_punct : w.full_shape) = v;
            if (changed) o = settle(session.set_switches(w));
        } else {
            options[n] = v;
            if (n == "ai_no_log") session.set_learning(!v);
            if (n == "ai_ctx_reset" && v) session.host_edit(input::HostEdit::Other);
        }
        if (changed) guarded([&] {
            if (proc) proc->on_option(n);
            if (app) app->on_option(n);
        });
        return o;
    }

    static std::string compact_of(std::string s) {
        s.erase(std::remove(s.begin(), s.end(), ' '), s.end());
        return s;
    }
    pipeline::InputView input_view(const std::string & raw) const { return {raw, compact, tools.config_gen(), segment}; }

    void refresh_tools() {
        logic::Shared & sh = logic::shared();
        const uint64_t ver = sh.overrides.refresh(env.user_dir);
        if (tools_ver && *tools_ver == ver) return;
        tools_ver = ver;
        overlay.over = std::make_unique<logic::OverlayConfigReader>(*env.config, sh.overrides.snapshot());
        read_hotkeys();
        ToolRules rules = read_tool_rules(overlay);
        core.set_rules(std::move(rules.recognizer), rules.aux_key);
        try {
            tools.reconfigure(tools_host, ++tools_gen);
            for (auto & p : procs) p->configure(tools_host);
        } catch (const std::exception &) {
            tools.clear_tools();
            procs.clear();
        }
        session.rekey();
    }

    template <class F> static void guarded(F && f) {
        try { f(); } catch (const std::exception &) {}
    }

    // ---------------------------------------------------------------- 候选
    Cand to_cand(const Candidate & c, int index) {
        Cand k;
        k.text = c.text;
        k.type = type_of(c.kind);
        k.start = session.start();
        k.end = c.end;
        k.src = index;
        k.exact = c.exact;
        using Kind = Candidate::Kind;
        k.latin = (c.kind == Kind::Table || c.kind == Kind::UserTable) && !c.word.code.empty() && c.word.code[0] == '/' && logic::has_letter(c.text) && !logic::mixes_letters(c.text);
        k.comment = c.comment;
        k.fixed = c.fixed;
        // 后一种是没打对的英文词原样留的一个，跟在纠正的词后面
        k.verbatim = (c.kind == Kind::UserWord && c.word.code.find('/') != std::string::npos) || (c.kind == Kind::TableMore && code_.compare(session.start(), std::string::npos, c.text) == 0);
        // 自定义短语由用户指定了位置；词典里的英文词正好打完又排在最前时，不让模型造的词挤掉
        lead_table = lead_table && !k.latin && (c.kind == Kind::Table || c.kind == Kind::UserTable);
        // 只看排在最前的几个，本来就排在后面的留在原处
        lead_latin = lead_latin && (c.kind == Kind::Table || c.kind == Kind::TableMore) && logic::has_letter(c.text);
        k.after_first = lead_latin && logic::yields_first(code_.size(), c.kind == Kind::Table, c.text);
        k.pinned = lead_table && !k.after_first;
        if (!c.word.code.empty() || c.kind == Kind::Table || c.kind == Kind::TableMore) k.base = logic::BaseScore{c.score, c.slip, c.own};
        if (!k.verbatim && !c.word.code.empty() && c.word.code[0] != '/') {
            const bool coded = c.kind == Kind::Table || c.kind == Kind::UserTable || c.kind == Kind::TableMore || c.kind == Kind::Made;   // 码表的：注释是还差哪几码
            if (c.kind != Kind::Sentence && !coded) k.comment = "［" + c.word.code + "］";   // 错音错字提示按读音查表，查不到会去掉
        }
        const std::string & code = code_;
        uint32_t p = static_cast<uint32_t>(k.start);
        for (uint32_t e : session.cuts_of(c)) {
            if (p > k.start) k.preedit += ' ';
            k.preedit.append(code, p, e - p);
            p = e;
        }
        if (k.preedit.empty() && c.end > k.start && c.end <= code.size()) k.preedit = code.substr(k.start, c.end - k.start);
        return k;
    }

    int latin() const override { return overlay.get_int("llm_rerank/mixed_mode").value_or(1); }
    bool fixes() const override { return overlay.get_bool("llm_rerank/typo").value_or(true); }
    bool scored() const override { return env.ai && option("ai_rerank") && env.ai->is_ready(); }

    // 上一次查询的候选全部作废。组合清空、转去选标点时也要调用，否则快捷键会作用到早已不在窗口里的词上
    void idle() override {
        base = nullptr;
        base_pos = tools_pos = head_pos = 0;
        source.derived.clear();
        lead_table = true;
        lead_latin = true;
        forms.clear();
        shown.clear();
        texts.clear();
        ledger.clear();
        filter.reset();
        head.clear();
    }
    void begin(Base b) override {
        idle();
        base = std::move(b);
        choice = {};
        code_ = session.code();
        const char aux = core.options().aux_key;
        tag = session.start() ? std::string() : core.options().recognizer.match(aux ? code_.substr(0, code_.find(aux)) : code_);
        compact = compact_of(code_);
        refresh_tools();
        if (session.by_table()) return;          // 码表的次序固定：不经过工具、重排与造词
        formula.begin(*host);
        segment = compact_of(code_.substr(session.start()));
        tools.begin(input_view(code_), source);
        auto f = std::make_shared<logic::RerankFilter>(*host, state, env.ai);
        try {
            head = ledger.resolve(f->begin([&]() -> std::optional<Cand> {
                pipeline::Item it;
                if (!pull(it)) return std::nullopt;
                return ledger.record(std::move(it));
            }));
            filter = std::move(f);
        } catch (const std::exception &) {       // 重排出错：已拉的候选原样输出，其余不过滤
            head = ledger.passthrough();
        }
        // Emoji 排在原词后面。重排把原词移到了它后面时，跟着移过去
        for (size_t i = head.size(); i-- > 0;) {
            if (head[i].origin != pipeline::Origin::Derived) continue;
            const auto at = head.begin() + static_cast<std::ptrdiff_t>(i);
            const auto own = std::find_if(at + 1, head.end(), [&](const Entry & e) { return e.cand.text == at->genuine; });
            if (own != head.end()) std::rotate(at, at + 1, own + 1);
        }
        addons::drop_cold_generated(head, cold, compact);
        pipeline::FormulaStep::Query q{code_, compact};
        q.caret_at_end = session.at_end();
        q.partly_picked = session.start() != 0;
        q.cold = cold;
        guarded([&] { formula.apply(head, q, *host, state, env.ai); });
    }

    bool pull(pipeline::Item & out) {
        if (tools.items().size() <= tools_pos && tools.fill(tools_pos + 1) <= tools_pos) return false;
        out = std::move(tools.items()[tools_pos++]);
        return true;
    }

    // 简繁转换只作用于展示与上屏的文字；工具、个人习惯、重排与学习用的始终是原来的文字
    const Converter * traditional() const {
        const Converter * t = env.tables ? env.tables->traditional() : nullptr;
        return t && option(t->option) && (tag.empty() || tag == "number" || tag == "gregorian_to_lunar") ? t : nullptr;
    }

    bool next(Item & out) override {
        if (!forms.empty()) {                    // 同一个字的另一种繁体写法
            out = forms.back();
            forms.pop_back();
            shown.push_back(shown.back());
            return true;
        }
        Entry e;
        if (session.by_table()) {
            const Candidate * c = this->base(base_pos);
            if (!c) return false;
            e.cand = to_cand(*c, static_cast<int>(base_pos));
            e.menu_index = static_cast<int>(base_pos++);
        } else if (head_pos < head.size()) {
            e = head[head_pos++];
        } else {
            for (;;) {
                pipeline::Item it;
                if (!pull(it)) return false;
                bool keep = true;
                if (filter) guarded([&] { keep = filter->keep_tail(it.cand); });
                if (!keep || formula.repeats(it.cand)) continue;
                const int src = it.cand.src;
                e = {std::move(it.cand), src, it.origin, std::move(it.genuine), {}, {}};
                break;
            }
        }
        out = {};
        out.base = e.menu_index;
        out.cand.text = e.cand.text;
        out.cand.comment = e.cand.comment;
        out.cand.end = static_cast<uint32_t>(e.cand.end);
        if (const auto * t = core.table(); t && session.borrowing() && out.cand.comment.empty()) out.cand.comment = t->hint(e.cand.text);   // 反查
        out.derived = e.origin == pipeline::Origin::Derived || e.cand.type == "formula";
        if (e.origin == pipeline::Origin::Tool && !e.cand.preedit.empty()) {   // 工具要求只显示编码的后一截
            const std::string code = code_.substr(session.start());
            const std::string & tail = e.cand.preedit;
            if (code.size() > tail.size() && !code.compare(code.size() - tail.size(), std::string::npos, tail))
                out.cand.hidden = static_cast<uint32_t>(code.size() - tail.size());
        }
        if (const Converter * t = traditional()) {
            const auto all = t->forms(e.cand.text);
            for (size_t i = all.size(); i-- > 0;) {
                forms.push_back(out);
                forms.back().cand.text = all[i];
                if (all[i] != e.cand.text) forms.back().cand.plain = e.cand.text;
            }
            if (!forms.empty()) { out = std::move(forms.back()); forms.pop_back(); }
        }
        shown.push_back(std::move(e));
        return true;
    }

    // ---------------------------------------------------------------- 选词与上屏
    // 一次上屏在业务层学到的。选择与让位在选词那一刻记下，最近用过与词对等回执；撤回时一起退回
    struct Learned {
        logic::CommitRecord rec;
        logic::RerankProcessor::Learned picked;
        bool no_log, pairs_off, recent_off;
        logic::RecentWords::Undo recent = {};
    };
    void picking(size_t index, const Candidate &) override {
        picked = index < shown.size() ? shown[index] : Entry{};
        if (!proc || index >= shown.size() || session.by_table()) return;
        logic::SelectQuery q;
        q.cand = shown[index].cand;
        q.input = session.code();
        q.selected_index = static_cast<int>(index);
        if (!history.empty()) q.last_commit = history.back();
        guarded([&] { proc->on_select(q); });
        choice = proc->take_learned();
    }

    void record(const std::string & text, const std::string & type) {
        if (!history.empty() && history.back().type == type && type != "thru") history.back().text += text;
        else history.push_back({text, type});
        if (history.size() > kHistory) history.erase(history.begin());
    }
    void notify_commit() {
        guarded([&] {
            if (proc) proc->on_commit();
            if (app) app->on_commit();
        });
    }
    void committing(const std::vector<Segment> & segments, const std::string & raw) override {
        bool fresh = true;                       // 不与上一次上屏的同类记录合并
        for (const auto & g : segments) {
            if (fresh) history.push_back({g.text, type_of(g.kind)});
            else record(g.text, type_of(g.kind));
            fresh = false;
        }
        if (!raw.empty()) history.push_back({raw, "raw"});
        while (history.size() > kHistory) history.erase(history.begin());
        const bool variant = segments.size() == 1 && raw.empty() && picked.cand.type == "formula";
        formula.committed(variant ? &picked : nullptr, *host, state);
        if (variant) {
            learn({picked.cand.text, "formula"});
        } else if (!segments.empty() && raw.empty()) {
            std::string text;
            bool sentence = segments.size() > 1;
            for (const auto & g : segments) { text += g.plain.empty() ? g.text : g.plain; sentence = sentence || g.kind == Candidate::Kind::Sentence; }
            const char * type = segments.back().kind == Candidate::Kind::Other ? "tool" : sentence ? "sentence" : type_of(segments.back().kind);
            learn({text, type});
        }
        notify_commit();
    }
    void learn(logic::CommitRecord r) {          // 能不能学由上屏这一刻决定。受限输入框里的文字不留到回执
        learned = Learned{std::move(r), std::exchange(choice, {}), option("ai_no_log"), option("suzu_pairs_off"), option("suzu_recent_off")};
        if (learned->no_log) learned->rec.text.clear();
    }
    void committed_punct(const std::string & text) override {
        record(text, "punct");
        notify_commit();
    }

    // 上屏的词等宿主回执再记
    Output settle(Output o) {
        if (!session.composing()) guarded([&] { formula.idle(*host, state); });
        if (o.commit_id && learned) {
            commits[o.commit_id] = std::move(*learned);
            if (commits.size() > 64) commits.erase(commits.begin());
        }
        learned.reset();
        return o;
    }
    int64_t undo_ms() const override { return proc ? proc->undo_seconds() * 1000 : Extension::undo_ms(); }
    void confirmed(uint64_t id) override {
        const auto it = commits.find(id);
        if (it == commits.end() || !recent_ok) return;
        Learned & l = it->second;
        guarded([&] {
            l.recent = recent.on_commit(l.rec, l.pairs_off, l.recent_off, l.no_log);
            if (!l.no_log && option("ai_no_log")) logic::shared().pairs.reset();   // 回执到时已换进受限输入框：词照记，但不能与那边的输入连起来
        });
    }
    void undone(uint64_t id) override {
        const auto it = commits.find(id);
        if (it == commits.end()) return;
        guarded([&] { recent.revert(it->second.recent); });
        guarded([&] { if (proc) proc->revise(it->second.picked); });
        commits.erase(it);
    }

    // ---------------------------------------------------------------- 按键
    // 置顶、隐藏、降频按拼音记，码表的候选用不上；以词定字只看文字
    bool usable(const pipeline::Processor & p) const { return !session.by_table() || std::string_view(p.name()) == "select_character"; }
    // 随时可按的快捷键，键位读设置；组合中另有删除候选
    struct Hotkey { addons::KeySpec key; const char * option; };
    std::vector<Hotkey> toggles;
    addons::KeySpec delete_key, ascii_key;
    void read_hotkeys() {
        const auto spec = [&](const char * path, const char * def) {
            const auto k = addons::parse_key_spec(overlay.get_string(path).value_or(def));
            const bool fkey = k.keycode >= 0xffbe && k.keycode <= 0xffc9;   // 单独的字母、方向键等不能当快捷键
            return (k.mask & kEditModifiers) || fkey ? k : addons::KeySpec{};
        };
        toggles = {{spec("key_binder/toggle_ascii_punct", "Control+Shift+3"), "ascii_punct"},
                   {spec("key_binder/toggle_traditionalization", "Control+Shift+4"), "traditionalization"},
                   {spec("key_binder/toggle_ai_rerank", "Control+Shift+5"), "ai_rerank"},
                   {spec("key_binder/toggle_full_shape", ""), "full_shape"}};
        // 切换中英：单独的修饰键由会话判断短按，其余是普通的快捷键
        const std::string sw = overlay.get_string(logic::kSwitchKeyPath).value_or(logic::kSwitchKeyDefault);
        ascii_key = spec(logic::kSwitchKeyPath, "");
        const bool lone = logic::lone_switch_key(sw);
        // 留空的、写错的、这一端不支持的（从别的设备带来的）按默认，免得没有键可以切回中文
        session.set_switch_key(ascii_key.valid ? 0 : lone && sw == "Control" ? input::kControl : lone && sw == "Alt" ? input::kAlt : input::kShift);
        delete_key = spec("key_binder/delete_candidate", "Control+Delete");
    }
    // 与下面 hotkey()、key() 里实际收下的键一致，宿主据此预判
    void bind(input::KeyPolicy & p) const override {
        std::vector<pipeline::KeyEvent> keys;
        for (const auto & t : toggles) if (t.key.valid) keys.push_back({t.key.keycode, t.key.mask});
        if (ascii_key.valid) keys.push_back({ascii_key.keycode, ascii_key.mask});
        const bool highlighted = session.highlighted() != nullptr;
        if (highlighted && delete_key.valid) keys.push_back({delete_key.keycode, delete_key.mask});
        if (session.spelling()) for (const auto & t : procs) if (usable(*t)) t->keys(highlighted, keys);
        for (const auto & k : keys) if (!k.release()) p.chords.push_back({k.keycode, k.mask});
    }
    std::optional<Output> hotkey(int code, int mods) {
        if (mods & input::kRelease) return std::nullopt;
        const pipeline::KeyEvent ev{code, mods};
        if (ascii_key.matches(ev)) {
            Output o = session.toggle_ascii();
            o.handled = true;
            return o;
        }
        for (const auto & t : toggles) {
            if (!t.key.matches(ev)) continue;
            Output o = change_option(t.option, !option(t.option));
            if (!session.code().empty()) o = session.refresh(session.view().view.query_id);
            o.handled = true;
            return o;
        }
        if (session.highlighted()) {
            if (delete_key.matches(ev)) return session.key(input::kDelete, input::kControl);
            if (addons::parse_key_spec("Control+Delete").matches(ev)) {   // 改了键：旧键吞掉，不删词
                Output o = session.view();
                o.handled = true;
                return o;
            }
        }
        return std::nullopt;
    }

    // 工具要求的动作在它返回之后一次做完
    std::optional<Output> apply_tool(pipeline::KeyResult r) {
        std::optional<Output> o;
        if (tool_commit) {
            history.push_back({*tool_commit, "raw"});
            notify_commit();
            o = session.commit_text(std::move(*tool_commit), tool_input.value_or(""));
        } else if (tool_input) {
            o = session.commit_text({}, *tool_input);
        } else if (tool_clear) {
            o = session.blur(input::Blur::Discard);
        } else if (tool_refresh) {
            o = session.refresh(session.view().view.query_id);
        }
        tool_commit.reset();
        tool_input.reset();
        tool_clear = tool_refresh = false;
        if (r != pipeline::KeyResult::Accepted) return std::nullopt;
        if (!o) o = session.view();
        o->handled = true;
        return o;
    }

    Output key(int code, int mods, bool skip_model) {
        refresh_tools();
        if (auto o = hotkey(code, mods)) return settle(std::move(*o));
        logic::KeyInfo k;
        k.repr = key_repr(code, mods);
        k.release = (mods & input::kRelease) != 0;
        k.ctrl = (mods & input::kControl) != 0;
        k.alt = (mods & input::kAlt) != 0;
        k.keycode = code;
        guarded([&] {
            logic::KeyResult r = logic::KeyResult::Noop;
            if (proc) r = proc->process_key(k);
            if (r == logic::KeyResult::Noop && app) r = app->process_key(k);
            if (r == logic::KeyResult::Rejected && app) app->on_edit();   // 编辑键归应用：宿主上文的快照作废
        });
        if (session.spelling()) {                // 选标点、暂存分隔符时没有词可删可置顶，按键全归会话
            const std::string raw = session.code();
            const pipeline::InputView in = input_view(raw);
            pipeline::KeyResult r = pipeline::KeyResult::Noop;
            guarded([&] {
                for (auto & p : procs) if (usable(*p) && (r = p->process({code, mods}, in, tools_host)) != pipeline::KeyResult::Noop) break;
            });
            if (auto o = apply_tool(r)) return settle(std::move(*o));
        }
        without_model = skip_model;              // 只管接下来这次查询，上面记上文的部分照常
        Output o = session.key(code, mods);
        without_model = false;
        if (!o.handled && !(mods & (input::kRelease | kEditModifiers))) {      // 交给应用的键：与 Rime 相同地影响上屏记录
            if (code == input::kBackspace || code == input::kReturn) history.clear();
            else if (code >= 0x20 && code < 0x7f) record(std::string(1, static_cast<char>(code)), "thru");
        }
        return settle(std::move(o));
    }

    Output act(uint64_t token, int index, const std::string & action) {
        Output o = session.highlight(token, index);
        const size_t at = session.highlighted_index();
        if (!o.handled || !session.spelling() || (at < shown.size() && shown[at].cand.type == "formula")) { o.handled = false; return o; }
        const std::string raw = session.code();
        pipeline::KeyResult r = pipeline::KeyResult::Noop;
        guarded([&] {
            for (auto & p : procs)
                if (usable(*p) && (r = p->action(action, input_view(raw), tools_host)) == pipeline::KeyResult::Accepted) break;
        });
        if (auto done = apply_tool(r)) return *done;
        o.handled = false;
        return o;
    }

    input::Core & core;
    logic::SessionState & state;
    Env env;
    Overlay overlay;
    std::string dict_name;
    std::map<std::string, bool> options;
    bool without_model = false;          // 正在做一次不问模型的查询
    std::vector<logic::CommitRecord> history;
    std::unique_ptr<CommitAwareHost> host;
    input::Session session;
    std::unique_ptr<logic::RerankProcessor> proc;
    std::unique_ptr<logic::AppContext> app;
    logic::RecentWords recent;
    bool recent_ok = false;
    std::optional<Learned> learned;
    std::map<uint64_t, Learned> commits; // 最近的上屏，等着回执或撤回
    logic::RerankProcessor::Learned choice;   // 最近一次选词那一刻记下的

    Tools tools_host;
    pipeline::Pipeline tools;
    std::vector<std::unique_ptr<pipeline::Processor>> procs;
    std::optional<uint64_t> tools_ver;
    uint32_t tools_gen = 0;
    std::optional<std::string> tool_commit, tool_input;
    bool tool_clear = false, tool_refresh = false;

    // 本次查询
    Base base;
    BaseSource source;
    size_t base_pos = 0, tools_pos = 0, head_pos = 0;
    std::string code_, compact, segment, tag;     // segment：compact 去掉已选的部分； tag：编码匹配的识别规则；普通拼音为空
    std::vector<Item> forms;
    bool lead_table = true;              // 目前给出的都是文字表里正好打完的词
    bool lead_latin = true;              // 目前给出的都是含字母的文字表候选
    std::unordered_set<std::string> texts;
    pipeline::RerankLedger ledger;
    std::shared_ptr<logic::RerankFilter> filter;
    std::vector<Entry> head, shown;
    Entry picked;                        // 最近一次选中的
    pipeline::FormulaStep formula;
    addons::ColdWordCheck cold;
};

namespace {
std::unique_lock<std::recursive_mutex> lock() { return std::unique_lock<std::recursive_mutex>(logic::shared().mu); }
}  // namespace

PipelineSession::PipelineSession(input::Core & core, logic::SessionState & state, Env env) {
    const auto lk = lock();
    impl_ = std::make_unique<Impl>(core, state, std::move(env));
    impl_->init();
}
PipelineSession::~PipelineSession() {
    const auto lk = lock();
    if (impl_->proc) Impl::guarded([&] { impl_->proc->fini(); });
    if (impl_->state.formula_ctx.owner == impl_->host.get()) impl_->state.formula_ctx.clear();
    impl_.reset();
}
Output PipelineSession::key(int code, int mods, bool without_model) { const auto lk = lock(); return impl_->key(code, mods, without_model); }
Output PipelineSession::select(uint64_t t, int i) { const auto lk = lock(); return impl_->settle(impl_->session.select(t, i)); }
Output PipelineSession::highlight(uint64_t t, int i) { const auto lk = lock(); return impl_->session.highlight(t, i); }
Output PipelineSession::forget(uint64_t t, int i) { const auto lk = lock(); return impl_->session.forget(t, i); }
Output PipelineSession::act(uint64_t t, int i, const std::string & a) { const auto lk = lock(); return impl_->act(t, i, a); }
std::vector<std::pair<std::string, std::string>> PipelineSession::list(size_t start, size_t limit) { const auto lk = lock(); return impl_->session.list(start, limit); }
uint64_t PipelineSession::token_of(size_t index) { const auto lk = lock(); return impl_->session.token_of(index); }
Output PipelineSession::set_caret(uint32_t pos) { const auto lk = lock(); return impl_->session.set_caret(pos); }
Output PipelineSession::blur(input::Blur how) { const auto lk = lock(); return impl_->settle(impl_->session.blur(how)); }
Output PipelineSession::refresh(uint64_t id) { const auto lk = lock(); return impl_->session.refresh(id); }
Output PipelineSession::view() const { const auto lk = lock(); return impl_->session.view(); }
void PipelineSession::receipt(uint64_t id, bool ok) { const auto lk = lock(); impl_->session.receipt(id, ok); }
bool PipelineSession::option(const std::string & n) const {
    const auto lk = lock();
    if (n != logic::kCtrlSwitchOption) return impl_->host->get_option(n);
    if (!impl_->session.composing()) impl_->refresh_tools();   // 停在英文时没有按键会来读新设置
    return impl_->session.switch_key() == input::kControl;
}
bool PipelineSession::ascii_by_caps() const { const auto lk = lock(); return impl_->session.ascii_by_caps(); }
Output PipelineSession::set_option(const std::string & n, bool v) { const auto lk = lock(); return impl_->change_option(n, v); }
void PipelineSession::host_edit(logic::EditKey kind, int count) {
    const auto lk = lock();
    using logic::EditKey;
    impl_->session.host_edit(kind == EditKey::Backspace ? input::HostEdit::Backspace : kind == EditKey::Word ? input::HostEdit::Word
                             : kind == EditKey::Delete ? input::HostEdit::Delete : input::HostEdit::Other, count);
    Impl::guarded([&] {
        if (impl_->proc) impl_->proc->host_edit(kind, count);
        if (impl_->app) impl_->app->on_edit();
    });
}

}  // namespace suzu::session
