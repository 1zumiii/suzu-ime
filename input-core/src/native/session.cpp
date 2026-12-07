// 原生候选流水线，说明见 session.h。
// 包含顺序：业务层头文件在前，rime_api.h 在后（它把 Bool/True/False 定义成宏）。
#include "native/session.h"

#include <deque>
#include <exception>
#include <mutex>
#include <regex>
#include <vector>

#include "ai/inproc_backend.h"
#include "logic/recent_words.h"
#include "logic/rerank_filter.h"
#include "logic/rerank_processor.h"
#include "logic/runtime_overrides.h"
#include "logic/shared.h"
#include "logic/utf8.h"
#include "native/rime_cxx.h"
#include "pipeline/runner.h"
#include "rime/rime_backend.h"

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
    cfg.idx = sc.get_int(ns + "/idx").value_or(2);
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

private:
    std::unique_ptr<logic::SessionHost> in_;
};

struct Entry {
    Cand cand;
    int menu_index = -1;   // 在 Rime 菜单里的下标；Suzu 生成的候选为 -1
};

}  // namespace

struct NativeSession::Impl {
    uintptr_t sid = 0;
    std::unique_ptr<CommitAwareHost> host;
    std::unique_ptr<logic::RerankProcessor> proc;
    std::unique_ptr<logic::AppContext> app;
    logic::RecentWords rw;
    bool recent_ok = false;
    uint64_t overrides_ver = 0;
    std::shared_ptr<void> conns;

    // 本次 Menu 的流水线状态
    const void * menu_id = nullptr;
    MenuCursor cursor;
    pipeline::Pipeline tools;     // 方案工具（ime-138 移植后接入），现在为空，候选原样通过
    size_t tools_pos = 0;
    std::string input_raw, input_compact;
    std::deque<pipeline::Item> pending;   // 最近使用重排过的前段
    std::vector<Cand> pulled;             // AI 重排拉过的候选（下标即 Cand::src）
    std::vector<int> pulled_menu;         // 对应的 Rime 菜单下标
    std::shared_ptr<logic::RerankFilter> filter;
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

    void rebuild(const void * id) {
        menu_id = id;
        list.clear();
        pending.clear();
        pulled.clear();
        pulled_menu.clear();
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
        input_raw = host->input();
        input_compact.clear();
        for (char c : input_raw)
            if (c != ' ') input_compact.push_back(c);
        tools.begin({input_raw, input_compact, 0}, cursor);

        auto f = std::make_shared<logic::RerankFilter>(*host, global_state(), &inproc_backend());
        std::vector<Cand> head;
        try {
            head = f->begin([&]() -> std::optional<Cand> {
                pipeline::Item it;
                if (!upstream(it)) return std::nullopt;
                Cand c = it.cand;
                pulled_menu.push_back(c.src);
                c.src = static_cast<int>(pulled.size());
                pulled.push_back(c);
                return c;
            });
            filter = std::move(f);
        } catch (const std::exception &) {
            // 与 Lua 模式相同：重排出错时已拉的候选原样输出，其余候选不过滤
            passthrough = true;
            for (size_t i = 0; i < pulled.size(); i++) list.push_back({pulled[i], pulled_menu[i]});
            return;
        }
        const int k = static_cast<int>(pulled.size());
        for (auto & c : head) {
            if (c.src >= 0 && c.src < k) {
                Entry e{pulled[static_cast<size_t>(c.src)], pulled_menu[static_cast<size_t>(c.src)]};
                if (c.shadow) e.cand.comment = c.comment;
                e.cand.src = e.menu_index;
                list.push_back(std::move(e));
            } else {
                Cand x = c;
                x.src = -1;
                list.push_back({std::move(x), -1});
            }
        }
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
            list.push_back({std::move(c), it.cand.src});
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
                rw.on_commit(*rec, host->get_option("suzu_pairs_off"), host->get_option("suzu_recent_off"));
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
};

NativeSession::NativeSession(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

NativeSession::~NativeSession() {
    if (!impl_) return;
    std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
    clear_recent_hook(impl_->sid);
    impl_->conns.reset();
    try {
        if (impl_->proc) impl_->proc->fini();
    } catch (const std::exception &) {
    }
}

std::unique_ptr<NativeSession> NativeSession::create(uintptr_t rime_id) {
    if (rime_id == 0 || schema_has_lua_suzu(rime_id)) return nullptr;
    std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
    auto impl = std::make_unique<Impl>();
    impl->sid = rime_id;
    impl->host = std::make_unique<CommitAwareHost>(make_host(rime_id));
    logic::SessionHost & host = *impl->host;
    native_global_init(host.user_dir());
    logic::AiBackend * ai = &inproc_backend();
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
    n.commit = [p]() {
        std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
        try {
            p->on_commit_hooks();
        } catch (const std::exception &) {
        }
    };
    impl->conns = connect(rime_id, n);
    if (impl->recent_ok) {
        auto h = std::make_shared<RecentHook>();
        h->eligible = [](const std::string & input) { return plain_pinyin(input); };
        h->scan = [p]() {
            std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
            p->refresh_recent_config();
            return p->rw.config().scan;
        };
        h->filter = [p](const std::string & input, const std::vector<Cand> & fields) { return p->recent_filter(input, fields); };
        set_recent_hook(rime_id, h);
    }
    return std::unique_ptr<NativeSession>(new NativeSession(std::move(impl)));
}

uintptr_t NativeSession::rime_id() const { return impl_->sid; }

std::optional<bool> NativeSession::before_key(int keycode, int modifiers) {
    std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
    Impl & s = *impl_;
    logic::KeyInfo k;
    k.repr = key_repr(keycode, modifiers);
    k.release = (modifiers & kRelease) != 0;
    k.ctrl = (modifiers & kControl) != 0;
    k.alt = (modifiers & kAlt) != 0;
    k.keycode = keycode;
    logic::KeyResult r = logic::KeyResult::Noop;
    try {
        if (s.proc) r = s.proc->process_key(k);
        if (r == logic::KeyResult::Noop && s.app) r = s.app->process_key(k);
    } catch (const std::exception &) {
        r = logic::KeyResult::Noop;
    }
    if (r == logic::KeyResult::Accepted) return true;
    if (r == logic::KeyResult::Rejected) {
        // Rime 的处理器返回 kRejected 后，引擎仍记上屏历史、发未处理按键通知（退格撤销学词靠它）
        key_rejected(s.sid, keycode, modifiers);
        return false;
    }
    if (k.release || s.list.empty()) return std::nullopt;
    if ((modifiers & (kControl | kAlt | kSuper)) == 0) {
        const size_t ps = static_cast<size_t>(s.page_size);
        const size_t page_start = (s.hl / ps) * ps;
        // 选择键
        if ((modifiers & kShift) == 0 && keycode > 0x20 && keycode < 0x7f) {
            const char ch = static_cast<char>(keycode);
            if (s.rime_takes(ch)) {
                s.sync_rime_highlight();
                return std::nullopt;
            }
            for (size_t i = 0; i < s.labels.size() && i < ps; i++) {
                if (s.labels[i].size() == 1 && s.labels[i][0] == ch) {
                    s.ensure(page_start + i + 1);
                    if (page_start + i >= s.list.size()) return std::nullopt;   // 与 Rime 的 selector 相同：超出本页候选时不处理
                    return s.select_global(page_start + i);
                }
            }
        }
        switch (keycode) {
            case 0x20:     // space：选高亮的候选
                return s.select_global(s.hl);
            case 0xff55:   // Page_Up
            case 0x2d:     // minus（雾凇 key_binder：has_menu 时 Page_Up）
                s.highlight(s.hl <= ps ? 0 : s.hl - ps);
                return true;
            case 0xff56:   // Page_Down
            case 0x3d:     // equal
                s.highlight(s.hl + ps);
                return true;
            case 0xff52:   // Up
                if (s.hl > 0) s.highlight(s.hl - 1);
                return true;
            case 0xff54:   // Down
                s.highlight(s.hl + 1);
                return true;
            default:
                break;
        }
    }
    // 交给 Rime 之前，把 Rime 的高亮同步到 Suzu 当前高亮的候选
    s.sync_rime_highlight();
    return std::nullopt;
}

void NativeSession::after_rime() {
    std::lock_guard<std::recursive_mutex> lk(logic::shared().mu);
    Impl & s = *impl_;
    const void * id = menu_identity(s.sid);
    if (id == s.menu_id) return;
    try {
        s.rebuild(id);
    } catch (const std::exception &) {
        s.list.clear();
        s.exhausted = true;
    }
    if (!s.list.empty() && s.list[0].menu_index != 0) s.sync_rime_highlight();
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
    Impl & s = *impl_;
    const size_t ps = static_cast<size_t>(s.page_size);
    const size_t i = (s.hl / ps) * ps + index;
    s.ensure(i + 1);
    if (i >= s.list.size() || s.list[i].menu_index < 0) return false;
    auto * a = api();
    if (!a || !RIME_API_AVAILABLE(a, delete_candidate)) return false;
    const bool ok = a->delete_candidate(static_cast<RimeSessionId>(s.sid), static_cast<size_t>(s.list[i].menu_index));
    s.menu_id = reinterpret_cast<const void *>(1);
    return ok;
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
    if (!s.commit_out.empty()) {
        d.commit_text = s.commit_out + d.commit_text.value_or("");
        s.commit_out.clear();
    }
    if (!d.composing) {
        s.pending_prefix.clear();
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
            const int32_t n = utf8_byte_offset_to_utf16(d.preedit, static_cast<int>(d.preedit.size()));
            d.preedit_caret = n;
            d.preedit_sel_start = 0;
            d.preedit_sel_end = n;
        }
        std::string preview = c.text;
        if (c.end < in.size()) preview += in.substr(c.end);
        d.commit_preview = preview;
    }
    if (!s.pending_prefix.empty()) {
        const int32_t n = utf8_byte_offset_to_utf16(s.pending_prefix, static_cast<int>(s.pending_prefix.size()));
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
        if (!user_dir.empty()) inproc_set_log_dir(user_dir);
        logic::RerankProcessor::reset_globals();
        logic::shared().filter_cache.reset();
    });
}

}  // namespace suzu::input::native
