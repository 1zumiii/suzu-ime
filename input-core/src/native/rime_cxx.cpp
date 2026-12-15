// librime C++ 接口的适配。包含顺序有要求：先包含业务层头文件，再包含 Rime 头文件
// （rime_api.h 把 Bool/True/False 定义成宏，业务层的 json.h 先解析完就不受影响）。本文件之后不再用 JValue。
#include "native/rime_cxx.h"
#include "logic/utf8.h"

#include <cmath>
#include <filesystem>
#include <map>
#include <mutex>
#include <unordered_set>

#include <rime_api.h>
#include <rime/candidate.h>
#include <rime/composition.h>
#include <rime/config.h>
#include <rime/context.h>
#include <rime/deployer.h>
#include <rime/dict/db.h>
#include <rime/dict/dictionary.h>
#include <rime/dict/reverse_lookup_dictionary.h>
#include <rime/dict/user_db.h>
#include <rime/dict/user_dictionary.h>
#include <rime/component.h>
#include <rime/engine.h>
#include <rime/filter.h>
#include <rime/processor.h>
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
    std::vector<std::string> dict_lookup_texts(const std::string & schema,
                                               const std::string & code,
                                               int limit) override {
        std::vector<std::string> out;
        if (schema.empty() || code.empty() || limit <= 0) return out;
        auto it = dicts_.find(schema);
        if (it == dicts_.end()) {
            rime::an<rime::Dictionary> d;
            try {
                if (auto * comp = rime::Dictionary::Require("dictionary")) {
                    rime::Schema sc(schema);
                    rime::Ticket ticket(&sc, "translator");
                    d.reset(comp->Create(ticket));
                    if (d && !d->Load()) d.reset();
                }
            } catch (...) {
                d.reset();
            }
            it = dicts_.emplace(schema, std::move(d)).first;
        }
        if (!it->second) return out;
        try {
            rime::DictEntryIterator iter;
            if (it->second->LookupWords(&iter, code, /*predictive=*/true, static_cast<size_t>(limit)) > 0) {
                while (!iter.exhausted()) {
                    if (auto entry = iter.Peek()) {
                        out.push_back(entry->text);
                    }
                    iter.Next();
                }
            }
        } catch (...) {
        }
        return out;
    }

    std::vector<logic::SessionHost::ExactDictEntry> lookup_exact_phrase(const std::string & syl1,
                                                                        const std::string & syl2,
                                                                        int limit) override {
        std::vector<logic::SessionHost::ExactDictEntry> out;
        if (syl1.empty() || syl2.empty() || limit <= 0) return out;
        const std::string schema = schema_id();
        if (schema.empty()) return out;

        // 复用当前方案已加载的 Rime 词典（DictionaryComponent 共享 prism/table 映射，不重复加载大词库）
        auto it = dicts_.find(schema);
        if (it == dicts_.end()) {
            rime::an<rime::Dictionary> d;
            try {
                if (auto * comp = rime::Dictionary::Require("dictionary")) {
                    rime::Schema sc(schema);
                    rime::Ticket ticket(&sc, "translator");
                    d.reset(comp->Create(ticket));
                    if (d && !d->Load()) d.reset();
                }
            } catch (...) {
                d.reset();
            }
            it = dicts_.emplace(schema, std::move(d)).first;
        }
        if (!it->second || !it->second->loaded() || !it->second->prism()) return out;

        // 用 prism 精确查找两个音节的 SyllableId（仅 kNormalSpelling 且反解回原音节，零模糊音、零重新切分）
        auto resolve_exact_syllable = [&](const std::string & syl) -> std::optional<rime::SyllableId> {
            int val = 0;
            if (!it->second->prism()->GetValue(syl, &val)) return std::nullopt;
            rime::SpellingAccessor acc(it->second->prism()->QuerySpelling(val));
            while (!acc.exhausted()) {
                const rime::SyllableId sid = acc.syllable_id();
                const rime::SpellingType stype = acc.properties().type;
                acc.Next();
                if (stype != rime::kNormalSpelling) continue;
                if (it->second->primary_table()->GetSyllableById(sid) == syl) return sid;
            }
            return std::nullopt;
        };

        auto id1 = resolve_exact_syllable(syl1);
        auto id2 = resolve_exact_syllable(syl2);
        if (!id1 || !id2) return out;

        rime::Code code;
        code.push_back(*id1);
        code.push_back(*id2);

        std::unordered_set<std::string> seen;
        try {
            for (const auto & table : it->second->tables()) {
                if (!table || !table->IsOpen()) continue;
                rime::TableAccessor a = table->QueryPhrases(code);
                while (!a.exhausted() && static_cast<int>(out.size()) < limit) {
                    if (const auto * e = a.entry()) {
                        std::string text = table->GetEntryText(*e);
                        if (logic::utf8_len(text) == 2 && logic::han_count(text) == 2 &&
                            seen.find(text) == seen.end()) {
                            seen.insert(text);
                            std::optional<double> w;
                            const double raw_w = static_cast<double>(e->weight);
                            if (std::isfinite(raw_w)) w = raw_w;
                            out.push_back({std::move(text), w, /*is_user=*/false, /*reading_verified=*/true});
                        }
                    }
                    a.Next();
                }
                if (static_cast<int>(out.size()) >= limit) break;
            }
        } catch (...) {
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
    std::map<std::string, rime::an<rime::Dictionary>> dicts_;
};

}  // namespace

std::unique_ptr<logic::SessionHost> make_host(RimeSid sid) { return std::make_unique<RimeHost>(sid); }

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

// ---------------------------------------------------------------- 辅码选词后处理（原 search.lua select_notifier）
void handle_search_select(RimeSid sid, const std::string & search_key) {
    if (search_key.empty()) return;
    auto * c = context_of(sid);
    if (!c) return;
    const std::string input = c->input();
    const size_t pos = input.find(search_key);
    if (pos == std::string::npos || pos == 0) return;

    const std::string no_search = input.substr(0, pos);
    const std::string preedit = c->GetPreedit().text;
    const size_t epos = preedit.find(search_key);

    bool has_remaining_code = false;
    if (epos != std::string::npos) {
        const std::string edit = preedit.substr(0, epos);
        for (unsigned char ch : edit) {
            if ((ch >= 'a' && ch <= 'z') || ch == ';') {
                has_remaining_code = true;
                break;
            }
        }
    }
    if (has_remaining_code) {
        c->set_input(no_search + search_key);
    } else {
        c->set_input(no_search);
        c->Commit();
    }
}

// ---------------------------------------------------------------- 过渡期的 Rime 占位组件
namespace {

class SlotFilter : public rime::Filter {
public:
    explicit SlotFilter(const rime::Ticket & t) : rime::Filter(t) {}
    rime::an<rime::Translation> Apply(rime::an<rime::Translation> translation, rime::CandidateList *) override {
        return translation;
    }
};

class SlotProcessor : public rime::Processor {
public:
    explicit SlotProcessor(const rime::Ticket & t) : rime::Processor(t) {}
    rime::ProcessResult ProcessKeyEvent(const rime::KeyEvent &) override { return rime::kNoop; }
};

class SlotTranslator : public rime::Translator {
public:
    explicit SlotTranslator(const rime::Ticket & t) : rime::Translator(t) {}
    rime::an<rime::Translation> Query(const std::string &, const rime::Segment &) override { return nullptr; }
};

}  // namespace

void register_components() {
    static bool done = false;
    if (done) return;
    done = true;
    auto & reg = rime::Registry::instance();
    reg.Register("suzu_native_slot", new rime::Component<SlotFilter>);
    reg.Register("suzu_native_processor", new rime::Component<SlotProcessor>);
    reg.Register("suzu_native_translator", new rime::Component<SlotTranslator>);
}

// ---------------------------------------------------------------- 用户词库误删词查询与恢复

namespace {

bool is_safe_dict_name(const std::string & name) {
    if (name.empty() || name[0] == '.') return false;
    if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos) return false;
    if (name.find("..") != std::string::npos) return false;
    return true;
}

bool userdb_dir_exists(const std::string & user_data_dir, const std::string & dict_name) {
    if (user_data_dir.empty() || !is_safe_dict_name(dict_name)) return false;
    std::error_code ec;
    const auto p = std::filesystem::u8path(user_data_dir) / std::filesystem::u8path(dict_name + ".userdb");
    return std::filesystem::is_directory(p, ec) && !ec;
}

std::string normalize_display_code(const std::string & raw_code) {
    // 跳过可能存在的控制字符编码前缀（如 "\x7fenc "）
    size_t start = 0;
    if (!raw_code.empty() && (static_cast<unsigned char>(raw_code[0]) < 0x20 || raw_code[0] == 0x7f)) {
        const size_t sp = raw_code.find(' ');
        if (sp != std::string::npos) start = sp + 1;
    }
    std::string out;
    out.reserve(raw_code.size() - start);
    bool in_space = true;
    for (size_t i = start; i < raw_code.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(raw_code[i]);
        if (c <= ' ') {
            if (!in_space) {
                out.push_back(' ');
                in_space = true;
            }
        } else {
            out.push_back(static_cast<char>(c));
            in_space = false;
        }
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

// librime 的 UserDictionary 不公开底层 Db，下面按 1.18.0 的成员布局读取。换了版本布局可能不同，直接停用。
bool userdict_layout_supported() {
    static const bool ok = [] {
        RimeApi * api = rime_get_api();
        if (!api || !RIME_API_AVAILABLE(api, get_version) || !api->get_version) return false;
        const char * v = api->get_version();
        return v && std::string(v) == "1.18.0";
    }();
    return ok;
}

// 1.18.0 没有公开 Db getter。显式实例化成员指针，由编译器按 librime 头文件
// 解析类型和布局，避免以 name_ 的地址推算相邻成员。版本不匹配仍禁用。
struct UserDbMember {
    using Pointer = rime::an<rime::Db> rime::UserDictionary::*;
    friend Pointer db_member(UserDbMember);
};
template <UserDbMember::Pointer member>
struct UserDbAccess {
    friend UserDbMember::Pointer db_member(UserDbMember) { return member; }
};
template struct UserDbAccess<&rime::UserDictionary::db_>;

rime::an<rime::Db> db_of(const rime::UserDictionary * ud, const std::string & expected_name) {
    if (!ud || !userdict_layout_supported() || ud->name() != expected_name) return nullptr;
    auto db = ud->*db_member(UserDbMember{});
    return db && db->name() == expected_name ? db : nullptr;
}

bool db_in_transaction(const rime::an<rime::Db> & db) {
    auto t = rime::As<rime::Transactional>(db);
    return t && t->in_transaction();
}

// UserDictionary 析构时会提交共享 Db 上未提交的事务，这会让会话刚上屏的词失去退格撤回。
// 只读路径用完的句柄若遇上会话事务未结束，先挂起，等事务结束（下次按键）或部署、关闭前再释放。
struct ParkedUserDict {
    rime::the<rime::UserDictionary> ud;
    rime::an<rime::Db> db;
};
std::vector<ParkedUserDict> & parked_user_dicts() {
    static auto * v = new std::vector<ParkedUserDict>;  // 进程退出时不析构，避免在 librime 卸载后提交
    return *v;
}

struct OpenedUserDict {
    rime::the<rime::UserDictionary> ud;
    rime::an<rime::Db> db;
    bool readonly = false;
    bool ok = false;
    bool was_loaded = false;  // 打开前已被会话加载
    bool tick_valid = false;  // ud->tick() 可用（经 Load 或共享缓存状态）
};

enum class OpenMode {
    Read,   // 已加载的词库原样使用，不提交事务；未加载的打开读取，允许只读回退
    Write,  // 恢复词条：提交会话事务后写入，不允许只读回退
};

// 通过进程内 UserDictionaryComponent 的共享 db_pool_ 获取词库；不另开 LevelDB，不创建不存在的词库。
OpenedUserDict open_shared_user_dict(const std::string & user_data_dir, const std::string & dict_name,
                                     OpenMode mode) {
    OpenedUserDict out;
    if (!userdict_layout_supported() || !userdb_dir_exists(user_data_dir, dict_name)) return out;
    auto * comp = rime::UserDictionary::Require("user_dictionary");
    if (!comp) return out;

    // Schema 接管 cfg 所有权；只调用 RIME_DLL 导出的 Config::Config / SetString
    auto * cfg = new rime::Config();
    cfg->SetString("translator/user_dict", dict_name.c_str());
    cfg->SetString("translator/db_class", "userdb");
    rime::Schema schema("__suzu_userdict__", cfg);
    rime::Ticket ticket(&schema, "translator");

    out.ud.reset(comp->Create(ticket));
    if (!out.ud) return out;
    out.db = db_of(out.ud.get(), dict_name);
    if (!out.db) {
        out.ud.reset();  // 未取到 Db 时句柄未加载，析构不会提交
        return out;
    }

    if (out.db->loaded()) {
        out.was_loaded = true;
        if (mode == OpenMode::Write) {
            if (db_in_transaction(out.db) && !out.ud->CommitPendingTransaction()) return out;
            if (!out.ud->Load()) return out;
        }
        // 已被会话加载时 tick 与会话共享，不需要 Load
        out.tick_valid = true;
        out.readonly = out.db->readonly();
        out.ok = true;
        return out;
    }

    // 先由 db->Open() 直接打开，避免 UserDictionary::Load() 在权限只读失败时误调度 userdb_recovery_task 删除词库
    if (out.db->Open() && out.ud->Load()) {
        out.tick_valid = true;
        out.readonly = out.db->readonly();
        out.ok = true;
        return out;
    }

    if (mode == OpenMode::Read && out.db->OpenReadOnly()) {
        out.readonly = true;
        out.ok = true;
        return out;
    }

    // 读写与只读均无法打开（例如只读文件系统导致无法加 LOCK）
    out.readonly = true;
    out.ok = false;
    return out;
}

// 释放只读句柄：会话事务未结束时挂起，避免析构提交
void dispose_read_handle(OpenedUserDict & opened) {
    if (opened.ud && opened.db && opened.was_loaded && db_in_transaction(opened.db)) {
        parked_user_dicts().push_back({std::move(opened.ud), std::move(opened.db)});
        return;
    }
    opened.ud.reset();
    opened.db.reset();
}

std::string current_tick(const OpenedUserDict & opened) {
    if (opened.tick_valid && opened.ud) return std::to_string(opened.ud->tick());
    std::string tick;
    if (opened.db) opened.db->MetaFetch("/tick", &tick);
    return tick;
}

}  // namespace

void release_idle_user_dict_handles(bool force) {
    auto & v = parked_user_dicts();
    if (v.empty()) return;
    try {
        for (auto it = v.begin(); it != v.end();) {
            if (force || !db_in_transaction(it->db)) {
                it->ud.reset();
                it = v.erase(it);
            } else {
                ++it;
            }
        }
    } catch (...) {
    }
}

UserDictPeek peek_user_dict(const std::string & user_data_dir, const std::string & dict_name) {
    UserDictPeek p;
    if (!userdb_dir_exists(user_data_dir, dict_name)) return p;
    p.exists = true;
    if (!userdict_layout_supported()) return p;
    try {
        auto * comp = rime::UserDictionary::Require("user_dictionary");
        if (!comp) return p;
        auto * cfg = new rime::Config();
        cfg->SetString("translator/user_dict", dict_name.c_str());
        cfg->SetString("translator/db_class", "userdb");
        rime::Schema schema("__suzu_userdict__", cfg);
        rime::Ticket ticket(&schema, "translator");
        OpenedUserDict h;
        h.ud.reset(comp->Create(ticket));
        if (!h.ud) return p;
        h.db = db_of(h.ud.get(), dict_name);
        if (h.db && h.db->loaded()) {
            h.was_loaded = true;
            p.loaded = true;
            p.readonly = h.db->readonly();
            p.tick = std::to_string(h.ud->tick());
        }
        dispose_read_handle(h);  // 未加载时句柄析构什么也不做，不会打开词库
    } catch (...) {
    }
    return p;
}

DeletedDictScan scan_deleted_words_in_dict(const std::string & user_data_dir, const std::string & dict_name,
                                           std::mutex & rime_mu, const std::function<bool()> & should_abort) {
    DeletedDictScan scan;
    scan.dict = dict_name;
    OpenedUserDict opened;
    rime::an<rime::DbAccessor> acc;
    auto finish = [&] {
        std::lock_guard<std::mutex> lk(rime_mu);
        try {
            acc.reset();
            dispose_read_handle(opened);
        } catch (...) {
        }
    };
    try {
        {
            std::lock_guard<std::mutex> lk(rime_mu);
            if (should_abort && should_abort()) {
                scan.aborted = true;
                return scan;
            }
            opened = open_shared_user_dict(user_data_dir, dict_name, OpenMode::Read);
            scan.readonly = opened.readonly;
            if (!opened.ok || !opened.db) {
                scan.readable = false;
            } else {
                scan.readable = true;
                // 迭代器只看已提交数据；内存 tick 可能已前进到尚未提交的学习批次。
                if (!db_in_transaction(opened.db)) scan.tick = current_tick(opened);
                acc = opened.db->QueryAll();
            }
        }
        // LevelDB 迭代器自带快照，可与会话写入交错；每批之间放开 rime_mu，大词库扫描不长时间挡住按键
        constexpr int kBatch = 2048;
        bool more = static_cast<bool>(acc);
        std::string key, value;
        while (more) {
            std::lock_guard<std::mutex> lk(rime_mu);
            if (should_abort && should_abort()) {
                scan.aborted = true;
                break;
            }
            for (int n = 0; n < kBatch; ++n) {
                if (!acc->GetNextRecord(&key, &value)) {
                    more = false;
                    break;
                }
                if (key.empty() || key[0] == '\x01') continue;
                const size_t tab = key.find('\t');
                if (tab == std::string::npos || tab == 0 || tab + 1 >= key.size()) continue;
                rime::UserDbValue v;
                if (!v.Unpack(value)) continue;
                if (v.commits >= 0) continue;

                DeletedWordEntry item;
                item.dict = dict_name;
                item.raw_code = key.substr(0, tab);
                item.code = normalize_display_code(item.raw_code);
                item.text = key.substr(tab + 1);
                scan.entries.push_back(std::move(item));
            }
        }
    } catch (...) {
        scan.readable = false;
    }
    finish();
    return scan;
}

RestoreWordResult restore_deleted_word(const std::string & user_data_dir, const std::string & dict_name,
                                       const std::string & raw_code, const std::string & text) {
    RestoreWordResult res;
    if (!is_safe_dict_name(dict_name) || raw_code.empty() || text.empty()) {
        res.code = RestoreWordResult::Code::NotFound;
        res.error = "词条定位参数无效";
        return res;
    }
    try {
        if (!userdb_dir_exists(user_data_dir, dict_name)) {
            res.code = RestoreWordResult::Code::NotFound;
            res.error = "未找到对应的用户词库";
            return res;
        }
        auto opened = open_shared_user_dict(user_data_dir, dict_name, OpenMode::Write);
        if (!opened.ok || !opened.ud || !opened.db) {
            res.code = RestoreWordResult::Code::ReadOnly;
            res.error = "用户词库为只读或当前无法写入，无法恢复";
            return res;
        }
        if (opened.readonly || opened.ud->readonly()) {
            res.code = RestoreWordResult::Code::ReadOnly;
            res.error = "用户词库为只读，无法恢复";
            return res;
        }

        // 精确定位 key：优先原样 raw_code，其次兼容传入未带尾空格的 code
        std::string matched_raw_code = raw_code;
        std::string matched_key = matched_raw_code + '\t' + text;
        std::string old_val;
        if (!opened.db->Fetch(matched_key, &old_val)) {
            bool found = false;
            if (!raw_code.empty() && raw_code.back() != ' ') {
                const std::string alt_code = raw_code + ' ';
                const std::string alt_key = alt_code + '\t' + text;
                if (opened.db->Fetch(alt_key, &old_val)) {
                    matched_raw_code = alt_code;
                    matched_key = alt_key;
                    found = true;
                }
            } else if (raw_code.size() > 1 && raw_code.back() == ' ') {
                const std::string alt_code = raw_code.substr(0, raw_code.size() - 1);
                const std::string alt_key = alt_code + '\t' + text;
                if (opened.db->Fetch(alt_key, &old_val)) {
                    matched_raw_code = alt_code;
                    matched_key = alt_key;
                    found = true;
                }
            }
            if (!found) {
                res.code = RestoreWordResult::Code::NotFound;
                res.error = "词条记录不存在或已被清理";
                return res;
            }
        }

        res.normalized_code = normalize_display_code(matched_raw_code);
        rime::UserDbValue old_v;
        if (!old_v.Unpack(old_val)) {
            res.code = RestoreWordResult::Code::IoError;
            res.error = "词条记录格式异常，无法恢复";
            return res;
        }
        if (old_v.commits >= 0) {
            // 幂等：已被恢复或已重新学习
            res.code = RestoreWordResult::Code::AlreadyRestored;
            return res;
        }

        // 词条和 /tick 必须进同一批次。失败时先撤销未提交的批次，再核验原始记录。
        auto tx = rime::As<rime::Transactional>(opened.db);
        if (!tx || !opened.ud->NewTransaction()) {
            res.code = RestoreWordResult::Code::IoError;
            res.error = "无法启动词库恢复事务";
            return res;
        }
        struct AbortGuard {
            rime::Transactional & tx;
            ~AbortGuard() { if (tx.in_transaction()) tx.AbortTransaction(); }
        } guard{*tx};
        bool updated = false;
        if (!matched_raw_code.empty() && matched_raw_code.back() == ' ') {
            // 标准 Rime userdb key（末尾带空格）：直接走 UserDictionary::UpdateEntry(+1)，
            // 同步更新 DB、/tick 与进程内共享 CacheState::pending_，当前会话立刻可召回。
            rime::DictEntry entry;
            entry.text = text;
            entry.custom_code = matched_raw_code;
            updated = opened.ud->UpdateEntry(entry, 1);
        } else {
            // 兼容极少数末尾无空格的历史异常 key：原地写回正 commits 并重建内存缓存
            rime::UserDbValue revived = old_v;
            revived.commits = (-old_v.commits) + 1;
            const rime::TickCount next_tick = opened.ud->tick() + 1;
            revived.tick = next_tick;
            updated = opened.db->Update(matched_key, revived.Pack()) && opened.ud->UpdateTickCount(1);
        }

        const bool committed = updated && opened.ud->CommitPendingTransaction();
        if (tx->in_transaction()) tx->AbortTransaction();
        std::string verify_val;
        rime::UserDbValue verify_v;
        const bool read = opened.db->Fetch(matched_key, &verify_val);
        if (!committed || !read || !verify_v.Unpack(verify_val) || verify_v.commits <= 0) {
            // 不覆盖无法确认的落盘状态。Reload 同时清除本次写入留下的内存缓存。
            const bool intact = !tx->in_transaction() && opened.ud->Reload() && read && verify_val == old_val;
            res.code = RestoreWordResult::Code::IoError;
            res.error = intact ? "恢复失败，原记录已保留" : "恢复失败，无法确认词库状态，请重新查询";
            return res;
        }
        if (matched_raw_code.back() != ' ' && !opened.ud->Reload()) {
            res.code = RestoreWordResult::Code::IoError;
            res.error = "词条已写入，刷新词库缓存失败";
            return res;
        }

        res.code = RestoreWordResult::Code::Ok;
        return res;
    } catch (...) {
        res.code = RestoreWordResult::Code::IoError;
        res.error = "恢复词条时发生内部错误";
        return res;
    }
}

}  // namespace suzu::input::native
