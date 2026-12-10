#include "settings/models/model_manager.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

#include "settings/pleroma.h"
#include "settings/settings.h"
#include "util/json_lite.h"

namespace fs = std::filesystem;

namespace suzu::input::models {

namespace {

fs::path path_from_utf8(const std::string & s) {
    return fs::u8path(s);
}

std::string path_to_utf8(const fs::path & p) {
    return p.u8string();
}

// ------------------------------------------------------------------ 纯 C++17 SHA-256

class Sha256 {
 public:
    Sha256() { reset(); }

    void reset() {
        h_ = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
              0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
        buf_len_ = 0;
        total_bits_ = 0;
    }

    void update(const uint8_t * data, size_t len) {
        for (size_t i = 0; i < len; ++i) {
            buf_[buf_len_++] = data[i];
            if (buf_len_ == 64) {
                transform(buf_.data());
                total_bits_ += 512;
                buf_len_ = 0;
            }
        }
    }

    std::string final_hex() {
        total_bits_ += static_cast<uint64_t>(buf_len_) * 8;
        buf_[buf_len_++] = 0x80;
        if (buf_len_ > 56) {
            while (buf_len_ < 64) buf_[buf_len_++] = 0;
            transform(buf_.data());
            buf_len_ = 0;
        }
        while (buf_len_ < 56) buf_[buf_len_++] = 0;
        for (int i = 7; i >= 0; --i) {
            buf_[buf_len_++] = static_cast<uint8_t>((total_bits_ >> (i * 8)) & 0xffu);
        }
        transform(buf_.data());

        static const char kHex[] = "0123456789abcdef";
        std::string out;
        out.reserve(64);
        for (uint32_t v : h_) {
            for (int shift = 28; shift >= 0; shift -= 4) {
                out.push_back(kHex[(v >> shift) & 0xfu]);
            }
        }
        return out;
    }

 private:
    static uint32_t rotr(uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); }

    void transform(const uint8_t block[64]) {
        static const uint32_t k[64] = {
            0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
            0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
            0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
            0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
            0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
            0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
            0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
            0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

        uint32_t w[64]{};
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<uint32_t>(block[i * 4]) << 24) |
                   (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
                   (static_cast<uint32_t>(block[i * 4 + 2]) << 8) |
                   static_cast<uint32_t>(block[i * 4 + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }

        uint32_t a = h_[0], b = h_[1], c = h_[2], d = h_[3];
        uint32_t e = h_[4], f = h_[5], g = h_[6], h = h_[7];

        for (int i = 0; i < 64; ++i) {
            uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            uint32_t ch = (e & f) ^ ((~e) & g);
            uint32_t temp1 = h + S1 + ch + k[i] + w[i];
            uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t temp2 = S0 + maj;

            h = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }

        h_[0] += a;
        h_[1] += b;
        h_[2] += c;
        h_[3] += d;
        h_[4] += e;
        h_[5] += f;
        h_[6] += g;
        h_[7] += h;
    }

    std::array<uint32_t, 8> h_{};
    std::array<uint8_t, 64> buf_{};
    size_t buf_len_ = 0;
    uint64_t total_bits_ = 0;
};

// ------------------------------------------------------------------ models.json 解析

struct CatalogEntry {
    std::string id;
    std::string title;
    std::string repo;
    std::string revision;
    std::string file;
    std::string sha256;
    uint64_t size = 0;
    std::string vocab_sha256;
    uint64_t vocab_size = 0;
    std::string top_gate;
};

std::string to_lower_ascii(std::string s) {
    for (char & ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

bool read_file_text(const fs::path & p, std::string * out) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    std::ostringstream oss;
    oss << in.rdbuf();
    *out = oss.str();
    return true;
}

bool atomic_write_text(const fs::path & target, const std::string & content) {
    std::error_code ec;
    fs::create_directories(target.parent_path(), ec);
    fs::path tmp = target;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
        if (!out.good()) return false;
    }
    fs::rename(tmp, target, ec);
    if (ec) {
        fs::remove(target, ec);
        ec.clear();
        fs::rename(tmp, target, ec);
    }
    if (ec) {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

bool atomic_copy_file(const fs::path & src, const fs::path & dst) {
    std::error_code ec;
    fs::create_directories(dst.parent_path(), ec);
    fs::path tmp = dst;
    tmp += ".tmp";
    fs::remove(tmp, ec);
    ec.clear();
    if (!fs::copy_file(src, tmp, fs::copy_options::overwrite_existing, ec)) {
        return false;
    }
    fs::rename(tmp, dst, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

// 从 models.json 中提取 "models": [ { ... }, { ... } ] 的各个平面对象
bool parse_catalog(const std::string & catalog_path, std::vector<CatalogEntry> * out) {
    out->clear();
    std::string text;
    if (!read_file_text(path_from_utf8(catalog_path), &text)) {
        return false;
    }
    const size_t models_pos = text.find("\"models\"");
    if (models_pos == std::string::npos) return false;
    const size_t arr_start = text.find('[', models_pos);
    if (arr_start == std::string::npos) return false;

    size_t i = arr_start + 1;
    bool in_str = false;
    bool esc = false;
    int depth = 0;
    size_t obj_start = std::string::npos;

    for (; i < text.size(); ++i) {
        char c = text[i];
        if (in_str) {
            if (esc) {
                esc = false;
            } else if (c == '\\') {
                esc = true;
            } else if (c == '"') {
                in_str = false;
            }
            continue;
        }
        if (c == '"') {
            in_str = true;
            continue;
        }
        if (c == ']' && depth == 0) {
            break;
        }
        if (c == '{') {
            if (depth == 0) obj_start = i;
            ++depth;
        } else if (c == '}') {
            --depth;
            if (depth == 0 && obj_start != std::string::npos) {
                std::string obj_str = text.substr(obj_start, i - obj_start + 1);
                std::vector<std::pair<std::string, json::Value>> kv;
                std::string err;
                if (json::parse_flat_object(obj_str, &kv, &err)) {
                    CatalogEntry e;
                    for (const auto & item : kv) {
                        if (item.first == "id" && item.second.kind == json::Value::String) e.id = item.second.str;
                        else if (item.first == "title" && item.second.kind == json::Value::String) e.title = item.second.str;
                        else if (item.first == "repo" && item.second.kind == json::Value::String) e.repo = item.second.str;
                        else if (item.first == "revision" && item.second.kind == json::Value::String) e.revision = item.second.str;
                        else if (item.first == "file" && item.second.kind == json::Value::String) e.file = item.second.str;
                        else if (item.first == "sha256" && item.second.kind == json::Value::String) e.sha256 = to_lower_ascii(item.second.str);
                        else if (item.first == "size" && item.second.kind == json::Value::Number) e.size = static_cast<uint64_t>(item.second.num);
                        else if (item.first == "vocab_sha256" && item.second.kind == json::Value::String) e.vocab_sha256 = to_lower_ascii(item.second.str);
                        else if (item.first == "vocab_size" && item.second.kind == json::Value::Number) e.vocab_size = static_cast<uint64_t>(item.second.num);
                        else if (item.first == "top_gate" && item.second.kind == json::Value::String) e.top_gate = item.second.str;
                    }
                    if (!e.id.empty() && !e.file.empty()) {
                        out->push_back(std::move(e));
                    }
                }
                obj_start = std::string::npos;
            }
        }
    }
    return true;
}

fs::path active_state_path(const std::string & user_data_dir) {
    return path_from_utf8(user_data_dir) / "suzu_active_model.json";
}

std::string read_active_model_id(const std::string & user_data_dir) {
    if (user_data_dir.empty()) return {};
    std::string text;
    if (!read_file_text(active_state_path(user_data_dir), &text)) return {};
    std::vector<std::pair<std::string, json::Value>> kv;
    std::string err;
    if (!json::parse_flat_object(text, &kv, &err)) return {};
    for (const auto & item : kv) {
        if (item.first == "active_id" && item.second.kind == json::Value::String) {
            return item.second.str;
        }
    }
    return {};
}

fs::path vocab_target_path(const fs::path & models_dir, const CatalogEntry & entry) {
    return models_dir / (entry.id + ".vocab.txt");
}

bool requires_vocab(const CatalogEntry & entry) {
    return entry.vocab_size != 0 || !entry.vocab_sha256.empty();
}

bool valid_vocab(const CatalogEntry & entry, const fs::path & path) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) return false;
    if (entry.vocab_size != 0 && fs::file_size(path, ec) != entry.vocab_size) return false;
    if (entry.vocab_sha256.empty()) return true;
    std::string sha;
    uint64_t size = 0;
    return sha256_file(path_to_utf8(path), &sha, &size) && sha == entry.vocab_sha256;
}

struct InstalledModel {
    fs::path weights, vocab;
    uint64_t size = 0;
    bool weights_exist = false;
    bool size_ok = false;
    bool vocab_ok = false;

    bool ready(const CatalogEntry & entry) const {
        return size_ok && (!requires_vocab(entry) || vocab_ok);
    }
};

InstalledModel inspect_model(const fs::path & directory, const CatalogEntry & entry) {
    InstalledModel result{directory / fs::u8path(entry.file), vocab_target_path(directory, entry)};
    std::error_code ec;
    result.weights_exist = fs::is_regular_file(result.weights, ec);
    if (result.weights_exist) {
        uint64_t size = fs::file_size(result.weights, ec);
        if (!ec) {
            result.size = size;
            result.size_ok = entry.size == 0 || result.size == entry.size;
        }
    }
    result.vocab_ok = valid_vocab(entry, result.vocab);
    return result;
}

void set_error_json(std::string * out_error_json, const std::string & code, const std::string & message) {
    if (!out_error_json) return;
    std::ostringstream oss;
    oss << "{\"code\":" << json::quote(code) << ",\"message\":" << json::quote(message) << "}";
    *out_error_json = oss.str();
}

}  // namespace

bool sha256_file(const std::string & utf8_path, std::string * out_hex, uint64_t * out_size) {
    if (!out_hex) return false;
    std::ifstream in(path_from_utf8(utf8_path), std::ios::binary);
    if (!in) return false;

    Sha256 hasher;
    std::array<uint8_t, 65536> buf{};
    uint64_t total = 0;
    while (in) {
        in.read(reinterpret_cast<char *>(buf.data()), static_cast<std::streamsize>(buf.size()));
        const std::streamsize n = in.gcount();
        if (n > 0) {
            hasher.update(buf.data(), static_cast<size_t>(n));
            total += static_cast<uint64_t>(n);
        }
    }
    if (!in.eof() && in.fail()) return false;
    *out_hex = hasher.final_hex();
    if (out_size) *out_size = total;
    return true;
}

SuzuStatus catalog_json(const std::string & catalog_path,
                        const std::string & models_dir,
                        const std::string & user_data_dir,
                        std::string * out_json) {
    if (!out_json || catalog_path.empty() || models_dir.empty()) {
        return SUZU_E_INVALID_ARGUMENT;
    }

    std::vector<CatalogEntry> entries;
    if (!parse_catalog(catalog_path, &entries)) {
        return SUZU_E_IO;
    }

    const std::string active_id = read_active_model_id(user_data_dir);
    const fs::path mdir = path_from_utf8(models_dir);

    std::ostringstream oss;
    oss << "{\"active_id\":" << json::quote(active_id)
        << ",\"models_dir\":" << json::quote(models_dir)
        << ",\"models\":[";

    for (size_t i = 0; i < entries.size(); ++i) {
        if (i > 0) oss << ",";
        const auto & e = entries[i];
        const InstalledModel model = inspect_model(mdir, e);
        const bool installed = model.ready(e);
        const bool active = installed && (!active_id.empty() && active_id == e.id);

        oss << "{"
            << "\"id\":" << json::quote(e.id)
            << ",\"title\":" << json::quote(e.title)
            << ",\"repo\":" << json::quote(e.repo)
            << ",\"revision\":" << json::quote(e.revision)
            << ",\"file\":" << json::quote(e.file)
            << ",\"sha256\":" << json::quote(e.sha256)
            << ",\"size\":" << e.size
            << ",\"vocab_sha256\":" << json::quote(e.vocab_sha256)
            << ",\"vocab_size\":" << e.vocab_size
            << ",\"top_gate\":" << json::quote(e.top_gate)
            << ",\"installed\":" << (installed ? "true" : "false")
            << ",\"vocab_installed\":" << (model.vocab_ok ? "true" : "false")
            << ",\"active\":" << (active ? "true" : "false")
            << ",\"local_size\":" << model.size
            << ",\"local_path\":" << json::quote(path_to_utf8(model.weights))
            << "}";
    }
    oss << "]}";
    *out_json = oss.str();
    return SUZU_OK;
}

SuzuStatus install_staged(const std::string & catalog_path,
                          const std::string & model_id,
                          const std::string & staged_model_path,
                          const std::string & staged_vocab_path,
                          const std::string & models_dir,
                          const std::string & user_data_dir,
                          std::string * out_error_json) {
    if (catalog_path.empty() || model_id.empty() || staged_model_path.empty() || models_dir.empty()) {
        set_error_json(out_error_json, "invalid_argument", "缺少必要的模型安装参数");
        return SUZU_E_INVALID_ARGUMENT;
    }

    std::vector<CatalogEntry> entries;
    if (!parse_catalog(catalog_path, &entries)) {
        set_error_json(out_error_json, "catalog_read_failed", "无法读取模型名录 models.json");
        return SUZU_E_IO;
    }

    const CatalogEntry * entry = nullptr;
    for (const auto & e : entries) {
        if (e.id == model_id) {
            entry = &e;
            break;
        }
    }
    if (!entry) {
        set_error_json(out_error_json, "model_not_found", "模型名录中不存在指定的模型 ID");
        return SUZU_E_NOT_FOUND;
    }

    std::string actual_sha;
    uint64_t actual_size = 0;
    if (!sha256_file(staged_model_path, &actual_sha, &actual_size)) {
        set_error_json(out_error_json, "model_file_unreadable", "无法读取暂存模型文件");
        return SUZU_E_IO;
    }
    if (entry->size > 0 && actual_size != entry->size) {
        set_error_json(out_error_json, "size_mismatch", "模型文件大小与名录不符，已拒绝安装");
        return SUZU_E_VALIDATION;
    }
    if (!entry->sha256.empty() && actual_sha != entry->sha256) {
        set_error_json(out_error_json, "sha256_mismatch", "模型文件 SHA-256 校验失败，文件可能已损坏或被篡改");
        return SUZU_E_VALIDATION;
    }

    if (!staged_vocab_path.empty()) {
        std::string vocab_sha;
        uint64_t vocab_size = 0;
        if (!sha256_file(staged_vocab_path, &vocab_sha, &vocab_size)) {
            set_error_json(out_error_json, "vocab_file_unreadable", "无法读取暂存词表文件");
            return SUZU_E_IO;
        }
        if (entry->vocab_size > 0 && vocab_size != entry->vocab_size) {
            set_error_json(out_error_json, "vocab_size_mismatch", "词表文件大小与名录不符，已拒绝安装");
            return SUZU_E_VALIDATION;
        }
        if (!entry->vocab_sha256.empty() && vocab_sha != entry->vocab_sha256) {
            set_error_json(out_error_json, "vocab_sha256_mismatch", "词表文件 SHA-256 校验失败");
            return SUZU_E_VALIDATION;
        }
    }

    const fs::path mdir = path_from_utf8(models_dir);
    const fs::path dst_vocab = vocab_target_path(mdir, *entry);
    const bool vocab_ok = valid_vocab(*entry, dst_vocab);
    if (staged_vocab_path.empty() && requires_vocab(*entry) && !vocab_ok) {
        set_error_json(out_error_json, "vocab_required", "目标模型需要完整的词表");
        return SUZU_E_VALIDATION;
    }

    // 已校验的词表可复用。先就绪词表，再发布权重。
    const bool publish_vocab = !staged_vocab_path.empty() && (!vocab_ok || entry->vocab_sha256.empty());
    std::error_code ec;
    fs::path previous_vocab = dst_vocab;
    previous_vocab += ".previous";
    const bool had_vocab = publish_vocab && fs::is_regular_file(dst_vocab, ec);
    if (had_vocab && !fs::copy_file(dst_vocab, previous_vocab, fs::copy_options::overwrite_existing, ec)) {
        set_error_json(out_error_json, "vocab_io_failed", "备份模型词表失败");
        return SUZU_E_IO;
    }
    if (publish_vocab && !atomic_copy_file(path_from_utf8(staged_vocab_path), dst_vocab)) {
        if (had_vocab) fs::remove(previous_vocab, ec);
        set_error_json(out_error_json, "vocab_io_failed", "原子写入词表文件失败");
        return SUZU_E_IO;
    }
    if (!atomic_copy_file(path_from_utf8(staged_model_path), mdir / fs::u8path(entry->file))) {
        if (publish_vocab) {
            if (had_vocab) fs::rename(previous_vocab, dst_vocab, ec);
            else fs::remove(dst_vocab, ec);
            if (ec) {
                set_error_json(out_error_json, "vocab_restore_failed", "恢复原词表失败");
                return SUZU_E_IO;
            }
        }
        set_error_json(out_error_json, "install_io_failed", "原子写入模型文件失败");
        return SUZU_E_IO;
    }
    if (had_vocab) fs::remove(previous_vocab, ec);

    // 如果尚未有激活模型，自动激活当前刚安装的模型
    if (!user_data_dir.empty() && read_active_model_id(user_data_dir).empty()) {
        return activate(catalog_path, model_id, models_dir, user_data_dir, out_error_json);
    }
    return SUZU_OK;
}

SuzuStatus activate(const std::string & catalog_path,
                    const std::string & model_id,
                    const std::string & models_dir,
                    const std::string & user_data_dir,
                    std::string * out_error_json) {
    if (catalog_path.empty() || model_id.empty() || models_dir.empty() || user_data_dir.empty()) {
        set_error_json(out_error_json, "invalid_argument", "缺少必要的模型切换参数");
        return SUZU_E_INVALID_ARGUMENT;
    }

    std::vector<CatalogEntry> entries;
    if (!parse_catalog(catalog_path, &entries)) {
        set_error_json(out_error_json, "catalog_read_failed", "无法读取模型名录 models.json");
        return SUZU_E_IO;
    }

    const CatalogEntry * entry = nullptr;
    for (const auto & e : entries) {
        if (e.id == model_id) {
            entry = &e;
            break;
        }
    }
    if (!entry) {
        set_error_json(out_error_json, "model_not_found", "模型名录中不存在指定的模型 ID");
        return SUZU_E_NOT_FOUND;
    }

    const InstalledModel model = inspect_model(path_from_utf8(models_dir), *entry);
    if (!model.weights_exist) {
        set_error_json(out_error_json, "model_not_installed", "目标模型尚未安装，无法切换");
        return SUZU_E_NOT_FOUND;
    }
    if (!model.size_ok) {
        set_error_json(out_error_json, "model_corrupted", "已安装的模型文件大小异常");
        return SUZU_E_VALIDATION;
    }
    if (!model.ready(*entry)) {
        set_error_json(out_error_json, "vocab_required", "模型词表缺失或未通过校验");
        return SUZU_E_VALIDATION;
    }

    std::ostringstream state_json;
    state_json << "{"
               << "\"active_id\":" << json::quote(entry->id)
               << ",\"model_path\":" << json::quote(path_to_utf8(model.weights))
               << ",\"vocab_path\":" << json::quote(model.vocab_ok ? path_to_utf8(model.vocab) : "")
               << ",\"top_gate\":" << json::quote(entry->top_gate)
               << "}\n";

    if (!atomic_write_text(active_state_path(user_data_dir), state_json.str())) {
        set_error_json(out_error_json, "state_write_failed", "写入激活模型状态失败");
        return SUZU_E_IO;
    }

    if (!entry->top_gate.empty()) {
        char * endp = nullptr;
        const double tg = std::strtod(entry->top_gate.c_str(), &endp);
        if (endp && *endp == '\0') {
            std::string changes = std::string("{\"llm_rerank/unified/top_gate\":") + json::number(tg) + "}";
            std::string errs;
            // 若用户目录尚未有 rime_ice.custom.yaml，设置写入可能失败；此处尽力同步，不阻断模型激活
            (void)settings::write_json(user_data_dir, changes, &errs);
        }
    }

    return SUZU_OK;
}

SuzuStatus remove(const std::string & catalog_path,
                  const std::string & model_id,
                  const std::string & models_dir,
                  const std::string & user_data_dir,
                  std::string * out_error_json) {
    if (catalog_path.empty() || model_id.empty() || models_dir.empty() || user_data_dir.empty()) {
        set_error_json(out_error_json, "invalid_argument", "缺少必要的模型删除参数");
        return SUZU_E_INVALID_ARGUMENT;
    }

    std::vector<CatalogEntry> entries;
    if (!parse_catalog(catalog_path, &entries)) {
        set_error_json(out_error_json, "catalog_read_failed", "无法读取模型名录 models.json");
        return SUZU_E_IO;
    }
    const CatalogEntry * entry = nullptr;
    for (const auto & e : entries) {
        if (e.id == model_id) {
            entry = &e;
            break;
        }
    }
    if (!entry) {
        set_error_json(out_error_json, "model_not_found", "模型名录中不存在指定的模型 ID");
        return SUZU_E_NOT_FOUND;
    }
    if (read_active_model_id(user_data_dir) == entry->id) {
        set_error_json(out_error_json, "model_in_use", "请先停用或切换当前模型，再删除文件。");
        return SUZU_E_VALIDATION;
    }

    const fs::path mdir = path_from_utf8(models_dir);
    std::error_code ec;
    // 组合推理（Pleroma）引用的是这里的同一个文件时，也算正在使用
    for (const fs::path & p : {mdir / fs::u8path(entry->file), vocab_target_path(mdir, *entry)}) {
        if (fs::exists(p, ec) && pleroma::references(user_data_dir, path_to_utf8(p))) {
            set_error_json(out_error_json, "model_in_use", "组合推理正在使用这个模型。请先在组合推理里换掉它，再删除文件。");
            return SUZU_E_VALIDATION;
        }
    }
    for (const fs::path & p : {mdir / fs::u8path(entry->file), vocab_target_path(mdir, *entry)}) {
        if (fs::exists(p, ec) && !fs::remove(p, ec)) {
            set_error_json(out_error_json, "remove_failed", "模型文件正被占用，稍后再试。");
            return SUZU_E_IO;
        }
    }
    return SUZU_OK;
}

}  // namespace suzu::input::models
