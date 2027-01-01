#include "settings/pleroma.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <vector>

#include "logic/runtime_overrides.h"
#include "settings/assets.h"
#include "util/json_lite.h"

namespace fs = std::filesystem;

namespace suzu::input::pleroma {

namespace {

const char * const kSelectionFile = "suzu_pleroma.yaml";
const char * const kStatusFile = "suzu_pleroma_status.json";
const char * const kLibraryDir = "pleroma";
const char * const kLibraryFile = "library.json";
const char * const kHashCache = ".asset_hashes";

// 本核心能运行的模型特性。名录里 requires 列了别的特性的模型不显示（旧核心跑不了新架构）
const char * const kCapabilities[] = {"diff_attn"};

struct Model {
    std::string id, title, note, file, vocab;
    std::string role = "generalist";   // generalist：可以单独使用；expert：领域专家，只在组合里用
    // 下载来源，写法同仓库里的 models.json（repo、revision、sha256、size）。没发布的模型留空，设置页显示“下载地址尚未发布”。
    // 远端的词表文件名为 vocab_remote，缺省为 file + ".vocab.txt"；下载后按 vocab 的名字放进库目录
    std::string repo, revision, sha256, vocab_remote, vocab_sha256;
    double size = 0, vocab_size = 0;
    std::vector<std::string> needs;   // 名录的 requires
};
struct Preset {
    std::string id, name, title, a, b;   // name：组合的语义名（如“技术增强”），设置页用作大字，没有时用 title；id：稳定标识
    double weight_a = 0.5;
    double refine_weight = -1;   // 汇流时精排占多少；负数 = 没写，用核心的默认值
};

// 名录与目录：catalog 是随安装包发的 pleroma.json（可为空，空时读用户目录下的 pleroma/library.json），
// models_dir 是“模型”页的下载目录，里面已有的同一文件直接引用，不再下载（可为空）
struct Paths {
    std::string ud, catalog, models_dir;
};

bool read_file(const fs::path & p, std::string * out) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    std::ostringstream o;
    o << in.rdbuf();
    *out = o.str();
    return true;
}

bool write_atomic(const fs::path & p, const std::string & text) {
    fs::path tmp = p;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << text;
        out.flush();
        if (!out) {
            std::error_code ec;
            fs::remove(tmp, ec);
            return false;
        }
    }
    std::error_code ec;
    fs::rename(tmp, p, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

// ---- pleroma.json / library.json：只为这份清单写的极简读取。结构固定为
//   {"schema": 1,
//    "models": [{"id": "...", "title": "...", "file": "...", "vocab": "...", "note": "...", "role": "...",
//                "repo": "...", "revision": "...", "sha256": "...", "size": 123,
//                "vocab_remote": "...", "vocab_sha256": "...", "vocab_size": 123, "requires": ["..."]}, ...],
//    "presets": [{"id": "...", "name": "...", "title": "...", "a": "id", "b": "id", "weight_a": 0.55}, ...]}
// 值只有字符串、数字与字符串数组，按不可信数据处理：格式不对的条目跳过
struct Cursor {
    const std::string & s;
    size_t i = 0;
    void ws() { while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t')) i++; }
    bool eat(char c) { ws(); if (i < s.size() && s[i] == c) { i++; return true; } return false; }
    bool str(std::string * out) {
        ws();
        if (i >= s.size() || s[i] != '"') return false;
        i++;
        out->clear();
        while (i < s.size() && s[i] != '"') {
            char c = s[i++];
            if (c == '\\' && i < s.size()) {
                char e = s[i++];
                switch (e) {
                    case 'n': out->push_back('\n'); break;
                    case 't': out->push_back('\t'); break;
                    case 'u': return false;   // 清单里用不到 \u 转义
                    default: out->push_back(e); break;
                }
            } else {
                out->push_back(c);
            }
        }
        if (i >= s.size()) return false;
        i++;
        return true;
    }
    bool num(double * out) {
        ws();
        size_t j = i;
        while (j < s.size() && (std::isdigit((unsigned char)s[j]) || s[j] == '.' || s[j] == '-' || s[j] == 'e' || s[j] == 'E' || s[j] == '+')) j++;
        if (j == i) return false;
        *out = std::atof(s.substr(i, j - i).c_str());
        i = j;
        return true;
    }
    // 跳过一个任意值（未知的键）
    bool skip() {
        ws();
        if (i >= s.size()) return false;
        if (s[i] == '"') { std::string t; return str(&t); }
        if (s[i] == '{' || s[i] == '[') {
            const char open = s[i], close = open == '{' ? '}' : ']';
            int depth = 0;
            bool in_str = false;
            for (; i < s.size(); i++) {
                const char c = s[i];
                if (in_str) { if (c == '\\') i++; else if (c == '"') in_str = false; continue; }
                if (c == '"') in_str = true;
                else if (c == open) depth++;
                else if (c == close && --depth == 0) { i++; return true; }
            }
            return false;
        }
        while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']') i++;
        return true;
    }
    // 对象：逐个键调 f(key)，f 负责读值并返回是否成功
    template <class F> bool object(F f) {
        if (!eat('{')) return false;
        if (eat('}')) return true;
        do {
            std::string k;
            if (!str(&k) || !eat(':') || !f(k)) return false;
        } while (eat(','));
        return eat('}');
    }
    template <class F> bool array(F f) {
        if (!eat('[')) return false;
        if (eat(']')) return true;
        do {
            if (!f()) return false;
        } while (eat(','));
        return eat(']');
    }
};

// refiners 与 models 同一写法，不带词表。单独成一项，旧版本不认识这个键，会跳过
bool parse_library(const std::string & text, std::vector<Model> * models, std::vector<Preset> * presets,
                   std::vector<Model> * refiners) {
    Cursor c{text};
    return c.object([&](const std::string & k) {
        if (k == "models" || k == "refiners") {
            const bool refiner = k == "refiners";
            return c.array([&] {
                Model m;
                bool ok = c.object([&](const std::string & f) {
                    if (f == "id") return c.str(&m.id);
                    if (f == "title") return c.str(&m.title);
                    if (f == "note") return c.str(&m.note);
                    if (f == "file") return c.str(&m.file);
                    if (f == "vocab") return c.str(&m.vocab);
                    if (f == "role") return c.str(&m.role);
                    if (f == "repo") return c.str(&m.repo);
                    if (f == "revision") return c.str(&m.revision);
                    if (f == "sha256") return c.str(&m.sha256);
                    if (f == "size") return c.num(&m.size);
                    if (f == "vocab_remote") return c.str(&m.vocab_remote);
                    if (f == "vocab_sha256") return c.str(&m.vocab_sha256);
                    if (f == "vocab_size") return c.num(&m.vocab_size);
                    if (f == "requires") {
                        return c.array([&] {
                            std::string r;
                            if (!c.str(&r)) return false;
                            m.needs.push_back(r);
                            return true;
                        });
                    }
                    return c.skip();
                });
                if (ok && !m.id.empty() && !m.file.empty() && (refiner || !m.vocab.empty())) (refiner ? refiners : models)->push_back(m);
                return ok;
            });
        }
        if (k == "presets") {
            return c.array([&] {
                Preset p;
                bool ok = c.object([&](const std::string & f) {
                    if (f == "id") return c.str(&p.id);
                    if (f == "name") return c.str(&p.name);
                    if (f == "title") return c.str(&p.title);
                    if (f == "a") return c.str(&p.a);
                    if (f == "b") return c.str(&p.b);
                    if (f == "weight_a") return c.num(&p.weight_a);
                    if (f == "refine_weight") return c.num(&p.refine_weight);
                    return c.skip();
                });
                if (ok && !p.a.empty() && !p.b.empty()) presets->push_back(p);
                return ok;
            });
        }
        return c.skip();
    });
}

// 清单里的文件名只能是库目录下的单个文件名，不能带路径
bool plain_name(const std::string & n) {
    return !n.empty() && n.find('/') == std::string::npos && n.find('\\') == std::string::npos && n != "." && n != "..";
}

fs::path lib_dir(const std::string & ud) { return fs::u8path(ud) / kLibraryDir; }

bool supported(const Model & m) {
    for (const auto & r : m.needs) {
        bool ok = false;
        for (const char * c : kCapabilities) if (r == c) ok = true;
        if (!ok) return false;
    }
    return true;
}

// 读名录：有随包的 pleroma.json 就用它，否则用用户目录里的 library.json（开发时手放的清单）。
// 文件名带路径或需要本核心不支持的特性的模型去掉；引用了去掉的模型的推荐组合也去掉
bool load_library(const Paths & ps, std::vector<Model> * models, std::vector<Preset> * presets, std::string * err,
                  std::vector<Model> * refiners = nullptr) {
    std::string text;
    std::vector<Model> found;
    if (!(!ps.catalog.empty() && read_file(fs::u8path(ps.catalog), &text)) && !read_file(lib_dir(ps.ud) / kLibraryFile, &text)) {
        if (err) *err = "library_missing";
        return false;
    }
    if (!parse_library(text, models, presets, &found)) {
        if (err) *err = "library_invalid";
        models->clear();
        presets->clear();
        return false;
    }
    if (refiners) {
        for (const auto & m : found) if (plain_name(m.file) && supported(m)) refiners->push_back(m);
    }
    std::vector<Model> ok;
    for (auto & m : *models) {
        if (!plain_name(m.file) || !plain_name(m.vocab) || !supported(m)) continue;
        if (!m.vocab_remote.empty() && !plain_name(m.vocab_remote)) continue;
        ok.push_back(m);
    }
    models->swap(ok);
    std::vector<Preset> kept;
    for (auto & p : *presets) {
        bool a = false, b = false;
        for (const auto & m : *models) { a = a || m.id == p.a; b = b || m.id == p.b; }
        if (a && b) kept.push_back(p);
    }
    presets->swap(kept);
    return true;
}

std::string path_of(const std::string & ud, const std::string & name) {
    // 用正斜杠：Windows 也认，且写进 YAML 双引号字符串时不会被当成转义（yaml_safe 不收反斜杠）
    return (lib_dir(ud) / fs::u8path(name)).generic_u8string();
}

bool is_file(const std::string & p) {
    std::error_code ec;
    return fs::is_regular_file(fs::u8path(p), ec);
}

uint64_t as_size(double v) { return v > 0 && std::isfinite(v) ? (uint64_t)v : 0; }

// 模型与词表的本地路径：库目录里有（大小与名录一致，词表还要校验值一致）就用库目录的；否则在“模型”页的下载目录里找 SHA-256 一致的同一文件，
// 找到就直接引用它。都没有时返回库目录里的位置（文件不存在，available 为 false）
struct Resolved {
    std::string model, vocab;
    bool available = false;
    bool owned = true;   // 模型文件在库目录里（false：引用的是“模型”页下载的文件，由那边管理）
};

Resolved resolve(const Paths & ps, const Model & m) {
    const std::string own = lib_dir(ps.ud).generic_u8string();
    std::vector<std::string> others;
    if (!ps.models_dir.empty()) {
        others.push_back(ps.models_dir);
    }
    const auto model_dir = fs::u8path(ps.models_dir);
    if (model_dir.filename() == ".suzu-models") {
        // macOS 和 Android 把已安装的单模型放在各自的子目录。Android 当前模型也可位于用户目录。
        std::error_code ec;
        fs::directory_iterator it(model_dir, ec), end;
        for (; !ec && it != end; it.increment(ec)) {
            const auto name = it->path().filename().u8string();
            std::error_code type_error;
            if (!name.empty() && name.front() != '.' && it->is_directory(type_error)) {
                others.push_back(it->path().generic_u8string());
            }
        }
        others.push_back(ps.ud);
    }
    const std::string cache = (lib_dir(ps.ud) / kHashCache).generic_u8string();
    Resolved r;
    r.model = assets::locate({m.file, m.sha256, as_size(m.size)}, own, others, cache);
    if (model_dir.filename() == ".suzu-models" && !r.model.empty()) {
        // 优先复用同一套权重与词表，避免引用其他单模型目录里的同款词表。
        const auto parent = fs::u8path(r.model).parent_path().generic_u8string();
        const auto candidate = std::find(others.begin(), others.end(), parent);
        if (candidate != others.end()) std::rotate(others.begin(), candidate, candidate + 1);
    }
    // 词表多个模型共用且很小：库目录里的也按校验值认，损坏时显示为需下载，由安装器换上校验通过的一份
    r.vocab = assets::locate({m.vocab, m.vocab_sha256, as_size(m.vocab_size), true}, own, others, cache);
    r.available = !r.model.empty() && !r.vocab.empty();
    if (r.model.empty()) r.model = path_of(ps.ud, m.file);
    if (r.vocab.empty()) r.vocab = path_of(ps.ud, m.vocab);
    std::error_code ec;
    r.owned = !r.available || fs::is_regular_file(lib_dir(ps.ud) / fs::u8path(m.file), ec);
    return r;
}

// 精排模型的本地路径，没下载时为空。库目录里改过名字的同一文件也认（按 SHA-256）
std::string refiner_file(const Paths & ps, const Model & m) {
    const std::string own = lib_dir(ps.ud).generic_u8string();
    return assets::locate({m.file, m.sha256, as_size(m.size)}, own, {own}, (lib_dir(ps.ud) / kHashCache).generic_u8string());
}

// 两个路径是否指同一个文件
bool same_file(const std::string & a, const std::string & b) {
    if (a.empty() || b.empty()) return false;
    std::error_code ec;
    return fs::equivalent(fs::u8path(a), fs::u8path(b), ec) && !ec;
}

// 与运行时共用补丁读取规则，只保留本文件负责的键。
std::map<std::string, std::string> read_selection(const std::string & ud) {
    std::map<std::string, std::string> out;
    std::string text;
    if (!read_file(fs::u8path(ud) / kSelectionFile, &text)) return out;
    for (auto & [key, value] : logic::RuntimeOverrides::parse_patch_yaml(text)) {
        if (key.rfind("pleroma/", 0) == 0) out.emplace(key, std::move(value));
    }
    return out;
}

// YAML 双引号字符串：路径里不允许出现引号、反斜杠与控制字符（校验时已挡掉）
std::string yq(const std::string & s) { return "\"" + s + "\""; }

bool yaml_safe(const std::string & s) {
    for (unsigned char c : s) if (c < 0x20 || c == '"' || c == '\\') return false;
    return true;
}

// 选择时按名录记下各槽位文件应有的大小与词表校验值（键 pleroma/model_<槽位>_size、vocab_<槽位>_size、
// vocab_<槽位>_sha256）。输入法进程里没有名录，加载前凭这几项核对，与设置页、Android 的加载计划同一规则（见 slot_ready）
void record_expect(std::map<std::string, std::string> * sel, const std::string & s, const Model & m) {
    const auto put = [&](const std::string & k, const std::string & v) {
        if (v.empty() || v == "0") sel->erase(k); else (*sel)[k] = v;
    };
    put("pleroma/model_" + s + "_size", std::to_string(as_size(m.size)));
    put("pleroma/vocab_" + s + "_size", std::to_string(as_size(m.vocab_size)));
    std::string sha = m.vocab_sha256;
    for (auto & c : sha) if (c >= 'A' && c <= 'F') c = (char)(c - 'A' + 'a');
    put("pleroma/vocab_" + s + "_sha256", sha.size() == 64 ? sha : std::string());
}

void forget_slot(std::map<std::string, std::string> * sel, const std::string & s) {
    for (const char * k : {"pleroma/id_", "pleroma/model_", "pleroma/vocab_"}) sel->erase(k + s);
    for (const char * k : {"pleroma/model_%_size", "pleroma/vocab_%_size", "pleroma/vocab_%_sha256"}) {
        std::string key = k;
        key.replace(key.find('%'), 1, s);
        sel->erase(key);
    }
}

// 槽位的文件现在能不能加载：用资产定位同一套检查（assets::locate，只看文件自己的位置）——
// 权重大小与记下的一致；词表大小与校验值都一致（校验值按 路径+大小+修改时间 缓存在库目录，同一个文件只算一次）。
// 没记下的项（旧版写的选择、名录里没给）只看文件在不在
bool slot_ready(const std::string & ud, const std::map<std::string, std::string> & sel, const std::string & s) {
    const auto get = [&](const std::string & k) {
        auto it = sel.find(k);
        return it == sel.end() ? std::string() : it->second;
    };
    const std::string cache = (lib_dir(ud) / kHashCache).generic_u8string();
    const auto ok = [&](const std::string & path, const std::string & size, const std::string & sha) {
        if (path.empty()) return false;
        const fs::path p = fs::u8path(path);
        const auto parent = p.has_parent_path() ? p.parent_path().u8string() : ".";
        assets::Want want{p.filename().u8string(), sha, std::strtoull(size.c_str(), nullptr, 10), !sha.empty()};
        return !assets::locate(want, parent, {}, cache).empty();
    };
    return ok(get("pleroma/model_" + s), get("pleroma/model_" + s + "_size"), "") &&
           ok(get("pleroma/vocab_" + s), get("pleroma/vocab_" + s + "_size"), get("pleroma/vocab_" + s + "_sha256"));
}

// 这两个模型在预设里的精排占比，不分先后；没有这个预设或没写时为负数。汇流不能改两个模型的配比，所以不看 weight_a
double preset_refine_weight(const std::vector<Preset> & presets, const std::string & a, const std::string & b) {
    for (const auto & p : presets)
        if ((p.a == a && p.b == b) || (p.a == b && p.b == a))
            return p.refine_weight >= 0 && p.refine_weight <= 1 ? p.refine_weight : -1;
    return -1;
}

// 选择里各槽位（a、b、单独使用 s）引用的模型：按名录重新定位路径。“模型”页删掉或重新下载了被引用的文件后，
// 下一次写选择时路径跟着更新；找不到时保留原值，由输入法报加载失败
void refresh_paths(const Paths & ps, const std::vector<Model> & models, std::map<std::string, std::string> * sel) {
    for (const char * s : {"a", "b", "s"}) {
        auto it = sel->find(std::string("pleroma/id_") + s);
        if (it == sel->end()) continue;
        for (const auto & m : models) {
            if (m.id != it->second) continue;
            const Resolved r = resolve(ps, m);
            if (r.available && yaml_safe(r.model) && yaml_safe(r.vocab)) {
                (*sel)[std::string("pleroma/model_") + s] = r.model;
                (*sel)[std::string("pleroma/vocab_") + s] = r.vocab;
            }
            record_expect(sel, s, m);
        }
    }
}

bool selection_on(const std::map<std::string, std::string> & sel) {
    auto it = sel.find("pleroma/enabled");
    return it != sel.end() && (it->second == "true" || it->second == "1");
}

// 已启用的选择正在用的槽位
std::vector<const char *> active_slots(const std::map<std::string, std::string> & sel) {
    if (!selection_on(sel)) return {};
    auto it = sel.find("pleroma/mode");
    if (it != sel.end() && it->second == "single") return {"s"};
    return {"a", "b"};
}

// 已启用的选择现在能不能加载：用到的槽位都 slot_ready
bool selection_ready(const std::string & ud, const std::map<std::string, std::string> & sel) {
    const auto slots = active_slots(sel);
    if (slots.empty()) return false;
    for (const char * s : slots) if (!slot_ready(ud, sel, s)) return false;
    return true;
}

// 写选择文件（补丁格式）。路径与 id 用双引号，含不支持字符的跳过
bool save_selection(const std::string & ud, const std::map<std::string, std::string> & sel) {
    std::ostringstream y;
    y << "# 由 Suzu 设置页生成：模型库里的模型（Syzygy 组合推理，或单独使用一个模型库里的模型）。请在设置页里修改。\n"
         "# enabled 为 false 或删除本文件时，输入法回到“模型”页选中的单个模型。mode 为 single 时只用 model_s。\n"
         "patch:\n";
    for (auto & kv : sel) {
        const bool quoted = kv.first.rfind("pleroma/id_", 0) == 0 || kv.first.rfind("pleroma/model_", 0) == 0 ||
                            kv.first.rfind("pleroma/vocab_", 0) == 0 || kv.first == "pleroma/refiner";
        if (quoted && !yaml_safe(kv.second)) continue;
        y << "  " << yq(kv.first) << ": " << (quoted ? yq(kv.second) : kv.second) << "\n";
    }
    return write_atomic(fs::u8path(ud) / kSelectionFile, y.str());
}

std::string picker_title(const Model & m, const std::string & title) {
    const std::string prefix = "Suzu-Pleroma-";
    if (title.size() <= prefix.size() || title.compare(0, prefix.size(), prefix) != 0) return title;

    const auto code = title.substr(prefix.size());
    auto label = m.note.substr(0, std::min(m.note.find("（"), m.note.find('(')));
    const auto end = label.find_last_not_of(" \t");
    if (end == std::string::npos) return code;
    label.resize(end + 1);
    return code + "（" + label + "）";
}

SuzuStatus library_json_impl(const Paths & ps, std::string * out) {
    std::vector<Model> models;
    std::vector<Preset> presets;
    std::string err;
    std::vector<Model> refiners;
    load_library(ps, &models, &presets, &err, &refiners);
    std::ostringstream o;
    o << "{\"dir\":" << json::quote(lib_dir(ps.ud).u8string()) << ",\"capabilities\":[";
    bool first = true;
    for (const char * c : kCapabilities) { o << (first ? "" : ",") << json::quote(c); first = false; }
    const auto item = [&](size_t i, const Model & m, const Resolved & r, const char * role) {
        const auto & title = m.title.empty() ? m.id : m.title;
        o << (i ? "," : "") << "{\"id\":" << json::quote(m.id) << ",\"title\":" << json::quote(title)
          << ",\"note\":" << json::quote(m.note) << ",\"role\":" << json::quote(role)
          << ",\"file\":" << json::quote(m.file) << ",\"vocab\":" << json::quote(m.vocab)
          << ",\"model_path\":" << json::quote(r.model) << ",\"vocab_path\":" << json::quote(r.vocab)
          << ",\"repo\":" << json::quote(m.repo) << ",\"revision\":" << json::quote(m.revision)
          << ",\"sha256\":" << json::quote(m.sha256) << ",\"size\":" << json::number(m.size > 0 ? m.size : 0)
          << ",\"vocab_remote\":" << json::quote(m.vocab_remote.empty() && !m.vocab.empty() ? m.file + ".vocab.txt" : m.vocab_remote)
          << ",\"vocab_sha256\":" << json::quote(m.vocab_sha256) << ",\"vocab_size\":" << json::number(m.vocab_size > 0 ? m.vocab_size : 0)
          << ",\"available\":" << (r.available ? "true" : "false") << ",\"owned\":" << (r.owned ? "true" : "false")
          << ",\"picker_title\":" << json::quote(picker_title(m, title)) << "}";
    };
    o << "],\"models\":[";
    for (size_t i = 0; i < models.size(); i++)
        item(i, models[i], resolve(ps, models[i]), models[i].role == "expert" ? "expert" : "generalist");
    o << "],\"refiners\":[";
    for (size_t i = 0; i < refiners.size(); i++) {
        Resolved r;
        r.model = refiner_file(ps, refiners[i]);
        r.available = !r.model.empty();
        if (!r.available) r.model = path_of(ps.ud, refiners[i].file);
        item(i, refiners[i], r, "refiner");
    }
    o << "],\"presets\":[";
    for (size_t i = 0; i < presets.size(); i++) {
        const Preset & p = presets[i];
        o << (i ? "," : "") << "{\"title\":" << json::quote(p.title)
          << ",\"name\":" << json::quote(p.name.empty() ? p.title : p.name) << ",\"a\":" << json::quote(p.a) << ",\"b\":" << json::quote(p.b)
          << ",\"weight_a\":" << json::number(p.weight_a) << ",\"id\":" << json::quote(p.id) << "}";
    }
    o << "]";
    if (!err.empty()) o << ",\"error\":" << json::quote(err);
    o << "}";
    *out = o.str();
    return SUZU_OK;
}

SuzuStatus read_json_impl(const Paths & ps, std::string * out) {
    const std::string & ud = ps.ud;
    auto sel = read_selection(ud);
    auto get = [&](const char * k, const char * def) {
        auto it = sel.find(k);
        return it == sel.end() ? std::string(def) : it->second;
    };
    const std::string on = get("pleroma/enabled", "false");
    double w = std::atof(get("pleroma/weight_a", "0.5").c_str());
    if (!std::isfinite(w)) w = 0.5;
    std::ostringstream o;
    o << "{\"enabled\":" << (on == "true" || on == "1" ? "true" : "false")
      << ",\"id_a\":" << json::quote(get("pleroma/id_a", "")) << ",\"id_b\":" << json::quote(get("pleroma/id_b", ""))
      << ",\"weight_a\":" << json::number(w) << ",\"schedule\":" << std::atoi(get("pleroma/schedule", "1").c_str())
      << ",\"model_a\":" << json::quote(get("pleroma/model_a", "")) << ",\"model_b\":" << json::quote(get("pleroma/model_b", ""))
      << ",\"mode\":" << json::quote(get("pleroma/mode", "fused") == "single" ? "single" : "fused")
      << ",\"id_single\":" << json::quote(get("pleroma/id_s", ""))
      << ",\"model_single\":" << json::quote(get("pleroma/model_s", ""))
      << ",\"refine\":" << (is_file(get("pleroma/refiner", "")) ? "true" : "false");
    double refine_weight = std::atof(get("pleroma/refine_weight", "-1").c_str());
    // 当前组合对应的预设（模型 A、B 与权重都相同）的语义名；没有对应的预设时为空串（自定义组合）
    {
        std::vector<Model> models;
        std::vector<Preset> presets;
        std::string lerr;
        load_library(ps, &models, &presets, &lerr);
        // 旧版本保存的选择没有这一项，按名录补上
        if (!presets.empty()) refine_weight = preset_refine_weight(presets, get("pleroma/id_a", ""), get("pleroma/id_b", ""));
        std::string preset;
        for (const auto & p : presets) {
            if (p.a == get("pleroma/id_a", "") && p.b == get("pleroma/id_b", "") && std::fabs(p.weight_a - w) < 0.005) {
                preset = p.name.empty() ? p.title : p.name;
                break;
            }
        }
        o << ",\"preset\":" << json::quote(preset);
        // 旧版选择用名录补足本次检查；持久化交给显式写入，避免读取时覆盖另一进程刚保存的选择。
        for (const char * s : active_slots(sel)) {
            if (sel.count(std::string("pleroma/vocab_") + s + "_sha256")) continue;
            for (const auto & m : models) {
                if (m.id != get((std::string("pleroma/id_") + s).c_str(), "")) continue;
                record_expect(&sel, s, m);
            }
        }
    }
    // 实际要加载的模型（与输入法 rerank_processor 的 read_pleroma 同一规则）：关闭、或所需文件不全时为 null。
    // 推理跑在另一个进程里的平台（Android）据此给推理服务传参，不自己判断
    const bool single = get("pleroma/mode", "fused") == "single";
    const std::string la = get(single ? "pleroma/model_s" : "pleroma/model_a", ""),
                      lva = get(single ? "pleroma/vocab_s" : "pleroma/vocab_a", ""),
                      lb = single ? std::string() : get("pleroma/model_b", ""),
                      lvb = single ? std::string() : get("pleroma/vocab_b", "");
    const bool load_ok = selection_ready(ud, sel);
    if (load_ok) {
        o << ",\"load\":{\"fused\":" << (single ? "false" : "true") << ",\"model\":" << json::quote(la)
          << ",\"vocab\":" << json::quote(lva);
        if (!single) {
            o << ",\"model_b\":" << json::quote(lb) << ",\"vocab_b\":" << json::quote(lvb)
              << ",\"weight_a\":" << json::number(std::min(1.0, std::max(0.0, w)))
              << ",\"schedule\":" << std::min(2, std::max(0, std::atoi(get("pleroma/schedule", "1").c_str())));
            // 精排是可选的：文件不在就不给，组合照常加载
            const std::string refiner = get("pleroma/refiner", "");
            std::error_code ec;
            if (!refiner.empty() && fs::is_regular_file(fs::u8path(refiner), ec)) {
                o << ",\"refiner\":" << json::quote(refiner);
                if (refine_weight >= 0 && refine_weight <= 1) o << ",\"refine_weight\":" << json::number(refine_weight);
            }
        }
        o << "}";
    } else {
        o << ",\"load\":null";
    }
    std::string st;
    if (read_file(fs::u8path(ud) / kStatusFile, &st)) {
        while (!st.empty() && (st.back() == '\n' || st.back() == '\r')) st.pop_back();
        if (!st.empty() && st.front() == '{' && st.back() == '}') o << ",\"status\":" << st;
    }
    o << "}";
    *out = o.str();
    return SUZU_OK;
}

SuzuStatus write_json_impl(const Paths & ps, const std::string & changes_json, std::string * out_errors) {
    const std::string & ud = ps.ud;
    std::vector<std::pair<std::string, json::Value>> changes;
    std::string perr;
    if (!json::parse_flat_object(changes_json, &changes, &perr)) {
        if (out_errors) *out_errors = "{\"_\":" + json::quote(perr) + "}";
        return SUZU_E_VALIDATION;
    }
    auto sel = read_selection(ud);
    std::map<std::string, std::string> errs;
    std::vector<Model> models;
    std::vector<Preset> presets;
    std::string lerr;
    std::vector<Model> refiners;
    load_library(ps, &models, &presets, &lerr, &refiners);
    refresh_paths(ps, models, &sel);
    auto find_model = [&](const std::string & id) -> const Model * {
        for (const auto & m : models) if (m.id == id) return &m;
        return nullptr;
    };
    for (const auto & kv : changes) {
        const std::string & k = kv.first;
        const json::Value & v = kv.second;
        if (k == "enabled") {
            if (v.kind != json::Value::Bool) { errs[k] = "需要 true 或 false"; continue; }
            sel["pleroma/enabled"] = v.b ? "true" : "false";
        } else if (k == "weight_a") {
            if (v.kind != json::Value::Number || !std::isfinite(v.num) || v.num < 0 || v.num > 1) { errs[k] = "需要 0 到 1 之间的数"; continue; }
            char b[32];
            std::snprintf(b, sizeof b, "%.4f", std::round(v.num * 10000) / 10000);
            sel["pleroma/weight_a"] = b;
        } else if (k == "schedule") {
            if (v.kind != json::Value::Number || v.num < 0 || v.num > 2 || v.num != std::floor(v.num)) { errs[k] = "需要 0、1 或 2"; continue; }
            sel["pleroma/schedule"] = std::to_string((int)v.num);
        } else if (k == "refine") {
            // 组合打分之后要不要精排。单独使用一个模型时不起作用，选择留着
            if (v.kind != json::Value::Bool) { errs[k] = "需要 true 或 false"; continue; }
            if (!v.b) { sel.erase("pleroma/refiner"); continue; }
            const std::string path = refiners.empty() ? std::string() : refiner_file(ps, refiners.front());
            if (path.empty()) { errs[k] = "精排模型还没下载"; continue; }
            if (!yaml_safe(path)) { errs[k] = "路径含有不支持的字符"; continue; }
            sel["pleroma/refiner"] = path;
        } else if (k == "mode") {
            if (v.kind != json::Value::String || (v.str != "fused" && v.str != "single")) { errs[k] = "需要 fused 或 single"; continue; }
            sel["pleroma/mode"] = v.str;
        } else if (k == "id_single" && v.kind == json::Value::String && v.str.empty()) {
            forget_slot(&sel, "s");   // 改用“模型”页的下载模型：清掉模型库里的单模型选择
        } else if (k == "id_a" || k == "id_b" || k == "id_single") {
            if (v.kind != json::Value::String) { errs[k] = "需要模型 id"; continue; }
            const Model * m = find_model(v.str);
            if (!m) { errs[k] = "模型库里没有这个模型"; continue; }
            const Resolved r = resolve(ps, *m);
            if (!r.available) { errs[k] = "模型文件或词表还没下载"; continue; }
            if (!yaml_safe(r.model) || !yaml_safe(r.vocab)) { errs[k] = "路径含有不支持的字符"; continue; }
            const char * s = k == "id_a" ? "a" : k == "id_b" ? "b" : "s";
            sel[std::string("pleroma/id_") + s] = m->id;
            sel[std::string("pleroma/model_") + s] = r.model;
            sel[std::string("pleroma/vocab_") + s] = r.vocab;
            record_expect(&sel, s, *m);
        } else {
            errs[k] = "未知的设置项";
        }
    }
    if (!errs.empty()) {
        std::ostringstream o;
        o << "{";
        bool first = true;
        for (auto & e : errs) { o << (first ? "" : ",") << json::quote(e.first) << ":" << json::quote(e.second); first = false; }
        o << "}";
        if (out_errors) *out_errors = o.str();
        return SUZU_E_VALIDATION;
    }
    if (!presets.empty()) {
        const double r = preset_refine_weight(presets, sel["pleroma/id_a"], sel["pleroma/id_b"]);
        for (const char * k : {"pleroma/id_a", "pleroma/id_b"}) if (sel[k].empty()) sel.erase(k);
        if (r < 0) sel.erase("pleroma/refine_weight");
        else sel["pleroma/refine_weight"] = json::number(r);
    }
    if (!save_selection(ud, sel)) return SUZU_E_IO;
    return SUZU_OK;
}

SuzuStatus remove_json_impl(const Paths & ps, const std::string & id, std::string * out_errors) {
    const std::string & ud = ps.ud;
    auto fail = [&](SuzuStatus st, const std::string & why) {
        if (out_errors) *out_errors = "{\"_\":" + json::quote(why) + "}";
        return st;
    };
    std::vector<Model> models;
    std::vector<Preset> presets;
    std::string lerr;
    std::vector<Model> refiners;
    load_library(ps, &models, &presets, &lerr, &refiners);
    for (const auto & x : refiners) {
        if (x.id != id) continue;
        const std::string path = refiner_file(ps, x);
        auto cur = read_selection(ud);
        if (!active_slots(cur).empty() && std::string(active_slots(cur).front()) == "a" && same_file(cur["pleroma/refiner"], path))
            return fail(SUZU_E_VALIDATION, "正在使用这个模型。请先切换到其他模型，再删除。");
        std::error_code rec;
        if (!path.empty() && !fs::remove(fs::u8path(path), rec)) return fail(SUZU_E_IO, "模型文件正被占用，稍后再试。");
        return SUZU_OK;
    }
    const Model * m = nullptr;
    for (const auto & x : models) if (x.id == id) m = &x;
    if (!m) return fail(SUZU_E_NOT_FOUND, "模型库里没有这个模型");

    auto sel = read_selection(ud);
    for (const char * s : active_slots(sel)) {
        auto it = sel.find(std::string("pleroma/id_") + s);
        if (it != sel.end() && it->second == id) return fail(SUZU_E_VALIDATION, "正在使用这个模型。请先切换到其他模型，再删除。");
    }

    // 只删库目录里的文件；引用的是“模型”页下载的文件时，由那边删除
    const Resolved r = resolve(ps, *m);
    if (r.available && !r.owned) return fail(SUZU_E_VALIDATION, "这个模型与“模型”页共用同一个文件，请在“模型”页里删除。");
    std::error_code ec;
    const fs::path mp = lib_dir(ud) / fs::u8path(m->file);
    if (fs::exists(mp, ec) && !fs::remove(mp, ec)) return fail(SUZU_E_IO, "模型文件正被占用，稍后再试。");
    bool shared = false;
    for (const auto & x : models) if (x.id != m->id && x.vocab == m->vocab) shared = true;
    if (!shared) {
        const fs::path vp = lib_dir(ud) / fs::u8path(m->vocab);
        if (fs::exists(vp, ec) && !fs::remove(vp, ec)) return fail(SUZU_E_IO, "词表文件正被占用，稍后再试。");
    }
    return SUZU_OK;
}

}  // namespace

SuzuStatus read_json(const std::string & ud, std::string * out) { return read_json_impl({ud, "", ""}, out); }

SuzuStatus read_json(const std::string & ud, const std::string & catalog, const std::string & models_dir, std::string * out) {
    return read_json_impl({ud, catalog, models_dir}, out);
}

SuzuStatus library_json(const std::string & ud, std::string * out) { return library_json_impl({ud, "", ""}, out); }

SuzuStatus library_json(const std::string & ud, const std::string & catalog, const std::string & models_dir, std::string * out) {
    return library_json_impl({ud, catalog, models_dir}, out);
}

SuzuStatus write_json(const std::string & ud, const std::string & changes_json, std::string * out_errors) {
    return write_json_impl({ud, "", ""}, changes_json, out_errors);
}

SuzuStatus write_json(const std::string & ud, const std::string & catalog, const std::string & models_dir,
                      const std::string & changes_json, std::string * out_errors) {
    return write_json_impl({ud, catalog, models_dir}, changes_json, out_errors);
}

SuzuStatus remove_json(const std::string & ud, const std::string & id, std::string * out_errors) {
    return remove_json_impl({ud, "", ""}, id, out_errors);
}

SuzuStatus remove_json(const std::string & ud, const std::string & catalog, const std::string & models_dir,
                       const std::string & id, std::string * out_errors) {
    return remove_json_impl({ud, catalog, models_dir}, id, out_errors);
}

bool references(const std::string & ud, const std::string & path) {
    auto sel = read_selection(ud);
    for (const char * s : active_slots(sel)) {
        for (const char * k : {"pleroma/model_", "pleroma/vocab_"}) {
            auto it = sel.find(std::string(k) + s);
            if (it != sel.end() && same_file(it->second, path)) return true;
        }
    }
    return false;
}

bool load_ready(const std::string & ud) { return selection_ready(ud, read_selection(ud)); }

bool load_ready(const std::string & ud, const std::unordered_map<std::string, std::string> & selection) {
    return selection_ready(ud, {selection.begin(), selection.end()});
}

std::optional<double> refine_default(const std::string & ud, const std::string & catalog, const std::string & a, const std::string & b) {
    std::vector<Model> models;
    std::vector<Preset> presets;
    std::string err;
    load_library({ud, catalog, ""}, &models, &presets, &err);
    const double r = preset_refine_weight(presets, a, b);
    return r < 0 ? std::nullopt : std::optional<double>(r);
}

}  // namespace suzu::input::pleroma
