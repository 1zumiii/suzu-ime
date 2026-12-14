// 原生候选管线，说明见 session.h。
// 包含顺序：业务层头文件在前，rime_api.h 在后（它把 Bool/True/False 定义成宏）。
#include "native/session.h"

#include "suzu_core.h"

#include <algorithm>
#include <deque>
#include <exception>
#include <iterator>
#include <mutex>
#include <regex>
#include <vector>

#include "logic/recent_words.h"
#include "logic/rerank_filter.h"
#include "logic/rerank_processor.h"
#include "logic/runtime_overrides.h"
#include "logic/shared.h"
#include "logic/utf8.h"
#include "addons/addon_util.h"
#include "addons/cold_word_drop.h"
#include "native/ai_link.h"
#include "native/rime_cxx.h"
#include "pipeline/rerank_ledger.h"
#include "pipeline/runner.h"
#include "pipeline/stage.h"
#include "settings/pleroma.h"

#include <rime_api.h>

namespace suzu::input::native {

namespace {

using logic::Cand;

constexpr int kShift = 1 << 0, kControl = 1 << 2, kAlt = 1 << 3, kSuper = 1 << 26, kRelease = 1 << 30;

RimeApi * api() { return rime_get_api(); }

// 与 Lua 模式相同：同一进程里所有会话共用一份业务状态（原 logic_binding 的 Binding.state）
logic::SessionState & global_state() {
    static logic::SessionState s;
    return s;
}

bool plain_pinyin(const std::string & s) {   // Lua 的 code:match("^[a-z' ]+$")
    if (s.empty()) return false;
    for (char c : s)
        if (!((c >= 'a' && c <= 'z') || c == '\'' || c == ' ')) return false;
    return true;
}

logic::RecentConfig read_recent_config(const logic::ConfigReader & sc, const std::string & ns) {
    logic::RecentConfig cfg;
    cfg.window_sec = static_cast<int64_t>(sc.get_int(ns + "/window_hours").value_or(72)) * 3600;
    // 首位留给词库和 AI 排序：选错的词逃过撤回后若能排首位，按空格又会上屏，越用越靠前。旧设置里的 1 当 2 用
    cfg.idx = std::max(2, sc.get_int(ns + "/idx").value_or(2));
    cfg.max_boost = sc.get_int(ns + "/max_boost").value_or(2);
    cfg.scan = sc.get_int(ns + "/scan").value_or(40);
    cfg.min_count = sc.get_int(ns + "/min_count").value_or(1);
    cfg.max_records = sc.get_int(ns + "/max_records").value_or(3000);
    cfg.unified = sc.get_string("llm_rerank/ranker").value_or("") == "unified";
    cfg.pairs = sc.get_bool(ns + "/pairs").value_or(true);
    cfg.min_pair = sc.get_double(ns + "/min_pair").value_or(1.5);
    return cfg;
}

// 会话适配的外壳：Suzu 自己上屏时，上屏钩子期间 commit_text() 返回这次上屏的文字
// （Rime 上屏时先发通知、后清组合，钩子里读得到；这里照样提供）
class CommitAwareHost : public logic::SessionHost {
public:
    explicit CommitAwareHost(std::unique_ptr<logic::SessionHost> inner) : in_(std::move(inner)) {}
    std::optional<std::string> commit_override;

    std::string schema_id() const override { return in_->schema_id(); }
    const logic::ConfigReader & config() const override { return in_->config(); }
    bool get_option(const std::string & n) const override { return in_->get_option(n); }
    void set_option(const std::string & n, bool v) override { in_->set_option(n, v); }
    void set_property(const std::string & n, const std::string & v) override { in_->set_property(n, v); }
    std::string input() const override { return in_->input(); }
    std::vector<logic::CommitRecord> commit_history() const override { return in_->commit_history(); }
    std::optional<std::string> commit_text() const override {
        return commit_override ? commit_override : in_->commit_text();
    }
    std::string user_dir() const override { return in_->user_dir(); }
    std::string shared_dir() const override { return in_->shared_dir(); }
    bool is_weasel() const override { return in_->is_weasel(); }
    std::optional<std::string> reverse_lookup(const std::string & d, const std::string & ch) override {
        return in_->reverse_lookup(d, ch);
    }
    std::vector<Cand> query(const std::string & input, logic::QuerySegment seg, int max_scan, bool & ok) override {
        return in_->query(input, seg, max_scan, ok);
    }
    std::vector<std::string> dict_lookup_texts(const std::string & schema,
                                               const std::string & code,
                                               int limit) override {
        return in_->dict_lookup_texts(schema, code, limit);
    }

private:
    std::unique_ptr<logic::SessionHost> in_;
};

using pipeline::Entry;

constexpr const char * kToolFilter = "suzu_native_slot@filter:";
constexpr const char * kToolTranslator = "suzu_native_slot@translator:";
constexpr const char * kToolTranslatorV2 = "suzu_native_translator@";
constexpr const char * kToolProcessor = "suzu_native_slot@processor:";
constexpr const char * kToolProcessorV2 = "suzu_native_processor@";

bool starts_with(const std::string & s, const char * p, std::string & rest) {
    const size_t n = std::char_traits<char>::length(p);
    if (s.compare(0, n, p) != 0) return false;
    rest = s.substr(n);
    return true;
}

// UTF-8 文字在 UTF-16 里占几个码元（前端的光标与选区按 UTF-16 计）
int32_t utf16_units(const std::string & s, int bytes) {
    int32_t n = 0;
    const size_t limit = std::min(s.size(), static_cast<size_t>(std::max(bytes, 0)));
    for (size_t i = 0; i < limit; i++) {
        const unsigned char b = static_cast<unsigned char>(s[i]);
        if ((b & 0xC0) == 0x80) continue;
        n += (b >= 0xF0) ? 2 : 1;
    }
    return n;
}

std::string compact(const std::string & in) {
    std::string out;
    out.reserve(in.size());
    for (char c : in)
        if (c != ' ') out.push_back(c);
    return out;
}

}  // namespace

struct NativeSession::Impl {
    // 工具读的配置：方案配置叠上设置应用写的热更新覆盖层（ime-133），其余照会话适配
    struct ToolSession : logic::SessionHost {
        Impl * s = nullptr;
        std::unique_ptr<logic::OverlayConfigReader> cfg;
        logic::SessionHost & in() const { return *s->host; }
        std::string schema_id() const override { return in().schema_id(); }
        const logic::ConfigReader & config() const override {
            return cfg ? static_cast<const logic::ConfigReader &>(*cfg) : in().config();
        }
        bool get_option(const std::string & n) const override { return in().get_option(n); }
        void set_option(const std::string & n, bool v) override { in().set_option(n, v); }
        void set_property(const std::string & n, const std::string & v) override { in().set_property(n, v); }
        std::string input() const override { return in().input(); }
        std::vector<logic::CommitRecord> commit_history() const override { return in().commit_history(); }
        std::optional<std::string> commit_text() const override { return in().commit_text(); }
        std::string user_dir() const override { return in().user_dir(); }
        std::string shared_dir() const override { return in().shared_dir(); }
        bool is_weasel() const override { return in().is_weasel(); }
        std::optional<std::string> reverse_lookup(const std::string & d, const std::string & ch) override {
            return in().reverse_lookup(d, ch);
        }
        std::vector<Cand> query(const std::string & input, logic::QuerySegment seg, int max_scan, bool & ok) override {
            return in().query(input, seg, max_scan, ok);
        }
        std::vector<std::string> dict_lookup_texts(const std::string & schema,
                                                   const std::string & code,
                                                   int limit) override {
            return in().dict_lookup_texts(schema, code, limit);
        }
    };

    // 工具看到的会话（方案工具，core/addons）
    struct Tools : pipeline::ToolHost {
        Impl * s = nullptr;
        mutable pipeline::Item hl_item;
        logic::SessionHost & session() override { return s->tool_session; }
        void commit_text(std::string_view text) override {
            record_raw_commit(s->sid, std::string(text));
            s->commit_out.append(text.data(), text.size());
        }
        void set_input(std::string_view input) override {
            if (auto * a = api()) a->set_input(static_cast<RimeSessionId>(s->sid), std::string(input).c_str());
        }
        void clear_composition() override {
            s->pending_prefix.clear();
            if (auto * a = api()) a->clear_composition(static_cast<RimeSessionId>(s->sid));
        }
        void refresh() override { s->menu_id = reinterpret_cast<const void *>(1); }
        const pipeline::Item * highlighted() const override {
            if (s->hl >= s->list.size()) return nullptr;
            const Entry & e = s->list[s->hl];
            hl_item.cand = e.cand;
            hl_item.origin = e.origin;
            hl_item.genuine = e.genuine;
            return &hl_item;
        }
        bool first_segment_has_tag(std::string_view tag) const override {
            return native::first_segment_has_tag(s->sid, std::string(tag));
        }
        void send_key(int keycode, int mask) override { s->feed_key(keycode, mask); }
    };

    // 原生管线里的“最近使用”过滤器（原 recent_boost_filter）：
    // 按 suzu_native_slot@recent 在 engine/filters 里的位置插入（位于 pin/long_word 等工具之前），
    // 为 AI 重排留下置顶/长词前的名次提示，并重排前 scan 个候选。
    class RecentFilter final : public pipeline::Filter {
    public:
        explicit RecentFilter(Impl * s) : s_(s) {}
        const char * name() const override { return "recent"; }
        void configure(pipeline::ToolHost &) override { s_->refresh_recent_config(); }
        bool active(const pipeline::InputView & in) override {
            return s_->recent_ok && plain_pinyin(std::string(in.input));
        }
        void reset(const pipeline::InputView & in) override {
            s_->refresh_recent_config();
            input_.assign(in.input.data(), in.input.size());
            scan_ = std::max(1, s_->rw.config().scan);
            buf_.clear();
            flushed_ = false;
        }
        void push(pipeline::Item && it, pipeline::Sink & out) override {
            if (flushed_) {
                out.push(std::move(it));
                return;
            }
            buf_.push_back(std::move(it));
            if (static_cast<int>(buf_.size()) >= scan_) emit_buf(out);
        }
        void flush(pipeline::Sink & out) override {
            if (!flushed_) emit_buf(out);
        }
        int cap() const override { return std::max(1, s_->rw.config().scan); }

    private:
        void emit_buf(pipeline::Sink & out) {
            flushed_ = true;
            if (buf_.empty()) return;
            std::vector<Cand> fields;
            fields.reserve(buf_.size());
            for (const auto & it : buf_) {
                Cand f;
                f.text = it.cand.text;
                f.type = it.cand.type;
                f.start = it.cand.start;
                f.end = it.cand.end;
                fields.push_back(std::move(f));
            }
            auto order = s_->recent_filter(input_, fields);
            if (order) {
                for (int idx : *order) {
                    if (idx >= 0 && static_cast<size_t>(idx) < buf_.size()) {
                        out.push(std::move(buf_[static_cast<size_t>(idx)]));
                    }
                }
            } else {
                for (auto & it : buf_) out.push(std::move(it));
            }
            buf_.clear();
        }

        Impl * s_ = nullptr;
        std::string input_;
        int scan_ = 40;
        std::vector<pipeline::Item> buf_;
        bool flushed_ = false;
    };

    uintptr_t sid = 0;
    std::unique_ptr<CommitAwareHost> host;
    std::unique_ptr<logic::RerankProcessor> proc;
    std::unique_ptr<logic::AppContext> app;
    logic::RecentWords rw;
    bool recent_ok = false;
    std::string search_key;   // 启用原生 search 辅码过滤时的引导符（默认 `），用于选词后截断/上屏
    uint64_t overrides_ver = 0;
    std::shared_ptr<void> conns;

    // 本次 Menu 的管线状态
    const void * menu_id = nullptr;
    MenuCursor cursor;
    pipeline::Pipeline tools;     // 方案工具的过滤器与翻译器（core/addons），按方案里占位组件的顺序
    std::vector<std::unique_ptr<pipeline::Processor>> tool_procs;
    ToolSession tool_session;
    Tools tool_host;
    uint64_t tools_overrides_ver = ~uint64_t{0};
    uint32_t tools_gen = 0;
    size_t tools_pos = 0;
    std::string input_raw, input_compact;
    std::deque<pipeline::Item> pending;   // 最近使用重排过的前段
    pipeline::RerankLedger pulled;        // AI 重排拉过的候选：菜单下标、来源与原文字
    // 选了被工具改写过文字的 Rime 候选（例如中英间加空格）：照 Lua 的 ShadowCandidate，交给 Rime 选（照常学词），
    // 上屏时把 Rime 的文字换成改写后的
    std::vector<std::pair<std::string, std::string>> commit_fix;
    std::shared_ptr<logic::RerankFilter> filter;
    // 方案里有冷词过滤器时：AI 重排新加的候选也按删词表与隐藏表过一遍（见 addons::drop_cold_generated）
    addons::ColdWordCheck cold_check;
    bool passthrough = false;             // 重排出错：其余候选原样输出
    bool exhausted = true;
    std::vector<Entry> list;

    size_t hl = 0;
    int page_size = 5;
    // Rime 里排在选词之前的识别器与拼写器会先收下的键（例如计算器 cC 之后的数字、v 模式的数字）不能当选词键
    std::string alphabet;
    std::vector<std::regex> patterns;
    std::vector<std::string> labels;
    std::string commit_out;      // 本次由 Suzu 上屏的文字
    std::string pending_prefix;  // 选了只覆盖前一段输入的 Suzu 候选：已选定、还没上屏的文字

    // ------------------------------------------------------------ 拉取
    bool upstream(pipeline::Item & out) {
        if (!pending.empty()) {
            out = std::move(pending.front());
            pending.pop_front();
            return true;
        }
        if (tools.items().size() <= tools_pos) tools.fill(tools_pos + 1);
        if (tools.items().size() <= tools_pos) return false;
        out = std::move(tools.items()[tools_pos++]);
        return true;
    }

    // 最近使用（原 recent_boost_filter）：普通拼音输入时把前 scan 个候选重排，并给 AI 重排留下名次提示
    void refresh_recent_config() {
        logic::Shared & sh = logic::shared();
        const uint64_t ver = sh.overrides.refresh(host->user_dir());
        if (ver == overrides_ver) return;
        logic::OverlayConfigReader overlay(host->config(), sh.overrides.snapshot());
        rw.update_config(read_recent_config(overlay, "recent_boost_filter"));
        overrides_ver = ver;
    }

    // 过渡期：最近使用跑在 Rime 过滤链中间的原生组件 suzu_native_slot@recent 里（见 rime_cxx.h 的 RecentHook）
    std::optional<std::vector<int>> recent_filter(const std::string & input, const std::vector<Cand> & fields) {
        std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
        refresh_recent_config();
        logic::PersonalSwitches sw;
        sw.recent_off = host->get_option("suzu_recent_off");
        sw.pairs_off = host->get_option("suzu_pairs_off");
        sw.corr_off = host->get_option("suzu_corr_off");
        logic::RankHints hints;
        std::vector<int> order;
        if (!rw.filter(input, fields, sw, hints, order)) return std::nullopt;
        hints.valid = true;
        global_state().rank_hints = std::move(hints);
        return order;
    }

    // 设置应用改了覆盖层（热更新）时，工具按新配置重建表；没变时只是一次限频的检查
    void refresh_tools() {
        if (tools.empty() && tool_procs.empty()) return;
        logic::Shared & sh = logic::shared();
        const uint64_t ver = sh.overrides.refresh(host->user_dir());
        if (ver == tools_overrides_ver) return;
        tools_overrides_ver = ver;
        tool_session.cfg = std::make_unique<logic::OverlayConfigReader>(host->config(), sh.overrides.snapshot());
        try {
            tools.reconfigure(tool_host, ++tools_gen);
            for (auto & pr : tool_procs) pr->configure(tool_host);
        } catch (const std::exception &) {
            // 与 Lua 模式的 guarded 相同：工具初始化失败时不用工具，只用 Rime 的候选
            tools.clear_tools();
            tool_procs.clear();
        }
    }

    void rebuild(const void * id) {
        menu_id = id;
        list.clear();
        pending.clear();
        pulled.clear();
        filter.reset();
        passthrough = false;
        hl = 0;
        tools_pos = 0;
        exhausted = true;
        if (!id || !cursor.open(sid)) {
            menu_id = nullptr;
            return;
        }
        exhausted = false;
        refresh_tools();
        input_raw = host->input();
        input_compact = compact(input_raw);
        tools.begin({input_raw, input_compact, tools.config_gen()}, cursor);

        auto f = std::make_shared<logic::RerankFilter>(*host, global_state(), &ai_backend());
        std::vector<Cand> head;
        try {
            head = f->begin([&]() -> std::optional<Cand> {
                pipeline::Item it;
                if (!upstream(it)) return std::nullopt;
                return pulled.record(std::move(it));
            });
            filter = std::move(f);
        } catch (const std::exception &) {
            // 与 Lua 模式相同：重排出错时已拉的候选原样输出，其余候选不过滤
            passthrough = true;
            list = pulled.passthrough();
            return;
        }
        list = pulled.resolve(head);
        addons::drop_cold_generated(list, cold_check, input_compact);
    }

    // 让列表至少有 n 个候选（或上游已用完）；之后的候选经 keep_tail 过滤
    void ensure(size_t n) {
        pipeline::Item it;
        while (list.size() < n && !exhausted) {
            if (!upstream(it)) {
                exhausted = true;
                break;
            }
            Cand c = it.cand;
            if (filter && !passthrough) {
                bool keep = true;
                try {
                    keep = filter->keep_tail(c);
                } catch (const std::exception &) {
                    keep = true;
                }
                if (!keep) continue;
            }
            list.push_back({std::move(c), it.cand.src, it.origin, std::move(it.genuine)});
        }
    }

    // 与 Rime 的 speller、recognizer 相同：字母表里的键，或者加上这个键后输入能整段匹配某条识别规则
    bool rime_takes(char ch) {
        if (alphabet.find(ch) != std::string::npos) return true;
        const std::string in = host->input() + ch;
        for (const auto & re : patterns) {
            std::smatch m;
            if (std::regex_search(in, m, re) && static_cast<size_t>(m.position(0) + m.length(0)) == in.size()) return true;
        }
        return false;
    }

    // ------------------------------------------------------------ 高亮与 Rime 同步
    void sync_rime_highlight() {
        if (hl >= list.size()) return;
        const int mi = list[hl].menu_index;
        if (mi < 0) return;
        if (auto * a = api(); a && RIME_API_AVAILABLE(a, highlight_candidate)) {
            a->highlight_candidate(static_cast<RimeSessionId>(sid), static_cast<size_t>(mi));
        }
    }

    // 与 Rime 的 Context::Highlight 相同：超出时落在最后一个候选上，返回是否变了
    bool highlight(size_t index) {
        ensure(index + 1);
        if (list.empty()) return false;
        if (index >= list.size()) index = list.size() - 1;
        if (index == hl) return false;
        hl = index;
        sync_rime_highlight();
        return true;
    }

    // ------------------------------------------------------------ 上屏与选择
    void on_commit_hooks() {
        if (proc) proc->on_commit();
        if (app) app->on_commit();
        if (recent_ok) {
            if (auto rec = last_commit(sid)) {
                rw.on_commit(*rec, host->get_option("suzu_pairs_off"), host->get_option("suzu_recent_off"),
                             host->get_option("ai_no_log"));
            }
        }
    }

    bool select_global(size_t i) {
        ensure(i + 1);
        if (i >= list.size()) return false;
        const Entry e = list[i];
        logic::SelectQuery q;
        q.cand = e.cand;
        q.input = host->input();
        q.selected_index = static_cast<int>(i);
        q.last_commit = last_commit(sid);
        if (proc) proc->on_select(q);
        auto * a = api();
        if (e.menu_index >= 0) {
            if (auto t = menu_candidate_text(sid, static_cast<size_t>(e.menu_index)); t && *t != e.cand.text) {
                commit_fix.emplace_back(*t, e.cand.text);
            }
            const bool ok = a && a->select_candidate(static_cast<RimeSessionId>(sid), static_cast<size_t>(e.menu_index));
            menu_id = reinterpret_cast<const void *>(1);   // 强制下一次 after_rime 重跑
            return ok;
        }
        SuzuCommit r = take_suzu_candidate(sid, e.cand);
        if (!r.committed.empty()) {
            commit_out += pending_prefix + r.committed;
            pending_prefix.clear();
            host->commit_override = r.committed;
            try {
                on_commit_hooks();
            } catch (const std::exception &) {
            }
            host->commit_override.reset();
            if (a) a->clear_composition(static_cast<RimeSessionId>(sid));
        } else if (!r.rest_input.empty()) {
            pending_prefix += r.prefix + e.cand.text;
            if (a) a->set_input(static_cast<RimeSessionId>(sid), r.rest_input.c_str());
        }
        menu_id = reinterpret_cast<const void *>(1);
        return true;
    }

    bool forget_global(size_t i) {
        ensure(i + 1);
        if (i >= list.size() || list[i].menu_index < 0) return false;
        auto * a = api();
        if (!a || !RIME_API_AVAILABLE(a, delete_candidate)) return false;
        const bool ok = a->delete_candidate(static_cast<RimeSessionId>(sid), static_cast<size_t>(list[i].menu_index));
        menu_id = reinterpret_cast<const void *>(1);
        return ok;
    }

    // 对第 i 个候选执行方案工具的动作（置顶、隐藏、降频，见 cold_word_drop）：先高亮它，再交给工具处理器
    bool act_global(size_t i, const std::string & name) {
        refresh_tools();
        if (tool_procs.empty()) return false;
        ensure(i + 1);
        if (i >= list.size()) return false;
        highlight(i);
        const std::string in_raw = host->input();
        const std::string in_compact = compact(in_raw);
        try {
            for (auto & p : tool_procs) {
                if (p->action(name, {in_raw, in_compact, tools.config_gen()}, tool_host) == pipeline::KeyResult::Accepted)
                    return true;
            }
        } catch (const std::exception &) {
        }
        return false;
    }

    // ------------------------------------------------------------ 按键
    // 现在上屏会得到的文字（Rime 的 get_commit_text）：高亮的是 Suzu 生成的候选时按它算
    std::optional<std::string> current_commit_text() {
        if (hl < list.size() && list[hl].menu_index < 0) {
            const Cand & c = list[hl].cand;
            const std::string in = host->input();
            std::string t = pending_prefix + c.text;
            if (c.end < in.size()) t += in.substr(c.end);
            return t;
        }
        auto t = host->commit_text();
        if (t && !pending_prefix.empty()) *t = pending_prefix + *t;
        return t;
    }

    // 随时可按的快捷键（设置页“快捷键”里的中英标点、简繁、AI 排序、方案菜单），键位读设置。
    // rime-suzu 的 default.yaml 与 rime_ice.custom.yaml 仍按默认键绑定这几项（鼠须管、小狼毫兼容安装要用），
    // 这里先按设置处理；用户改了键时，旧的默认键不再交给 Rime，直接交给应用。
    // 只看带 Ctrl/Alt/Win 的键和 F1～F12，设置页也只允许这样的键（见 settings.cpp 的 is_global_key）。
    std::optional<bool> global_hotkey(int keycode, int modifiers) {
        if (modifiers & kRelease) return std::nullopt;
        const bool fkey = keycode >= 0xffbe && keycode <= 0xffc9;
        if ((modifiers & (kControl | kAlt | kSuper)) == 0 && !fkey) return std::nullopt;
        struct Hotkey {
            const char * path;
            const char * def;
            const char * option;   // 空：方案菜单
            const char * legacy;   // default.yaml 里另一个默认键
        };
        static const Hotkey kHotkeys[] = {
            {"key_binder/toggle_ascii_punct", "Control+Shift+3", "ascii_punct", nullptr},
            {"key_binder/toggle_traditionalization", "Control+Shift+4", "traditionalization", nullptr},
            {"key_binder/toggle_ai_rerank", "Control+Shift+5", "ai_rerank", nullptr},
            {"key_binder/switcher", "Control+grave", nullptr, "Control+Shift+grave"},
        };
        logic::Shared & sh = logic::shared();
        sh.overrides.refresh(host->user_dir());
        logic::OverlayConfigReader cfg(host->config(), sh.overrides.snapshot());
        const pipeline::KeyEvent ev{keycode, modifiers};
        addons::KeySpec bound[std::size(kHotkeys)];
        for (size_t i = 0; i < std::size(kHotkeys); i++) {
            const Hotkey & h = kHotkeys[i];
            bound[i] = addons::parse_key_spec(cfg.get_string(h.path).value_or(h.def));
            if (!bound[i].matches(ev)) continue;
            if (h.option) {
                host->set_option(h.option, !host->get_option(h.option));
                return true;
            }
            // 方案菜单只认 default.yaml 的 switcher/hotkeys：换成其中的 F4 交给 Rime
            auto * a = api();
            if (!a) return std::nullopt;
            const bool handled = a->process_key(static_cast<RimeSessionId>(sid), 0xffc1, 0) != False;
            after_rime();
            return handled;
        }
        for (size_t i = 0; i < std::size(kHotkeys); i++) {
            const Hotkey & h = kHotkeys[i];
            const addons::KeySpec def = addons::parse_key_spec(h.def);
            const bool same = bound[i].valid && bound[i].mask == def.mask &&
                              ((def.mask & addons::kShiftMask) ? addons::unshift_us(bound[i].keycode) == addons::unshift_us(def.keycode)
                                                                : bound[i].keycode == def.keycode);
            const bool moved = !same;
            if (!moved) continue;
            if (def.matches(ev) || (h.legacy && addons::parse_key_spec(h.legacy).matches(ev))) return false;
        }
        return std::nullopt;
    }

    std::optional<bool> before_key(int keycode, int modifiers) {
        if (auto g = global_hotkey(keycode, modifiers)) return g;
        logic::KeyInfo k;
        k.repr = key_repr(keycode, modifiers);
        k.release = (modifiers & kRelease) != 0;
        k.ctrl = (modifiers & kControl) != 0;
        k.alt = (modifiers & kAlt) != 0;
        k.keycode = keycode;
        logic::KeyResult r = logic::KeyResult::Noop;
        try {
            if (proc) r = proc->process_key(k);
            if (proc && recent_ok) {
                if (auto w = proc->take_revised()) rw.undo_last(*w, proc->undo_seconds());
            }
            if (r == logic::KeyResult::Noop && app) r = app->process_key(k);
        } catch (const std::exception &) {
            r = logic::KeyResult::Noop;
        }
        if (r == logic::KeyResult::Accepted) return true;
        if (r == logic::KeyResult::Rejected) {
            if (app) app->on_edit();   // 编辑键交给应用：宿主快照作废，等前端推新快照
            // Rime 的处理器返回 kRejected 后，引擎仍记上屏历史、发未处理按键通知（退格撤销学词靠它）
            key_rejected(sid, keycode, modifiers);
            return false;
        }
        refresh_tools();
        if (!tool_procs.empty()) {
            // 方案工具的处理器（原 select_character 等 lua_processor），在 Suzu 的处理器之后、Rime 之前
            sync_rime_highlight();
            const std::string in_raw = host->input();
            const std::string in_compact = compact(in_raw);
            if (!list.empty()) host->commit_override = current_commit_text();
            pipeline::KeyEvent ke{keycode, modifiers};
            pipeline::KeyResult tr = pipeline::KeyResult::Noop;
            try {
                for (auto & p : tool_procs) {
                    tr = p->process(ke, {in_raw, in_compact, tools.config_gen()}, tool_host);
                    if (tr != pipeline::KeyResult::Noop) break;
                }
            } catch (const std::exception &) {
                tr = pipeline::KeyResult::Noop;
            }
            host->commit_override.reset();
            if (tr == pipeline::KeyResult::Accepted) return true;
            if (tr == pipeline::KeyResult::Rejected) {
                key_rejected(sid, keycode, modifiers);
                return false;
            }
        }
        if (k.release || list.empty()) return std::nullopt;
        if ((modifiers & (kControl | kAlt | kSuper)) == 0) {
            const size_t ps = static_cast<size_t>(page_size);
            const size_t page_start = (hl / ps) * ps;
            // 选择键
            if ((modifiers & kShift) == 0 && keycode > 0x20 && keycode < 0x7f) {
                const char ch = static_cast<char>(keycode);
                if (rime_takes(ch)) {
                    sync_rime_highlight();
                    return std::nullopt;
                }
                for (size_t i = 0; i < labels.size() && i < ps; i++) {
                    if (labels[i].size() == 1 && labels[i][0] == ch) {
                        ensure(page_start + i + 1);
                        if (page_start + i >= list.size()) return std::nullopt;   // 与 Rime 的 selector 相同：超出本页候选时不处理
                        return select_global(page_start + i);
                    }
                }
            }
            switch (keycode) {
                case 0x20:     // space：选高亮的候选
                    return select_global(hl);
                case 0xff55:   // Page_Up
                case 0x2d:     // minus（雾凇 key_binder：has_menu 时 Page_Up）
                    highlight(hl <= ps ? 0 : hl - ps);
                    return true;
                case 0xff56:   // Page_Down
                case 0x3d:     // equal
                    highlight(hl + ps);
                    return true;
                case 0xff52:   // Up
                    if (hl > 0) highlight(hl - 1);
                    return true;
                case 0xff54:   // Down
                    highlight(hl + 1);
                    return true;
                default:
                    break;
            }
        }
        // 交给 Rime 之前，把 Rime 的高亮同步到 Suzu 当前高亮的候选
        sync_rime_highlight();
        return std::nullopt;
    }

    void after_rime() {
        const void * id = menu_identity(sid);
        if (id == menu_id) return;
        try {
            rebuild(id);
        } catch (const std::exception &) {
            list.clear();
            exhausted = true;
        }
        // 重建后 Suzu 高亮第一项；Rime 的高亮可能不在那里（例如部分选词后退格，Rime 重开前一段并恢复到原先选的词），
        // 一律同步过去，否则预编辑按 Rime 的高亮拼出来，与候选框和空格上屏的词对不上
        if (!list.empty()) sync_rime_highlight();
    }

    // 工具送来的按键（Lua 的 engine:process_key）：走完整条按键流程
    void feed_key(int keycode, int modifiers) {
        auto r = before_key(keycode, modifiers);
        if (!r) {
            if (auto * a = api()) a->process_key(static_cast<RimeSessionId>(sid), keycode, modifiers);
        }
        after_rime();
    }
};

NativeSession::NativeSession(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

NativeSession::~NativeSession() {
    if (!impl_) return;
    std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
    impl_->conns.reset();
    try {
        if (impl_->proc) impl_->proc->fini();
    } catch (const std::exception &) {
    }
}

std::unique_ptr<NativeSession> NativeSession::create(uintptr_t rime_id) {
    if (rime_id == 0) return nullptr;
    std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
    auto impl = std::make_unique<Impl>();
    impl->sid = rime_id;
    impl->host = std::make_unique<CommitAwareHost>(make_host(rime_id));
    logic::SessionHost & host = *impl->host;
    native_global_init(host.user_dir());
    logic::AiBackend * ai = &ai_backend();
    try {
        impl->proc = std::make_unique<logic::RerankProcessor>(host, global_state(), ai);
        impl->proc->init();
        impl->app = std::make_unique<logic::AppContext>(host, global_state(), ai);
        impl->app->init();
        // 最近使用（原 logic.recent）
        logic::Shared & sh = logic::shared();
        const std::string ud = host.user_dir();
        impl->overrides_ver = sh.overrides.refresh(ud);
        logic::OverlayConfigReader overlay(host.config(), sh.overrides.snapshot());
        const logic::RecentConfig cfg = read_recent_config(overlay, "recent_boost_filter");
        logic::PersonalPairs * pp = nullptr;
        if (cfg.pairs) {
            sh.pairs.init(ud + "/recent_pairs.tsv");
            pp = &sh.pairs;
        }
        impl->rw.init(ud + "/recent_words.tsv", cfg, pp);
        impl->recent_ok = true;
    } catch (const std::exception &) {
        // 与 Lua 模式的 guarded 相同：组件初始化失败时整个会话退回只用 Rime 的候选
        impl->proc.reset();
        impl->app.reset();
        impl->recent_ok = false;
    }
    // 方案工具：方案里 suzu_native_slot@recent 与 suzu_native_slot@filter:/translator:/processor: 占位组件按原顺序换成原生实现
    impl->tool_host.s = impl.get();
    impl->tool_session.s = impl.get();
    {
        std::string rest;
        bool has_search = false;
        for (const auto & n : host.config().get_list("engine/filters")) {
            if (n == "suzu_native_slot@recent") {
                if (impl->recent_ok) impl->tools.add_filter(std::make_unique<Impl::RecentFilter>(impl.get()));
                continue;
            }
            if (!starts_with(n, kToolFilter, rest)) continue;
            if (rest == "search" || rest.rfind("search@", 0) == 0) has_search = true;
            const bool cold = rest == "cold_word_drop" || rest.rfind("cold_word_drop.filter", 0) == 0 ||
                              rest.rfind("cold_word_drop@", 0) == 0;
            if (auto f = addons::make_filter(rest)) {
                impl->tools.add_filter(std::move(f));
                if (cold && !impl->cold_check) impl->cold_check = addons::make_cold_word_check(host.user_dir());
            }
        }
        if (has_search) {
            impl->search_key = host.config().get_string("key_binder/search")
                                   .value_or(host.config().get_string("search/key").value_or("`"));
        }
        for (const auto & n : host.config().get_list("engine/translators")) {
            if (!starts_with(n, kToolTranslatorV2, rest) && !starts_with(n, kToolTranslator, rest)) continue;
            if (auto t = addons::make_translator(rest)) impl->tools.add_translator(std::move(t));
        }
        for (const auto & n : host.config().get_list("engine/processors")) {
            if (!starts_with(n, kToolProcessorV2, rest) && !starts_with(n, kToolProcessor, rest)) continue;
            if (auto pr = addons::make_processor(rest)) impl->tool_procs.push_back(std::move(pr));
        }
        impl->refresh_tools();
    }

    impl->page_size = host.config().get_int("menu/page_size").value_or(5);
    if (impl->page_size <= 0) impl->page_size = 5;
    impl->labels = host.config().get_list("menu/alternative_select_labels");
    if (impl->labels.empty()) {
        std::string keys = host.config().get_string("menu/alternative_select_keys").value_or("1234567890");
        for (char c : keys) impl->labels.emplace_back(1, c);
    }

    impl->alphabet = host.config().get_string("speller/alphabet").value_or("zyxwvutsrqponmlkjihgfedcba");
    for (const auto & key : host.config().get_keys("recognizer/patterns")) {
        if (auto pat = host.config().get_string("recognizer/patterns/" + key)) {
            try {
                impl->patterns.emplace_back(*pat, std::regex::ECMAScript | std::regex::optimize);
            } catch (const std::regex_error &) {
            }
        }
    }

    Impl * p = impl.get();
    Notifiers n;
    n.option = [p](const std::string & name) {
        std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
        try {
            if (p->proc) p->proc->on_option(name);
            if (p->app) p->app->on_option(name);
        } catch (const std::exception &) {
        }
    };
    n.select = [p]() {
        std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
        if (!p->search_key.empty()) {
            try {
                handle_search_select(p->sid, p->search_key);
            } catch (const std::exception &) {
            }
        }
    };
    n.commit = [p]() {
        std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
        try {
            p->on_commit_hooks();
        } catch (const std::exception &) {
        }
    };
    impl->conns = connect(rime_id, n);
    return std::unique_ptr<NativeSession>(new NativeSession(std::move(impl)));
}

uintptr_t NativeSession::rime_id() const { return impl_->sid; }

void NativeSession::host_edit(int kind, int count) {
    std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
    logic::EditKey k = logic::EditKey::Other;
    if (kind == SUZU_HOST_EDIT_BACKSPACE) k = logic::EditKey::Backspace;
    else if (kind == SUZU_HOST_EDIT_DELETE) k = logic::EditKey::Delete;
    try {
        if (impl_->proc) impl_->proc->host_edit(k, count);
        if (impl_->app) impl_->app->on_edit();
    } catch (const std::exception &) {
    }
}

std::optional<bool> NativeSession::before_key(int keycode, int modifiers) {
    std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
    return impl_->before_key(keycode, modifiers);
}

void NativeSession::after_rime() {
    std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
    impl_->after_rime();
}

bool NativeSession::select_on_page(size_t index) {
    std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
    Impl & s = *impl_;
    const size_t ps = static_cast<size_t>(s.page_size);
    return s.select_global((s.hl / ps) * ps + index);
}

bool NativeSession::highlight_on_page(size_t index) {
    std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
    Impl & s = *impl_;
    const size_t ps = static_cast<size_t>(s.page_size);
    const size_t target = (s.hl / ps) * ps + index;
    s.ensure(target + 1);
    if (target >= s.list.size()) return false;
    s.highlight(target);
    return true;
}

bool NativeSession::change_page(bool backward) {
    std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
    Impl & s = *impl_;
    if (s.list.empty()) return false;
    const size_t ps = static_cast<size_t>(s.page_size);
    return s.highlight(backward ? (s.hl <= ps ? 0 : s.hl - ps) : s.hl + ps);
}

bool NativeSession::forget_on_page(size_t index) {
    std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
    const size_t ps = static_cast<size_t>(impl_->page_size);
    return impl_->forget_global((impl_->hl / ps) * ps + index);
}

bool NativeSession::select_at(size_t index) {
    std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
    return impl_->select_global(index);
}

bool NativeSession::forget_at(size_t index) {
    std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
    return impl_->forget_global(index);
}

bool NativeSession::act_at(size_t index, const std::string & action) {
    std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
    return impl_->act_global(index, action);
}

bool NativeSession::active() const {
    std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
    return impl_->menu_id != nullptr || !impl_->list.empty();
}

std::vector<NativeSession::Candidate> NativeSession::candidates(size_t start, size_t limit) {
    std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
    Impl & s = *impl_;
    std::vector<Candidate> out;
    if (limit == 0) return out;
    s.ensure(start + limit);
    for (size_t i = start; i < s.list.size() && i < start + limit; i++) {
        out.push_back({s.list[i].cand.text, s.list[i].cand.comment});
    }
    return out;
}

size_t NativeSession::highlighted() const {
    std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
    return impl_->hl;
}

bool NativeSession::untouched() const { return impl_->hl == 0 && impl_->pending_prefix.empty(); }

void NativeSession::fill_snapshot(SnapshotData & d) {
    std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
    Impl & s = *impl_;
    // 上屏：Suzu 自己上屏的文字，以及 Rime 上屏时补上之前选定的前段
    if (d.commit_text && !s.pending_prefix.empty()) {
        d.commit_text = s.pending_prefix + *d.commit_text;
        s.pending_prefix.clear();
    }
    if (d.commit_text && !s.commit_fix.empty()) {
        std::string & t = *d.commit_text;
        for (auto it = s.commit_fix.rbegin(); it != s.commit_fix.rend(); ++it) {
            const size_t pos = t.rfind(it->first);
            if (pos != std::string::npos) t.replace(pos, it->first.size(), it->second);
        }
        s.commit_fix.clear();
    }
    if (!s.commit_out.empty()) {
        d.commit_text = s.commit_out + d.commit_text.value_or("");
        s.commit_out.clear();
    }
    if (!d.composing) {
        s.pending_prefix.clear();
        s.commit_fix.clear();
        d.candidates.clear();
        d.highlighted = -1;
        d.page_no = 0;
        d.is_last_page = true;
        return;
    }
    if (s.menu_id == nullptr && s.list.empty()) return;   // 没有菜单（例如英文直通）：沿用 Rime 的快照
    const size_t ps = static_cast<size_t>(s.page_size);
    const size_t page = s.hl / ps;
    s.ensure((page + 1) * ps + 1);
    d.page_size = static_cast<uint32_t>(ps);
    d.page_no = static_cast<uint32_t>(page);
    d.is_last_page = s.list.size() <= (page + 1) * ps;
    d.candidates.clear();
    for (size_t i = page * ps; i < s.list.size() && i < (page + 1) * ps; i++) {
        CandidateData c;
        c.text = s.list[i].cand.text;
        if (!s.list[i].cand.comment.empty()) c.comment = s.list[i].cand.comment;
        const size_t j = i - page * ps;
        c.label = j < s.labels.size() ? s.labels[j] : std::to_string((j + 1) % 10);
        d.candidates.push_back(std::move(c));
    }
    d.highlighted = d.candidates.empty() ? -1 : static_cast<int32_t>(s.hl - page * ps);
    // 高亮的是 Suzu 生成的候选时，Rime 的预编辑与上屏预览对不上它，按它改写
    if (s.hl < s.list.size() && s.list[s.hl].menu_index < 0) {
        const Cand & c = s.list[s.hl].cand;
        const std::string in = s.host->input();
        if (!c.preedit.empty()) {
            d.preedit = c.preedit;
            const int32_t n = utf16_units(d.preedit, static_cast<int>(d.preedit.size()));
            d.preedit_caret = n;
            d.preedit_sel_start = 0;
            d.preedit_sel_end = n;
        }
        std::string preview = c.text;
        if (c.end < in.size()) preview += in.substr(c.end);
        d.commit_preview = preview;
    }
    if (!s.pending_prefix.empty()) {
        const int32_t n = utf16_units(s.pending_prefix, static_cast<int>(s.pending_prefix.size()));
        d.preedit = s.pending_prefix + d.preedit;
        d.preedit_caret += n;
        d.preedit_sel_start += n;
        d.preedit_sel_end += n;
        if (d.commit_preview) d.commit_preview = s.pending_prefix + *d.commit_preview;
    }
}

void register_rime_components() { register_components(); }

void native_global_init(const std::string & user_dir) {
    static std::once_flag once;
    std::call_once(once, [&] {
        std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
        if (!user_dir.empty()) ai_set_log_dir(user_dir);
        logic::RerankProcessor::reset_globals();
        logic::shared().filter_cache.reset();
        // 组合推理加载前与设置页、Android 加载计划走同一检查：记下的大小与词表校验值都对上才加载
        logic::set_pleroma_check([](const std::string & ud, const logic::RuntimeOverrides::Snapshot & snapshot) {
            return pleroma::load_ready(ud, snapshot.values);
        });
    });
}

}  // namespace suzu::input::native
