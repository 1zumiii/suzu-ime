// librime C++ 接口的适配。包含顺序有要求：先包含业务层头文件，再包含 Rime 头文件
// （rime_api.h 把 Bool/True/False 定义成宏，业务层的 json.h 先解析完就不受影响）。本文件之后不再用 JValue。
#include "native/rime_cxx.h"

#include <filesystem>
#include <map>
#include <mutex>

#include <rime_api.h>
#include <rime/candidate.h>
#include <rime/composition.h>
#include <rime/config.h>
#include <rime/context.h>
#include <rime/deployer.h>
#include <rime/dict/reverse_lookup_dictionary.h>
#include <rime/component.h>
#include <rime/engine.h>
#include <rime/filter.h>
#include <rime/registry.h>
#include <rime/key_event.h>
#include <rime/menu.h>
#include <rime/schema.h>
#include <rime/segmentation.h>
#include <rime/service.h>
#include <rime/ticket.h>
#include <rime/translation.h>
#include <rime/translator.h>

namespace suzu::input::native {

namespace {

rime::an<rime::Session> session_of(RimeSid sid) {
    try {
        return rime::Service::instance().GetSession(static_cast<RimeSessionId>(sid));
    } catch (...) {
        return nullptr;
    }
}

// rime::Session 不公开引擎。engine_（the<Engine>，即 unique_ptr）是它的第一个成员，Session 没有虚函数，
// 按布局取出后用 context() 是否一致校验；对不上就当作取不到（librime 改了布局时不会误用）。
rime::Engine * engine_of(const rime::an<rime::Session> & s) {
    if (!s) return nullptr;
    auto * e = reinterpret_cast<const rime::the<rime::Engine> *>(s.get())->get();
    return (e && e->context() == s->context()) ? e : nullptr;
}

rime::Context * context_of(RimeSid sid) {
    auto s = session_of(sid);
    return s ? s->context() : nullptr;
}

logic::Cand to_cand(const rime::an<rime::Candidate> & c, int src) {
    logic::Cand x;
    x.text = c->text();
    x.type = c->type();
    x.comment = c->comment();
    x.preedit = c->preedit();
    x.start = c->start();
    x.end = c->end();
    x.quality = c->quality();
    x.src = src;
    return x;
}

class RimeConfigReader : public logic::ConfigReader {
public:
    explicit RimeConfigReader(RimeSid sid) : sid_(sid) {}
    std::optional<bool> get_bool(const std::string & key) const override {
        bool v = false;
        if (auto * c = cfg(); c && c->GetBool(key, &v)) return v;
        return std::nullopt;
    }
    std::optional<int> get_int(const std::string & key) const override {
        int v = 0;
        if (auto * c = cfg(); c && c->GetInt(key, &v)) return v;
        return std::nullopt;
    }
    std::optional<double> get_double(const std::string & key) const override {
        double v = 0;
        if (auto * c = cfg(); c && c->GetDouble(key, &v)) return v;
        return std::nullopt;
    }
    std::optional<std::string> get_string(const std::string & key) const override {
        std::string v;
        if (auto * c = cfg(); c && c->GetString(key, &v)) return v;
        return std::nullopt;
    }
    std::vector<std::string> get_list(const std::string & key) const override {
        std::vector<std::string> out;
        auto * c = cfg();
        if (!c) return out;
        auto list = c->GetList(key);
        if (!list) return out;
        for (size_t i = 0; i < list->size(); ++i) {
            auto v = list->GetValueAt(i);
            if (v) out.push_back(v->str());
        }
        return out;
    }
    std::vector<std::string> get_keys(const std::string & key) const override {
        std::vector<std::string> out;
        auto * c = cfg();
        if (!c) return out;
        auto map = c->GetMap(key);
        if (!map) return out;
        for (auto it = map->begin(); it != map->end(); ++it) out.push_back(it->first);
        return out;
    }

private:
    rime::Config * cfg() const {
        auto s = session_of(sid_);
        if (!s || !s->schema()) return nullptr;
        return s->schema()->config();
    }
    RimeSid sid_;
};

class RimeHost : public logic::SessionHost {
public:
    explicit RimeHost(RimeSid sid) : sid_(sid), config_(sid) {}
    std::string schema_id() const override {
        auto s = session_of(sid_);
        return s && s->schema() ? s->schema()->schema_id() : std::string();
    }
    const logic::ConfigReader & config() const override { return config_; }
    bool get_option(const std::string & name) const override {
        auto * c = context_of(sid_);
        return c && c->get_option(name);
    }
    void set_option(const std::string & name, bool value) override {
        if (auto * c = context_of(sid_)) c->set_option(name, value);
    }
    void set_property(const std::string & name, const std::string & value) override {
        if (auto * c = context_of(sid_)) c->set_property(name, value);
    }
    std::string input() const override {
        auto * c = context_of(sid_);
        return c ? c->input() : std::string();
    }
    std::vector<logic::CommitRecord> commit_history() const override {
        std::vector<logic::CommitRecord> out;
        if (auto * c = context_of(sid_))
            for (const auto & r : c->commit_history()) out.push_back({r.text, r.type});
        return out;
    }
    std::optional<std::string> commit_text() const override {
        auto * c = context_of(sid_);
        if (!c) return std::nullopt;
        return c->GetCommitText();
    }
    std::string user_dir() const override {
        return rime::Service::instance().deployer().user_data_dir.u8string();
    }
    std::string shared_dir() const override {
        return rime::Service::instance().deployer().shared_data_dir.u8string();
    }
    // 与 librime-lua 的 ReverseDb(file) 相同：先找用户目录，没有再找公共目录
    std::optional<std::string> reverse_lookup(const std::string & dict, const std::string & ch) override {
        auto it = reverse_.find(dict);
        if (it == reverse_.end()) {
            rime::an<rime::ReverseDb> db;
            try {
                auto & dep = rime::Service::instance().deployer();
                // 带路径或扩展名的是数据文件本身（例如农历的 lua/lunar.db），否则是部署出的反查库
                const bool raw = dict.find('/') != std::string::npos || dict.find('.') != std::string::npos;
                const std::string file = raw ? dict : "build/" + dict + ".reverse.bin";
                rime::path p = dep.user_data_dir / file;
                if (!std::filesystem::exists(p) && std::filesystem::exists(dep.shared_data_dir / file)) {
                    p = dep.shared_data_dir / file;
                }
                db = rime::New<rime::ReverseDb>(p);
                if (!db->Load()) db.reset();
            } catch (...) {
                db.reset();
            }
            it = reverse_.emplace(dict, db).first;
        }
        if (!it->second) return std::nullopt;
        std::string r;
        if (!it->second->Lookup(ch, &r) || r.empty()) return std::nullopt;
        return r;
    }
    // 与 Component.Translator(engine, "", "script_translator@translator") 相同
    std::vector<logic::Cand> query(const std::string & input, logic::QuerySegment seg, int max_scan,
                                   bool & ok) override {
        ok = false;
        std::vector<logic::Cand> out;
        auto s = session_of(sid_);
        if (!s) return out;
        rime::Engine * engine = engine_of(s);   // 会话的引擎在会话销毁前一直有效
        if (!engine) return out;
        if (!translator_tried_ || engine != translator_engine_) {
            translator_tried_ = true;
            translator_engine_ = engine;
            translator_.reset();
            try {
                rime::Ticket t(engine, "", "script_translator@translator");
                if (auto * c = rime::Translator::Require(t.klass)) translator_.reset(c->Create(t));
            } catch (...) {
                translator_.reset();
            }
        }
        if (!translator_) return out;
        rime::Segment sg;
        if (seg == logic::QuerySegment::Current) {
            auto & comp = engine->context()->composition();
            if (comp.empty()) return out;
            sg = comp.back();
        } else {
            sg = rime::Segment(0, static_cast<int>(input.size()));
            sg.tags.insert("abc");
        }
        auto t = translator_->Query(input, sg);
        ok = true;
        if (!t) return out;
        while (!t->exhausted() && static_cast<int>(out.size()) < max_scan) {
            auto c = t->Peek();
            if (!c) break;
            out.push_back(to_cand(c, -1));
            t->Next();
        }
        return out;
    }

private:
    RimeSid sid_;
    RimeConfigReader config_;
    rime::an<rime::Translator> translator_;
    rime::Engine * translator_engine_ = nullptr;
    bool translator_tried_ = false;
    std::map<std::string, rime::an<rime::ReverseDb>> reverse_;
};

}  // namespace

std::unique_ptr<logic::SessionHost> make_host(RimeSid sid) { return std::make_unique<RimeHost>(sid); }

bool schema_has_lua_suzu(RimeSid sid) {
    auto s = session_of(sid);
    if (!s || !s->schema() || !s->schema()->config()) return false;
    auto list = s->schema()->config()->GetList("engine/filters");
    if (!list) return false;
    for (size_t i = 0; i < list->size(); ++i) {
        auto v = list->GetValueAt(i);
        if (v && v->str().find("ai_rerank_filter") != std::string::npos) return true;
    }
    return false;
}

// ---------------------------------------------------------------- 菜单
struct MenuCursor::Impl {
    rime::an<rime::Menu> menu;
    size_t index = 0;
    size_t start = 0, end = 0;
};

MenuCursor::MenuCursor() : impl_(std::make_unique<Impl>()) {}
MenuCursor::~MenuCursor() = default;

bool MenuCursor::open(RimeSid sid) {
    *impl_ = Impl{};
    auto * c = context_of(sid);
    if (!c || !c->IsComposing() || c->composition().empty()) return false;
    const auto & seg = c->composition().back();
    if (!seg.menu) return false;
    impl_->menu = seg.menu;
    impl_->start = seg.start;
    impl_->end = seg.end;
    return true;
}

bool MenuCursor::next(pipeline::Item & out) {
    if (!impl_->menu) return false;
    const size_t i = impl_->index;
    if (impl_->menu->Prepare(i + 1) <= i) return false;
    auto c = impl_->menu->GetCandidateAt(i);
    if (!c) return false;
    ++impl_->index;
    out.cand = to_cand(c, static_cast<int>(i));
    auto g = rime::Candidate::GetGenuineCandidate(c);
    if (g && g != c && g->text() != c->text()) {
        out.origin = pipeline::Origin::Derived;
        out.genuine = g->text();
    } else {
        out.origin = pipeline::Origin::Rime;
        out.genuine.clear();
    }
    return true;
}

size_t MenuCursor::segment_start() const { return impl_->start; }
size_t MenuCursor::segment_end() const { return impl_->end; }

// ---------------------------------------------------------------- 通知与选词信息
logic::SelectQuery select_query(RimeSid sid) {
    logic::SelectQuery q;
    auto * c = context_of(sid);
    if (!c) return q;
    q.input = c->input();
    if (auto cand = c->GetSelectedCandidate()) q.cand = to_cand(cand, -1);
    if (!c->composition().empty()) q.selected_index = static_cast<int>(c->composition().back().selected_index);
    if (!c->commit_history().empty()) {
        const auto & r = c->commit_history().back();
        q.last_commit = logic::CommitRecord{r.text, r.type};
    }
    return q;
}

std::string key_repr(int keycode, int mask) { return rime::KeyEvent(keycode, mask).repr(); }

void key_rejected(RimeSid sid, int keycode, int mask) {
    auto * c = context_of(sid);
    if (!c) return;
    const rime::KeyEvent key(keycode, mask);
    c->commit_history().Push(key);
    c->unhandled_key_notifier()(c, key);
}

void record_raw_commit(RimeSid sid, const std::string & text) {
    if (auto * c = context_of(sid)) c->commit_history().Push(rime::CommitRecord{"raw", text});
}

bool first_segment_has_tag(RimeSid sid, const std::string & tag) {
    auto * c = context_of(sid);
    if (!c || c->composition().empty()) return false;
    return c->composition().front().HasTag(tag);
}

std::optional<std::string> menu_candidate_text(RimeSid sid, size_t index) {
    auto * c = context_of(sid);
    if (!c || c->composition().empty()) return std::nullopt;
    const auto & menu = c->composition().back().menu;
    if (!menu || menu->Prepare(index + 1) <= index) return std::nullopt;
    auto cand = menu->GetCandidateAt(index);
    if (!cand) return std::nullopt;
    return cand->text();
}

const void * menu_identity(RimeSid sid) {
    auto * c = context_of(sid);
    if (!c || c->composition().empty()) return nullptr;
    return c->composition().back().menu.get();
}

std::optional<logic::CommitRecord> last_commit(RimeSid sid) {
    auto * c = context_of(sid);
    if (!c || c->commit_history().empty()) return std::nullopt;
    const auto & r = c->commit_history().back();
    return logic::CommitRecord{r.text, r.type};
}

namespace {
struct Connections {
    std::vector<rime::connection> conns;
    ~Connections() {
        for (auto & c : conns) c.disconnect();
    }
};
}  // namespace

std::shared_ptr<void> connect(RimeSid sid, Notifiers n) {
    auto * c = context_of(sid);
    if (!c) return nullptr;
    auto h = std::make_shared<Connections>();
    if (n.option)
        h->conns.push_back(c->option_update_notifier().connect(
            [f = n.option](rime::Context *, const std::string & name) { f(name); }));
    if (n.select)
        h->conns.push_back(c->select_notifier().connect([f = n.select](rime::Context *) { f(); }));
    if (n.commit)
        h->conns.push_back(c->commit_notifier().connect([f = n.commit](rime::Context *) { f(); }));
    return h;
}

SuzuCommit take_suzu_candidate(RimeSid sid, const logic::Cand & cand) {
    SuzuCommit r;
    auto * c = context_of(sid);
    if (!c) return r;
    const std::string input = c->input();
    auto & comp = c->composition();
    const size_t seg_start = comp.empty() ? 0 : comp.back().start;
    r.prefix = comp.GetTextBefore(seg_start);
    if (cand.end < input.size() && cand.end > seg_start) r.rest_input = input.substr(cand.end);
    if (r.rest_input.empty()) {
        r.committed = r.prefix + cand.text;
        // 记进 Rime 的上屏记录，与 Lua 模式下由 Rime 上屏时一致（最近使用、个人词对读这里）。
        // 组合由调用方在上屏钩子跑完以后再清空（Rime 也是先发上屏通知再 Clear）
        c->commit_history().Push(rime::CommitRecord{cand.type, cand.text});
    }
    return r;
}

// ---------------------------------------------------------------- 过渡期的 Rime 组件
namespace {

std::mutex g_hooks_mu;
std::map<const rime::Context *, std::shared_ptr<RecentHook>> & hooks() {
    static std::map<const rime::Context *, std::shared_ptr<RecentHook>> m;
    return m;
}

std::shared_ptr<RecentHook> hook_for(const rime::Context * c) {
    std::lock_guard<std::mutex> lk(g_hooks_mu);
    auto it = hooks().find(c);
    return it == hooks().end() ? nullptr : it->second;
}

// 与 recent_boost_filter.lua 相同：先拉前 scan 个候选，交给业务层排序，再接着输出其余候选
class RecentTranslation : public rime::Translation {
public:
    RecentTranslation(rime::an<rime::Translation> inner, std::shared_ptr<RecentHook> hook, std::string input)
        : inner_(std::move(inner)), hook_(std::move(hook)), input_(std::move(input)) {
        set_exhausted(inner_->exhausted());
    }
    bool Next() override {
        if (exhausted()) return false;
        prime();
        if (pos_ < buf_.size()) ++pos_;
        else inner_->Next();
        set_exhausted(pos_ >= buf_.size() && inner_->exhausted());
        return true;
    }
    rime::an<rime::Candidate> Peek() override {
        if (exhausted()) return nullptr;
        prime();
        return pos_ < buf_.size() ? buf_[pos_] : inner_->Peek();
    }

private:
    void prime() {
        if (primed_) return;
        primed_ = true;
        const int scan = hook_->scan ? hook_->scan() : 40;
        while (static_cast<int>(buf_.size()) < scan && !inner_->exhausted()) {
            auto c = inner_->Peek();
            if (!c) break;
            buf_.push_back(c);
            inner_->Next();
        }
        std::vector<logic::Cand> fields;
        fields.reserve(buf_.size());
        for (auto & c : buf_) {
            logic::Cand f;
            f.text = c->text();
            f.type = c->type();
            fields.push_back(std::move(f));
        }
        std::optional<std::vector<int>> order;
        try {
            if (hook_->filter) order = hook_->filter(input_, fields);
        } catch (...) {
            order.reset();
        }
        if (order) {
            std::vector<rime::an<rime::Candidate>> out;
            out.reserve(order->size());
            for (int i : *order)
                if (i >= 0 && static_cast<size_t>(i) < buf_.size()) out.push_back(buf_[static_cast<size_t>(i)]);
            buf_ = std::move(out);
        }
        set_exhausted(buf_.empty() && inner_->exhausted());
    }

    rime::an<rime::Translation> inner_;
    std::shared_ptr<RecentHook> hook_;
    std::string input_;
    std::vector<rime::an<rime::Candidate>> buf_;
    size_t pos_ = 0;
    bool primed_ = false;
};

class SlotFilter : public rime::Filter {
public:
    explicit SlotFilter(const rime::Ticket & t) : rime::Filter(t) {}
    rime::an<rime::Translation> Apply(rime::an<rime::Translation> translation, rime::CandidateList *) override {
        if (name_space_ != "recent" || !engine_ || !translation) return translation;
        auto hook = hook_for(engine_->context());
        const std::string input = engine_->context()->input();
        if (!hook || !hook->eligible || !hook->eligible(input)) return translation;
        return rime::New<RecentTranslation>(translation, hook, input);
    }
};

}  // namespace

void set_recent_hook(RimeSid sid, std::shared_ptr<RecentHook> hook) {
    auto * c = context_of(sid);
    if (!c) return;
    std::lock_guard<std::mutex> lk(g_hooks_mu);
    if (hook) hooks()[c] = std::move(hook);
    else hooks().erase(c);
}

void clear_recent_hook(RimeSid sid) { set_recent_hook(sid, nullptr); }

void register_components() {
    static bool done = false;
    if (done) return;
    done = true;
    rime::Registry::instance().Register("suzu_native_slot", new rime::Component<SlotFilter>);
}

}  // namespace suzu::input::native
