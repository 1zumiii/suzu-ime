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

#include "util/json_lite.h"

namespace fs = std::filesystem;

namespace suzu::input::pleroma {

namespace {

const char * const kSelectionFile = "suzu_pleroma.yaml";
const char * const kStatusFile = "suzu_pleroma_status.json";
const char * const kLibraryDir = "pleroma";
const char * const kLibraryFile = "library.json";

struct Model {
    std::string id, title, note, file, vocab;
    std::string role = "generalist";   // generalist：可以单独使用；expert：领域专家，只在组合里用
    // 下载来源，写法同仓库里的 models.json（repo、revision、sha256、size）。没发布的模型留空，设置页显示“下载地址尚未发布”。
    // 远端的词表文件名为 file + ".vocab.txt"，下载后按 vocab 的名字放进库目录
    std::string repo, revision, sha256;
    double size = 0;
};
struct Preset {
    std::string title, a, b;
    std::string name;   // 组合的语义名（如“技术增强”），设置页用作大字；没有时用 title
    double weight_a = 0.5;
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

// ---- library.json：只为这份清单写的极简读取。结构固定为
//   {"models": [{"id": "...", "title": "...", "file": "...", "vocab": "...", "note": "...", "role": "...",
//                "repo": "...", "revision": "...", "sha256": "...", "size": 123}, ...],
//    "presets": [{"title": "...", "name": "技术增强", "a": "id", "b": "id", "weight_a": 0.55}, ...]}
// 值只有字符串与数字，按不可信数据处理：格式不对的条目跳过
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

bool parse_library(const std::string & text, std::vector<Model> * models, std::vector<Preset> * presets) {
    Cursor c{text};
    return c.object([&](const std::string & k) {
        if (k == "models") {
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
                    return c.skip();
                });
                if (ok && !m.id.empty() && !m.file.empty() && !m.vocab.empty()) models->push_back(m);
                return ok;
            });
        }
        if (k == "presets") {
            return c.array([&] {
                Preset p;
                bool ok = c.object([&](const std::string & f) {
                    if (f == "title") return c.str(&p.title);
                    if (f == "name") return c.str(&p.name);
                    if (f == "a") return c.str(&p.a);
                    if (f == "b") return c.str(&p.b);
                    if (f == "weight_a") return c.num(&p.weight_a);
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

bool load_library(const std::string & ud, std::vector<Model> * models, std::vector<Preset> * presets, std::string * err) {
    std::string text;
    if (!read_file(lib_dir(ud) / kLibraryFile, &text)) {
        if (err) *err = "library_missing";
        return false;
    }
    if (!parse_library(text, models, presets)) {
        if (err) *err = "library_invalid";
        models->clear();
        presets->clear();
        return false;
    }
    std::vector<Model> ok;
    for (auto & m : *models) if (plain_name(m.file) && plain_name(m.vocab)) ok.push_back(m);
    models->swap(ok);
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

// 当前选择（suzu_pleroma.yaml 的 pleroma/ 键）。文件由 write_json 写出，每行 "键": 值，字符串加双引号且不含引号；
// 输入法那边由运行时覆盖层按同样的补丁格式读
std::map<std::string, std::string> read_selection(const std::string & ud) {
    std::map<std::string, std::string> out;
    std::string text;
    if (!read_file(fs::u8path(ud) / kSelectionFile, &text)) return out;
    std::istringstream in(text);
    std::string line;
    auto unq = [](std::string s) {
        while (!s.empty() && std::isspace((unsigned char)s.back())) s.pop_back();
        size_t a = 0;
        while (a < s.size() && std::isspace((unsigned char)s[a])) a++;
        s = s.substr(a);
        if (s.size() >= 2 && s.front() == '"' && s.back() == '"') s = s.substr(1, s.size() - 2);
        return s;
    };
    while (std::getline(in, line)) {
        const size_t q = line.find("\"pleroma/");
        if (q == std::string::npos) continue;
        const size_t e = line.find('"', q + 1);
        if (e == std::string::npos) continue;
        const size_t colon = line.find(':', e);
        if (colon == std::string::npos) continue;
        out[line.substr(q + 1, e - q - 1)] = unq(line.substr(colon + 1));
    }
    return out;
}

// YAML 双引号字符串：路径里不允许出现引号、反斜杠与控制字符（校验时已挡掉）
std::string yq(const std::string & s) { return "\"" + s + "\""; }

bool yaml_safe(const std::string & s) {
    for (unsigned char c : s) if (c < 0x20 || c == '"' || c == '\\') return false;
    return true;
}

}  // namespace

SuzuStatus library_json(const std::string & ud, std::string * out) {
    std::vector<Model> models;
    std::vector<Preset> presets;
    std::string err;
    load_library(ud, &models, &presets, &err);
    std::ostringstream o;
    o << "{\"dir\":" << json::quote(lib_dir(ud).u8string()) << ",\"models\":[";
    for (size_t i = 0; i < models.size(); i++) {
        const Model & m = models[i];
        const std::string mp = path_of(ud, m.file), vp = path_of(ud, m.vocab);
        o << (i ? "," : "") << "{\"id\":" << json::quote(m.id) << ",\"title\":" << json::quote(m.title.empty() ? m.id : m.title)
          << ",\"note\":" << json::quote(m.note) << ",\"role\":" << json::quote(m.role == "expert" ? "expert" : "generalist")
          << ",\"file\":" << json::quote(m.file) << ",\"vocab\":" << json::quote(m.vocab)
          << ",\"model_path\":" << json::quote(mp) << ",\"vocab_path\":" << json::quote(vp)
          << ",\"repo\":" << json::quote(m.repo) << ",\"revision\":" << json::quote(m.revision)
          << ",\"sha256\":" << json::quote(m.sha256) << ",\"size\":" << json::number(m.size > 0 ? m.size : 0)
          << ",\"available\":" << (is_file(mp) && is_file(vp) ? "true" : "false") << "}";
    }
    o << "],\"presets\":[";
    for (size_t i = 0; i < presets.size(); i++) {
        const Preset & p = presets[i];
        o << (i ? "," : "") << "{\"title\":" << json::quote(p.title)
          << ",\"name\":" << json::quote(p.name.empty() ? p.title : p.name) << ",\"a\":" << json::quote(p.a) << ",\"b\":" << json::quote(p.b)
          << ",\"weight_a\":" << json::number(p.weight_a) << "}";
    }
    o << "]";
    if (!err.empty()) o << ",\"error\":" << json::quote(err);
    o << "}";
    *out = o.str();
    return SUZU_OK;
}

SuzuStatus read_json(const std::string & ud, std::string * out) {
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
      << ",\"model_single\":" << json::quote(get("pleroma/model_s", ""));
    // 当前组合对应的预设（模型 A、B 与权重都相同）的语义名；没有对应的预设时为空串（自定义组合）
    {
        std::vector<Model> models;
        std::vector<Preset> presets;
        std::string lerr;
        load_library(ud, &models, &presets, &lerr);
        std::string preset;
        for (const auto & p : presets) {
            if (p.a == get("pleroma/id_a", "") && p.b == get("pleroma/id_b", "") && std::fabs(p.weight_a - w) < 0.005) {
                preset = p.name.empty() ? p.title : p.name;
                break;
            }
        }
        o << ",\"preset\":" << json::quote(preset);
    }
    // 实际要加载的模型（与输入法 rerank_processor 的 read_pleroma 同一规则）：关闭、或所需文件不全时为 null。
    // 推理跑在另一个进程里的平台（Android）据此给推理服务传参，不自己判断
    const bool single = get("pleroma/mode", "fused") == "single";
    const std::string la = get(single ? "pleroma/model_s" : "pleroma/model_a", ""),
                      lva = get(single ? "pleroma/vocab_s" : "pleroma/vocab_a", ""),
                      lb = single ? std::string() : get("pleroma/model_b", ""),
                      lvb = single ? std::string() : get("pleroma/vocab_b", "");
    const bool load_ok = (on == "true" || on == "1") && is_file(la) && is_file(lva) && (single || (is_file(lb) && is_file(lvb)));
    if (load_ok) {
        o << ",\"load\":{\"fused\":" << (single ? "false" : "true") << ",\"model\":" << json::quote(la)
          << ",\"vocab\":" << json::quote(lva);
        if (!single) {
            o << ",\"model_b\":" << json::quote(lb) << ",\"vocab_b\":" << json::quote(lvb)
              << ",\"weight_a\":" << json::number(std::min(1.0, std::max(0.0, w)))
              << ",\"schedule\":" << std::min(2, std::max(0, std::atoi(get("pleroma/schedule", "1").c_str())));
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

SuzuStatus write_json(const std::string & ud, const std::string & changes_json, std::string * out_errors) {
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
    load_library(ud, &models, &presets, &lerr);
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
        } else if (k == "mode") {
            if (v.kind != json::Value::String || (v.str != "fused" && v.str != "single")) { errs[k] = "需要 fused 或 single"; continue; }
            sel["pleroma/mode"] = v.str;
        } else if (k == "id_single" && v.kind == json::Value::String && v.str.empty()) {
            sel.erase("pleroma/id_s");   // 改用“模型”页的下载模型：清掉模型库里的单模型选择
            sel.erase("pleroma/model_s");
            sel.erase("pleroma/vocab_s");
        } else if (k == "id_a" || k == "id_b" || k == "id_single") {
            if (v.kind != json::Value::String) { errs[k] = "需要模型 id"; continue; }
            const Model * m = find_model(v.str);
            if (!m) { errs[k] = "模型库里没有这个模型"; continue; }
            const std::string mp = path_of(ud, m->file), vp = path_of(ud, m->vocab);
            if (!is_file(mp) || !is_file(vp)) { errs[k] = "模型文件或词表不在模型库目录里"; continue; }
            if (!yaml_safe(mp) || !yaml_safe(vp)) { errs[k] = "路径含有不支持的字符"; continue; }
            const char * s = k == "id_a" ? "a" : k == "id_b" ? "b" : "s";
            sel[std::string("pleroma/id_") + s] = m->id;
            sel[std::string("pleroma/model_") + s] = mp;
            sel[std::string("pleroma/vocab_") + s] = vp;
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
    std::ostringstream y;
    y << "# 由 Suzu 设置页生成：模型库里的模型（Syzygy 组合推理，或单独使用一个模型库里的模型）。请在设置页里修改。\n"
         "# enabled 为 false 或删除本文件时，输入法回到“模型”页选中的单个模型。mode 为 single 时只用 model_s。\n"
         "patch:\n";
    for (auto & kv : sel) {
        const bool quoted = kv.first.rfind("pleroma/id_", 0) == 0 || kv.first.rfind("pleroma/model_", 0) == 0 ||
                            kv.first.rfind("pleroma/vocab_", 0) == 0;
        if (quoted && !yaml_safe(kv.second)) continue;
        y << "  " << yq(kv.first) << ": " << (quoted ? yq(kv.second) : kv.second) << "\n";
    }
    if (!write_atomic(fs::u8path(ud) / kSelectionFile, y.str())) return SUZU_E_IO;
    return SUZU_OK;
}

SuzuStatus remove_json(const std::string & ud, const std::string & id, std::string * out_errors) {
    auto fail = [&](SuzuStatus st, const std::string & why) {
        if (out_errors) *out_errors = "{\"_\":" + json::quote(why) + "}";
        return st;
    };
    std::vector<Model> models;
    std::vector<Preset> presets;
    std::string lerr;
    load_library(ud, &models, &presets, &lerr);
    const Model * m = nullptr;
    for (const auto & x : models) if (x.id == id) m = &x;
    if (!m) return fail(SUZU_E_NOT_FOUND, "模型库里没有这个模型");

    auto sel = read_selection(ud);
    auto get = [&](const char * k) {
        auto it = sel.find(k);
        return it == sel.end() ? std::string() : it->second;
    };
    const std::string on = get("pleroma/enabled");
    if (on == "true" || on == "1") {
        const bool single = get("pleroma/mode") == "single";
        const bool used = single ? get("pleroma/id_s") == id : (get("pleroma/id_a") == id || get("pleroma/id_b") == id);
        if (used) return fail(SUZU_E_VALIDATION, "正在使用这个模型。请先切换到其他模型，再删除。");
    }

    std::error_code ec;
    const fs::path mp = fs::u8path(path_of(ud, m->file));
    if (fs::exists(mp, ec) && !fs::remove(mp, ec)) return fail(SUZU_E_IO, "模型文件正被占用，稍后再试。");
    bool shared = false;
    for (const auto & x : models) if (x.id != m->id && x.vocab == m->vocab) shared = true;
    if (!shared) {
        const fs::path vp = fs::u8path(path_of(ud, m->vocab));
        if (fs::exists(vp, ec) && !fs::remove(vp, ec)) return fail(SUZU_E_IO, "词表文件正被占用，稍后再试。");
    }
    return SUZU_OK;
}

}  // namespace suzu::input::pleroma
