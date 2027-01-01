#include "hollow/engine.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string_view>

#include "hollow/legacy_words.h"
#include "input/grammar.h"
#include "input/section_file.h"
#include "input/spelling.h"
#include "input/word_index.h"
#include "logic/t9.h"
#include "sync/userdb_sync.h"
#include "util/json_lite.h"

namespace suzu::input::hollow {

namespace fs = std::filesystem;

namespace {

std::string read_file(const fs::path & p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

}  // namespace

bool write_file(const std::string & path, const std::string & text) {
    const fs::path p = fs::u8path(path);
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    fs::path tmp = p;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << text;
        out.close();
        if (!out) { fs::remove(tmp, ec); return false; }
    }
    fs::rename(tmp, p, ec);
    if (!ec) return true;
    std::error_code ignored;
    fs::remove(tmp, ignored);
    return false;
}

std::string index_dir(const std::string & user_dir) { return (fs::u8path(user_dir) / "suzu" / "index").u8string(); }

std::shared_ptr<Assets> load_assets(const std::string & user_dir, const std::string & shared_dir, Overrides how,
                                    std::vector<config::Source> * watch, std::vector<std::string> * notes, std::string * err) {
    // 先找 first，再找 second
    const std::string & first = how == Overrides::All ? user_dir : shared_dir;
    const std::string & second = how == Overrides::PatchesOnly ? user_dir : shared_dir;
    config::Loader loader(first == second ? std::vector<std::string>{first} : std::vector<std::string>{first, second});
    std::vector<config::Source> seen;
    std::string code_problem;
    struct Report {                              // 中途失败也要交出看过的文件
        ~Report() {
            *watch = loader.sources();
            // 同一个文件找过几次时留最早的状态：读到一半被改了也能发现
            std::stable_sort(seen.begin(), seen.end(), [](const auto & x, const auto & y) { return x.path < y.path; });
            seen.erase(std::unique(seen.begin(), seen.end(), [](const auto & x, const auto & y) { return x.path == y.path; }), seen.end());
            watch->insert(watch->end(), seen.begin(), seen.end());
            *notes = loader.problems();
            if (!problem.empty()) notes->push_back(problem);
        }
        config::Loader & loader;
        std::vector<config::Source> & seen;
        std::vector<config::Source> * watch;
        std::vector<std::string> * notes;
        const std::string & problem;
    } report{loader, seen, watch, notes, code_problem};

    const auto defaults = loader.flat("default", err);
    if (!defaults) return nullptr;
    const auto base = session::FlatConfig::parse(*defaults);
    const std::string schema_id = base.get_string("schema_list/@0/schema").value_or("");
    if (schema_id.empty()) { *err = "default.yaml 里没有方案"; return nullptr; }
    auto a = std::make_shared<Assets>();
    a->user_dir = user_dir;
    a->shared_dir = shared_dir;
    a->schema_id = schema_id;
    const auto flat = loader.flat(schema_id + ".schema", err, &a->yaml);
    if (!flat) return nullptr;
    auto config = std::make_shared<session::FlatConfig>(session::FlatConfig::parse(*flat));
    a->config = config;
    a->schema_name = config->get_string("schema/name").value_or(schema_id);
    a->dict = config->get_string("translator/dictionary").value_or("");
    if (config->get_bool("melt_eng/enable_user_dict").value_or(false)) a->english = config->get_string("melt_eng/dictionary").value_or("");

    std::vector<std::string> files = session::dictionary_files(a->dict, first, second, &seen);
    for (const auto & pack : config->get_list("translator/packs"))      // 用户导入的词库
        for (auto & f : session::dictionary_files(pack, first, second, &seen)) files.push_back(std::move(f));
    const std::string cache = index_dir(user_dir);
    const CacheUse use(&a->indexes);
    a->words = WordIndex::load(files, cache, err);
    if (!a->words) return nullptr;

    std::vector<std::string> syllables;
    for (size_t i = 0; i < a->words->syllable_count(); i++) syllables.push_back(a->words->syllable(static_cast<uint16_t>(i)));
    RuleSpelling::Options so;
    so.typo_rules = config->get_bool("llm_rerank/typo").value_or(true);
    if (logic::t9::active(*config)) {             // 数字是拼写的键；一个数字对几个字母不是误触
        so.keys += "23456789";
        so.typo_rules = false;
        so.keypad = 4;
    }
    a->spelling = std::make_shared<RuleSpelling>(syllables, config->get_list("speller/algebra"), so);
    a->tables = session::Tables::load(config, {user_dir, shared_dir, cache, &seen}, *a->words, files, *a->spelling);
    a->options = session::read_options(*config, a->tables, &base);

    if (const std::string id = config->get_string(session::kCodeScheme).value_or(""); !id.empty() && !logic::t9::active(*config)) {   // 九键上没有字母，打不了形码
        a->code = session::load_code_scheme(id, user_dir, shared_dir, cache, &seen, &code_problem);   // 读不了时照常用拼音
        a->mixed_pinyin = config->get_bool(session::kCodeMixed).value_or(false);
    }

    const std::string lang = config->get_string("grammar/language").value_or("");
    if (!lang.empty()) {
        for (const std::string & dir : {user_dir, shared_dir}) {
            std::error_code ec;
            const fs::path p = fs::u8path(dir) / fs::u8path(lang + ".gram");
            seen.push_back(config::stat_source(p.u8string()));
            if (!fs::is_regular_file(p, ec)) continue;
            std::string why;                                             // 读不了时不用语法模型，照常输入
            if (auto g = Grammar::open(p.u8string(), &why)) a->grammar = std::make_shared<GrammarScorer>(std::move(g), a->options.score);
            break;
        }
    }
    for (int i = 0;; i++) {
        const std::string at = "switches/@" + std::to_string(i);
        if (config->get_keys(at).empty()) break;
        const auto name = config->get_string(at + "/name");
        const auto reset = config->get_int(at + "/reset");
        if (name && reset) a->switches.push_back({*name, *reset != 0});
        if (name) a->options_all.push_back(*name);
    }
    a->kept = base.get_list("switcher/save_options");
    std::string ignored;
    // 旧引擎在 user.yaml 里记住的开关。这个文件常变，不列入要留意的文件
    config::Loader old({user_dir});
    if (auto f = old.flat("user", &ignored)) {
        const auto user = session::FlatConfig::parse(*f);
        for (const auto & name : a->kept) if (auto on = user.get_bool("var/option/" + name)) a->old_kept.push_back({name, *on});
    }
    return a;
}

bool prebuild_index(const std::string & user_dir, const std::string & shared_dir, const std::string & installed_dir) {
    set_source_alias(shared_dir, installed_dir);
    std::vector<config::Source> watch;
    std::vector<std::string> notes;
    std::string err;
    return load_assets(user_dir, shared_dir, Overrides::All, &watch, &notes, &err) != nullptr;
}

namespace {

bool find_word(const WordIndex & w, WordIndex::Range r, std::string_view rest, const std::string & text) {
    if (rest.empty()) {
        const auto same = w.words(r);
        for (uint32_t i = 0; i < same.count; i++) if (w.word_text(same.begin + i) == text) return true;
        return false;
    }
    for (size_t n = 1; n <= std::min<size_t>(rest.size(), 6); n++) {
        const int id = w.syllable_id(std::string(rest.substr(0, n)));
        if (id < 0) continue;
        const auto next = w.descend(r, static_cast<uint16_t>(id));
        if (!next.empty() && find_word(w, next, rest.substr(n), text)) return true;
    }
    return false;
}

}  // namespace

bool has_word(const WordIndex & words, const std::string & code, const std::string & text) {
    return !code.empty() && find_word(words, words.all_codes(), code, text);
}

// ------------------------------------------------------------------ 引擎

Engine::Engine(std::shared_ptr<const Assets> assets, logic::SessionState & state, logic::AiBackend * ai)
    : assets_(std::move(assets)), state_(state), ai_(ai), core_(assets_->words, assets_->spelling, assets_->options) {
    core_.set_scorer(assets_->grammar);
    core_.set_table(assets_->code.table, assets_->mixed_pinyin);
    if (!core_.words().open(file(assets_->dict + ".words.tsv"), &error_)) error_ = error_.empty() ? "用户词文件不可用" : error_;
    else if (core_.words().skipped_lines()) error_ = "用户词文件有损坏，只用了读得出的部分";
    std::string ignored;                         // 短语读不了时照常输入，只是记不住新的
    core_.use_phrases(assets_->config->get_bool("suzu_personal/phrases").value_or(true));
    core_.phrases().open(file(assets_->dict + ".phrases.tsv"), &ignored);
    if (assets_->code.table) {                   // 各方案的编码不同，词各记各的
        core_.use_codes(assets_->config->get_bool(session::kCodeWords).value_or(true), assets_->config->get_bool(session::kCodeOrder).value_or(false));
        core_.code_words().open(file(assets_->code.id + ".code_words.tsv"), &ignored);
        core_.code_made().open(file(assets_->code.id + ".code_made.tsv"), &ignored);
    }
    core_.habits().open(file("spelling_habits.tsv"));
    for (const auto & [name, on] : assets_->old_kept) kept_[name] = on;
    std::ifstream in(fs::u8path(file("options.tsv")));
    std::string name;
    for (int on = 0; in >> name >> on;) kept_[name] = on != 0;
    import_legacy();
}

void Engine::keep(const std::string & option, bool value) {
    const auto & names = assets_->kept;
    if (std::find(names.begin(), names.end(), option) == names.end()) return;
    const auto it = kept_.find(option);
    if (it != kept_.end() && it->second == value) return;
    kept_[option] = value;
    std::string out;
    for (const auto & [name, on] : kept_) out += name + "\t" + (on ? "1" : "0") + "\n";
    write_file(file("options.tsv"), out);
}

std::string Engine::file(const std::string & name) const {
    return (fs::u8path(assets_->user_dir) / "suzu" / fs::u8path(name)).u8string();
}

std::vector<std::pair<std::string, std::string>> Engine::dicts() const {
    std::vector<std::pair<std::string, std::string>> v{{assets_->dict, ""}};
    if (!assets_->english.empty()) v.push_back({assets_->english, "/"});
    return v;
}

namespace {
// 已并入过的文件：每行一个名字和它当时的特征
std::map<std::string, std::string> read_marks(const std::string & path) {
    std::map<std::string, std::string> done;
    const std::string text = read_file(fs::u8path(path));
    for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find('\n', at), text.size()), tab = text.find('\t', at);
        if (tab < end) done[text.substr(at, tab - at)] = text.substr(tab + 1, end - tab - 1);
        at = end + 1;
    }
    return done;
}

bool write_marks(const std::string & path, const std::map<std::string, std::string> & done) {
    std::string out;
    for (const auto & [name, sig] : done) if (!sig.empty()) out += name + "\t" + sig + "\n";
    return write_file(path, out);
}
}  // namespace

void Engine::import_legacy() {
    if (!core_.words().persistent()) return;
    const std::string mark = file("legacy_import.tsv");
    auto done = read_marks(mark);
    bool changed = false;
    for (const auto & [name, prefix] : dicts()) {
        const std::string sig = legacy_signature(assets_->user_dir, name);
        if (sig.empty() || done[name] == sig) continue;
        const auto old = read_legacy(assets_->user_dir, name, prefix);
        if (!old) { error_ = "旧用户词库读取失败：" + name; continue; }   // 不记完成，下次启动再试
        if (old->damaged) error_ = "旧用户词库有损坏，只导入了读得出的部分：" + name;
        // 有文件正被占用：先用读得出的，另记一笔，下次启动再读。没读全之前不反复并入，免得每次启动都把冷下来的词抬热
        const std::string now = old->unreadable ? sig + ":partial" : sig;
        if (done[name] == now) continue;
        if (old->damaged) lost_.push_back(name);
        core_.words().merge(old->entries, old->tick);
        if (!core_.words().saved()) continue;
        imported_ += old->entries.size();
        skipped_ += old->skipped;
        done[name] = now;
        changed = true;
    }
    if (changed) write_marks(mark, done);
}

// 同步目录里有本机自己的快照（Rime 的同步与备份、本引擎的同步都写在那里）。刚导入的旧词库不全、用户词是空的，
// 或者快照比用户词还新，说明丢过数据：从快照补回来。平时只看一眼文件头。
// 丢数据只会发生在引擎没开着的时候，每个词典看过一次就够，换引擎时不再看
Recovery Engine::plan_recovery(std::set<std::string> & seen) {
    Recovery r{assets_->user_dir, core_.words().tick(), {}};
    if (!core_.words().persistent()) return r;
    for (const auto & [name, prefix] : dicts()) {
        bool wanted = std::find(lost_.begin(), lost_.end(), name) != lost_.end();
        if (!seen.insert(name).second && !wanted) continue;
        if (!wanted) {
            wanted = true;
            const bool english = !prefix.empty();
            core_.words().each([&](const WordKey & k, const UserWords::Record &) { if ((k.code[0] == '/') == english) wanted = false; });
        }
        r.dicts.push_back({name, prefix, wanted, {}});
    }
    lost_.clear();
    return r;
}

void read_snapshots(Recovery & r) {
    const std::string id = sync::installation_id(r.user_dir);
    if (id.empty()) return;
    const fs::path root = fs::u8path(sync::sync_dir(r.user_dir)), dir = root / fs::u8path(id);
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) {            // 连不上时只等这一次
        r.reached = fs::is_directory(root, ec);
        return;
    }
    for (auto & d : r.dicts) {
        const fs::path path = dir / fs::u8path(d.name + ".userdb.txt");
        if (!fs::is_regular_file(path, ec) || (!d.wanted && snapshot_tick(path.u8string()) <= r.tick)) continue;
        d.found = parse_snapshot(read_file(path), d.prefix);
    }
}

void Engine::recover(const Recovery & r, std::set<std::string> & seen) {
    if (!r.reached) {
        for (const auto & d : r.dicts) {
            seen.erase(d.name);
            if (d.wanted) lost_.push_back(d.name);
        }
        return;
    }
    for (const auto & d : r.dicts) {
        if (d.found.damaged || d.found.entries.empty()) continue;
        core_.words().merge(d.found.entries, d.found.tick);
        imported_ += d.found.entries.size();
    }
}

std::optional<SyncJob> Engine::begin_sync(const std::string & sync_dir, const std::string & own_id) {
    // 用户词文件用不了时，内存里的不全：不能拿它覆盖本机的快照
    if (own_id.empty() || !core_.words().persistent()) return std::nullopt;
    SyncJob job;
    job.sync_dir = sync_dir;
    job.own_id = own_id;
    job.marks_file = file("sync_merged.tsv");
    job.marks = read_marks(job.marks_file);
    job.tick = core_.words().tick();
    for (const auto & [name, prefix] : dicts()) job.dicts.push_back({name, prefix, {}, {}});
    return job;
}

// 别的设备的快照留在同步目录里，每份只并入一次：再并一次会把已经冷下来的词又抬高。
// 特征是内容的哈希与并入后的时刻。用户词的时刻比它还早，说明词库被清空或换回了旧的，要重新并入
void read_peers(SyncJob & job) {
    std::error_code ec;
    for (auto & dict : job.dicts) {
        const std::string leaf = dict.name + ".userdb.txt";
        for (const auto & d : fs::directory_iterator(fs::u8path(job.sync_dir), ec)) {
            const std::string peer = d.path().filename().u8string();
            if (peer == job.own_id) continue;
            const fs::path f = d.path() / fs::u8path(leaf);
            if (!fs::is_regular_file(f, ec)) continue;
            const std::string text = read_file(f), hash = std::to_string(hash64(text.data(), text.size())) + ":";
            const std::string mark = peer + "/" + leaf;
            const auto seen = job.marks.find(mark);
            if (seen != job.marks.end() && seen->second.compare(0, hash.size(), hash) == 0 &&
                std::strtoull(seen->second.c_str() + hash.size(), nullptr, 10) <= job.tick) continue;
            LegacyWords w = parse_snapshot(text, dict.prefix);
            if (w.damaged) { job.ok = false; continue; }   // 别的设备照常并入，但要让用户知道没有同步完整
            dict.peers.push_back({mark, hash, std::move(w)});
        }
    }
}

void Engine::merge_peers(SyncJob & job) {
    // 等着读快照时换过引擎，用户词文件可能用不了了：不能写出不全的
    if (!core_.words().persistent()) { job.ok = false; return; }
    for (auto & dict : job.dicts) {
        for (const auto & p : dict.peers) {
            core_.words().merge(p.words.entries, p.words.tick);
            if (!core_.words().saved()) continue;
            job.marks[p.mark] = p.hash + std::to_string(core_.words().tick());
            job.changed = true;
        }
        dict.own = write_snapshot(core_.words(), dict.name, job.own_id, dict.prefix);
    }
    job.ok = job.ok && core_.words().saved();
}

bool Engine::exchange_words(const LegacyWords * remote, std::string * before, std::string * after, uint64_t * tick) {
    UserWords & words = core_.words();
    if (!words.persistent()) return false;       // 用户词文件用不了，内存里的不全
    // 各端的词典名与设备 id 不同，写成一样的，内容相同时快照也相同
    if (before) *before = write_snapshot(words, "suzu", "suzu", "");
    if (remote) {
        words.merge(remote->entries, remote->tick);
        if (!words.saved()) return false;
    }
    if (after) *after = write_snapshot(words, "suzu", "suzu", "");
    if (tick) *tick = words.tick();
    return true;
}

bool write_own(SyncJob & job) {
    const fs::path dir = fs::u8path(job.sync_dir) / fs::u8path(job.own_id);
    for (const auto & d : job.dicts)
        if (!d.own.empty()) job.ok = write_file((dir / fs::u8path(d.name + ".userdb.txt")).u8string(), d.own) && job.ok;
    if (job.changed) write_marks(job.marks_file, job.marks);
    return job.ok;
}

namespace {
std::optional<std::string> prefix_of(const Engine & e, const std::string & name) {
    for (const auto & [n, prefix] : e.dicts()) if (n == name) return prefix;
    return std::nullopt;
}
}  // namespace

bool Engine::backup(const std::string & name, const std::string & path, const std::string & own_id) const {
    const auto prefix = prefix_of(*this, name);
    auto & self = const_cast<Engine &>(*this);
    return prefix && write_file(path, write_snapshot(self.core_.words(), name, own_id, *prefix));
}

int Engine::restore(const std::string & path) {
    const std::string text = read_file(fs::u8path(path)), key = "#@/db_name\t";
    const size_t at = text.find(key);
    if (at == std::string::npos) return -1;
    std::string name = text.substr(at + key.size(), text.find_first_of("\r\n", at) - at - key.size());
    const LegacyWords w = parse_snapshot(text, !assets_->english.empty() && name == assets_->english ? "/" : "");
    if (w.damaged) return -1;
    core_.words().merge(w.entries, w.tick);
    return core_.words().saved() ? static_cast<int>(w.entries.size()) : -1;
}

int Engine::export_text(const std::string & name, const std::string & path) const {
    const auto prefix = prefix_of(*this, name);
    if (!prefix) return -1;
    std::string out = "# Rime user dictionary export\n#@/db_name\t" + name + "\n";
    int n = 0;
    const_cast<Engine &>(*this).core_.words().each([&](const WordKey & k, const UserWords::Record & r) {
        if (r.c <= 0 || (!k.code.empty() && k.code[0] == '/') != !prefix->empty()) return;
        out += k.text + "\t" + k.code.substr(prefix->size()) + "\t" + std::to_string(r.c) + "\n";
        n++;
    });
    return write_file(path, out) ? n : -1;
}

int Engine::import_text(const std::string & name, const std::string & path) {
    const auto prefix = prefix_of(*this, name);
    std::ifstream in(fs::u8path(path), std::ios::binary);
    if (!prefix || !in) return -1;
    std::vector<UserWords::Entry> v;
    const uint64_t now = core_.words().tick();
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const size_t a = line.find('\t'), b = a == std::string::npos ? a : line.find('\t', a + 1);
        if (a == std::string::npos) continue;
        const int c = b == std::string::npos ? 1 : std::max(1, std::atoi(line.c_str() + b + 1));
        if (auto e = from_legacy(line.substr(a + 1, b == std::string::npos ? b : b - a - 1) + "\t" + line.substr(0, a), c, c, now, *prefix)) v.push_back(std::move(*e));
    }
    core_.words().merge(v, now);
    return core_.words().saved() ? static_cast<int>(v.size()) : -1;
}

int Engine::import_old(const std::string & name) {
    const auto w = read_legacy(assets_->user_dir, name, name == assets_->english ? "/" : "");
    if (!w) return -1;
    core_.words().merge(w->entries, w->tick);
    return core_.words().saved() ? static_cast<int>(w->entries.size()) : -1;
}

std::string Engine::status_fields() const {
    auto & self = const_cast<Engine &>(*this);
    return "\"input_engine\":\"hollow\",\"code_scheme\":" + json::quote(assets_->code.table ? assets_->code.id : std::string()) + ",\"index_words\":" + std::to_string(assets_->words->word_count()) +
           ",\"index_mapped\":" + (assets_->words->mapped() ? "true" : "false") + ",\"grammar\":" + (assets_->grammar ? "true" : "false") +
           ",\"user_words\":" + std::to_string(self.core_.words().size()) + ",\"user_words_saved\":" + (self.core_.words().saved() ? "true" : "false") +
           ",\"ignored_keys\":" + std::to_string(assets_->options.ignored_keys) + ",\"imported\":" + std::to_string(imported_) + ",\"import_skipped\":" + std::to_string(skipped_) + ",\"error\":" + json::quote(error_);
}

// ------------------------------------------------------------------ 会话

namespace {

int32_t utf16_units(const std::string & s) {
    int32_t n = 0;
    for (unsigned char c : s) if ((c & 0xC0) != 0x80) n += c >= 0xF0 ? 2 : 1;
    return n;
}

session::Env env_of(Engine & e, bool * late) {
    session::Env v;
    v.property = [late](const std::string & name, const std::string & value) { if (name == "_suzu_stale") *late = value == "1"; };
    v.schema_id = e.assets().schema_id;
    v.user_dir = e.assets().user_dir;
    v.shared_dir = e.assets().shared_dir;
    v.config = e.assets().config;
    v.tables = e.assets().tables;
    v.ai = e.ai();
    return v;
}

}  // namespace

Session::Session(std::shared_ptr<Engine> engine) : engine_(std::move(engine)), s_(engine_->core(), engine_->state(), env_of(*engine_, &late_)) {
    for (const auto & [name, on] : engine_->kept()) s_.set_option(name, on);
    for (const auto & [name, on] : engine_->assets().switches) s_.set_option(name, on);
    last_ = s_.view().view;
}

Session::~Session() { settle(); }

bool Session::take(Output o) {
    handled_ = o.handled;
    commit_ += o.commit;
    if (o.commit_id) {
        commit_id_ = o.commit_id;
        waiting_.push_back(o.commit_id);
    }
    last_ = std::move(o.view);
    return handled_;
}

void Session::settle() {
    for (uint64_t id : std::exchange(waiting_, {})) s_.receipt(id, true);
}

void Session::commit_result(uint64_t id, bool ok) {
    const auto it = std::find(waiting_.begin(), waiting_.end(), id);
    if (it == waiting_.end()) return;
    waiting_.erase(it);
    s_.receipt(id, ok);
}

// 空格、标点会把首选上屏：候选还没经过模型时先补排。数字是照着眼前的候选选的，不能在这时换顺序
static bool commits_first(int code, int mods) {
    if (mods & (kRelease | kControl | kAlt)) return false;
    return code >= 0x20 && code < 0x7f && code != '\'' && !std::isalnum(code);
}

void Session::key(int code, int mods, bool without_model) {
    if (unranked_ && commits_first(code, mods)) refresh();
    settle();
    late_ = false;
    take(s_.key(code, mods, without_model));
    if (!(mods & kRelease)) unranked_ = without_model && composing();
}
bool Session::select(uint64_t t, int i) { settle(); return take(s_.select(t, i)); }
bool Session::highlight(uint64_t t, int i) { return take(s_.highlight(t, i)); }
bool Session::act(uint64_t t, int i, const std::string & action) { settle(); return take(s_.act(t, i, action)); }
bool Session::forget(uint64_t t, int i) { settle(); return take(s_.forget(t, i)); }
void Session::page(bool backward) { key(backward ? kPageUp : kPageDown, 0); }
void Session::leave(Blur how) { settle(); take(s_.blur(how)); }
void Session::set_caret(int pos) {
    take(s_.set_caret(static_cast<uint32_t>(std::max(0, pos - static_cast<int>(last_.raw.size() - last_.rest.size())))));
}
bool Session::refresh() {
    if (!composing() || last_.page || last_.highlighted > 0) return false;
    if (!unranked_ && (!last_.picked.empty() || last_.caret != last_.rest.size())) return false;
    late_ = unranked_ = false;
    return take(s_.refresh(last_.query_id));
}
void Session::host_edit(logic::EditKey kind, int count) {
    settle();
    s_.host_edit(kind, count);
    handled_ = true;
}
// 打空时占一行候选的提示。它不在会话的候选里，点它、按空格都选不中
static std::string tip_of(const Snapshot & v) { return v.pinyin_key ? std::string("按 ") + v.pinyin_key + " 用拼音查" : std::string(); }

std::vector<std::pair<std::string, std::string>> Session::list(size_t start, size_t limit) {
    auto l = s_.list(start, limit);
    if (std::string tip = tip_of(last_); l.empty() && !start && limit && !tip.empty()) l.push_back({std::move(tip), {}});
    return l;
}
void Session::set_option(const std::string & name, bool value) { take(s_.set_option(name, value)); }

SnapshotData Session::snapshot(bool handled) {
    SnapshotData d;
    d.handled = handled;
    if (!commit_.empty()) d.commit_text = std::exchange(commit_, {});
    d.commit_id = std::exchange(commit_id_, 0);

    // 预编辑：已选的文字，后面跟按音节分开的编码。分隔用的空格不算编码，前端据此换算点击位置
    const Snapshot & v = last_;
    d.preedit = v.picked;
    const int32_t picked = utf16_units(v.picked);
    int32_t units = picked, caret = picked;
    size_t cut = 0;
    for (size_t i = v.hidden; i < v.rest.size(); i++) {
        if (i == v.caret) caret = units;         // 光标贴着前一个音节，不隔着空格
        while (cut < v.cuts.size() && v.cuts[cut] < i) cut++;
        if (i > v.hidden && cut < v.cuts.size() && v.cuts[cut] == i && v.rest[i] != '\'' && v.rest[i - 1] != '\'') { d.preedit += ' '; units++; }
        const unsigned char c = static_cast<unsigned char>(v.rest[i]);
        d.preedit += v.rest[i];
        if ((c & 0xC0) != 0x80) units += c >= 0xF0 ? 2 : 1;
    }
    d.preedit_caret = v.caret >= v.rest.size() ? units : caret;
    d.preedit_sel_start = picked;
    d.preedit_sel_end = v.caret && v.caret < v.rest.size() ? caret : units;
    if (!v.raw.empty()) {
        d.raw_input = v.raw;
        d.commit_preview = v.preview;
    }

    for (size_t i = 0; i < v.candidates.size(); i++) {
        CandidateData c;
        c.text = v.candidates[i];
        if (i < v.comments.size() && !v.comments[i].empty()) c.comment = v.comments[i];
        const Options & opt = engine_->assets().options;
        c.label = i < opt.select_labels.size() ? opt.select_labels[i] : i < opt.select_keys.size() ? std::string(1, opt.select_keys[i]) : std::to_string((i + 1) % 10);
        d.candidates.push_back(std::move(c));
    }
    if (std::string tip = tip_of(v); d.candidates.empty() && !tip.empty()) {
        CandidateData c;
        c.text = std::move(tip);
        c.label = " ";                           // 不显示序号
        d.candidates.push_back(std::move(c));
    }
    d.highlighted = v.highlighted;
    d.page_size = static_cast<uint32_t>(engine_->assets().options.page_size);
    d.page_no = static_cast<uint32_t>(v.page);
    d.is_last_page = v.last_page;
    d.page_token = v.candidates.empty() ? 0 : v.page_token;

    d.schema_id = engine_->assets().schema_id;
    d.schema_name = engine_->assets().code.table ? engine_->assets().code.name : engine_->assets().schema_name;
    d.composing = v.policy.composing;
    d.ascii_mode = option("ascii_mode");
    d.full_shape = option("full_shape");
    d.ascii_punct = option("ascii_punct");
    d.simplified = option("simplification");
    return d;
}

}  // namespace suzu::input::hollow
