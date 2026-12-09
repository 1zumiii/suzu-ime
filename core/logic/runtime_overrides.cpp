#include "logic/runtime_overrides.h"

#include <atomic>
#include <cctype>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace suzu::logic {

namespace {

constexpr int64_t kPollMs = 500;
constexpr const char * kDesktopFile = "suzu_settings.yaml";
constexpr const char * kAndroidFile = "suzu_rank.yaml";
constexpr const char * kPleromaFile = "suzu_pleroma.yaml";   // 组合推理（Pleroma）的模型与权重，设置程序单独写

std::atomic<uint64_t> & notify_seq() {
    static std::atomic<uint64_t> seq{0};
    return seq;
}

int64_t steady_now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}

std::string strip(const std::string & s) {
    size_t a = 0, b = s.size();
    while (a < b && is_space(s[a])) a++;
    while (b > a && is_space(s[b - 1])) b--;
    return s.substr(a, b - a);
}

std::string rstrip(const std::string & s) {
    size_t b = s.size();
    while (b > 0 && is_space(s[b - 1])) b--;
    return s.substr(0, b);
}

size_t leading_spaces(const std::string & s) {
    size_t n = 0;
    while (n < s.size() && s[n] == ' ') n++;
    return n;
}

std::string strip_comment(const std::string & s) {
    std::string out;
    out.reserve(s.size());
    char q = 0;
    for (size_t i = 0; i < s.size(); i++) {
        const char ch = s[i];
        if (q) {
            out.push_back(ch);
            if (ch == q) q = 0;
        } else if (ch == '"' || ch == '\'') {
            q = ch;
            out.push_back(ch);
        } else if (ch == '#' && (i == 0 || s[i - 1] == ' ' || s[i - 1] == '\t')) {
            break;
        } else {
            out.push_back(ch);
        }
    }
    return rstrip(out);
}

std::string unquote(const std::string & raw) {
    std::string s = strip(raw);
    if (s.size() >= 2 && s.front() == s.back() && (s.front() == '"' || s.front() == '\'')) {
        return s.substr(1, s.size() - 2);
    }
    return s;
}

std::string lower_ascii(const std::string & s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) out.push_back(static_cast<char>(std::tolower(c)));
    return out;
}

std::optional<bool> parse_bool_val(const std::string & raw) {
    const std::string l = lower_ascii(strip(raw));
    if (l == "true" || l == "yes" || l == "on" || l == "1") return true;
    if (l == "false" || l == "no" || l == "off" || l == "0") return false;
    return std::nullopt;
}

std::optional<double> parse_double_val(const std::string & raw) {
    const std::string s = strip(raw);
    if (s.empty()) return std::nullopt;
    char * end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (!end || *end != '\0' || !std::isfinite(v)) return std::nullopt;
    return v;
}

std::optional<int> parse_int_val(const std::string & raw) {
    auto d = parse_double_val(raw);
    if (!d) return std::nullopt;
    if (*d != std::trunc(*d)) return std::nullopt;
    if (*d < static_cast<double>(INT_MIN) || *d > static_cast<double>(INT_MAX)) return std::nullopt;
    return static_cast<int>(*d);
}

std::string json_quote_str(const std::string & s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else out.push_back(static_cast<char>(c));
    }
    out.push_back('"');
    return out;
}

fs::path u8_to_path(const std::string & s) {
    return fs::u8path(s);
}

bool read_file_text(const fs::path & p, std::string & out) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    out = ss.str();
    return true;
}

// 拆一行 "key: value"（支持带引号的 key，如 "llm_rerank/unified/top_gate": 1.5）
bool split_kv(const std::string & body, std::string & key, std::string & val) {
    size_t i = 0;
    const size_t n = body.size();
    if (n == 0) return false;
    if (body[0] == '"' || body[0] == '\'') {
        const char q = body[0];
        i = 1;
        while (i < n && body[i] != q) i++;
        if (i >= n) return false;
        key = body.substr(1, i - 1);
        i++;
        while (i < n && (body[i] == ' ' || body[i] == '\t')) i++;
        if (i >= n || body[i] != ':') return false;
        val = strip(body.substr(i + 1));
        return !key.empty();
    }
    const size_t colon = body.find(':');
    if (colon == std::string::npos || colon == 0) return false;
    key = strip(body.substr(0, colon));
    val = strip(body.substr(colon + 1));
    return !key.empty();
}

}  // namespace

void RuntimeOverrides::notify_changed() {
    notify_seq().fetch_add(1, std::memory_order_release);
}

std::unordered_map<std::string, std::string> RuntimeOverrides::parse_patch_yaml(const std::string & text) {
    std::unordered_map<std::string, std::string> out;
    bool in_patch = false;
    size_t patch_indent = 0;
    std::optional<size_t> skip_indent;   // 跳过嵌套映射/块标量的子行，避免误拆出裸键
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        std::string raw = text.substr(pos, eol - pos);
        if (!raw.empty() && raw.back() == '\r') raw.pop_back();
        pos = eol + 1;

        std::string line = strip_comment(raw);
        std::string body = strip(line);
        if (body.empty()) continue;

        const size_t indent = leading_spaces(line);
        if (!in_patch) {
            std::string k, v;
            if (indent == 0 && split_kv(body, k, v) && k == "patch" && v.empty()) {
                in_patch = true;
                patch_indent = indent;
                skip_indent.reset();
            }
            continue;
        }
        // 遇到新的顶层键：patch 块结束
        if (indent <= patch_indent) {
            in_patch = false;
            skip_indent.reset();
            std::string k, v;
            if (indent == 0 && split_kv(body, k, v) && k == "patch" && v.empty()) {
                in_patch = true;
                patch_indent = indent;
            }
            continue;
        }
        if (skip_indent) {
            if (indent > *skip_indent) continue;
            skip_indent.reset();
        }
        if (body.rfind("- ", 0) == 0 || body == "-") continue;
        std::string k, v;
        if (!split_kv(body, k, v)) continue;
        if (v.empty() || v == "|" || v == ">") {
            skip_indent = indent;
            continue;
        }
        if (v[0] == '{' || v[0] == '[') continue;
        out[k] = unquote(v);
    }
    return out;
}

uint64_t RuntimeOverrides::refresh(const std::string & user_dir, bool force) {
    const uint64_t seq = notify_seq().load(std::memory_order_acquire);
    const int64_t now = steady_now_ms();
    std::lock_guard<std::mutex> lk(mu_);

    const bool dir_changed = (user_dir != user_dir_);
    const bool notified = (seq != seen_notify_);
    if (!force && !dir_changed && !notified && has_checked_ && (now - last_check_ms_) < kPollMs) {
        return version_;
    }

    has_checked_ = true;
    last_check_ms_ = now;
    seen_notify_ = seq;

    if (user_dir.empty()) {
        if (!user_dir_.empty() || !values_.empty()) {
            user_dir_.clear();
            sig_settings_ = {};
            sig_rank_ = {};
            sig_pleroma_ = {};
            values_.clear();
            version_++;
        }
        return version_;
    }

    auto stat_file = [](const fs::path & p) -> FileSig {
        FileSig s;
        std::error_code ec;
        if (!fs::is_regular_file(p, ec) || ec) return s;
        s.exists = true;
        s.size = fs::file_size(p, ec);
        if (ec) s.size = 0;
        auto ft = fs::last_write_time(p, ec);
        if (!ec) s.mtime = ft.time_since_epoch().count();
        return s;
    };

    const fs::path root = u8_to_path(user_dir);
    const fs::path p_settings = root / kDesktopFile;
    const fs::path p_rank = root / kAndroidFile;
    const fs::path p_pleroma = root / kPleromaFile;
    const FileSig s_settings = stat_file(p_settings);
    const FileSig s_rank = stat_file(p_rank);
    const FileSig s_pleroma = stat_file(p_pleroma);

    // 显式通知或 force 时即使 mtime/size 没变（同字节长度+粗粒度时间戳）也重读，确保不漏改
    const bool need_read = force || dir_changed || notified || s_settings != sig_settings_ || s_rank != sig_rank_ ||
                           s_pleroma != sig_pleroma_;
    user_dir_ = user_dir;
    sig_settings_ = s_settings;
    sig_rank_ = s_rank;
    sig_pleroma_ = s_pleroma;

    if (!need_read) return version_;

    std::unordered_map<std::string, std::string> merged;
    if (s_rank.exists) {
        std::string text;
        if (read_file_text(p_rank, text)) {
            for (auto & kv : parse_patch_yaml(text)) merged[kv.first] = std::move(kv.second);
        }
    }
    if (s_settings.exists) {
        std::string text;
        if (read_file_text(p_settings, text)) {
            for (auto & kv : parse_patch_yaml(text)) merged[kv.first] = std::move(kv.second);
        }
    }
    if (s_pleroma.exists) {
        std::string text;
        if (read_file_text(p_pleroma, text)) {
            for (auto & kv : parse_patch_yaml(text))
                if (kv.first.rfind("pleroma/", 0) == 0) merged[kv.first] = std::move(kv.second);   // 只认自己的键
        }
    }

    if (merged != values_) {
        values_ = std::move(merged);
        version_++;
    }
    return version_;
}

RuntimeOverrides::Snapshot RuntimeOverrides::snapshot() const {
    std::lock_guard<std::mutex> lk(mu_);
    return Snapshot{version_, values_};
}

std::optional<std::string> RuntimeOverrides::get_json(const std::string & user_dir, const std::string & key, bool force) {
    refresh(user_dir, force);
    std::string raw;
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = values_.find(key);
        if (it == values_.end()) return std::nullopt;
        raw = it->second;
    }
    const std::string l = lower_ascii(strip(raw));
    if (l == "true") return std::string("true");
    if (l == "false") return std::string("false");
    if (parse_double_val(raw).has_value()) return strip(raw);
    return json_quote_str(raw);
}

void RuntimeOverrides::reset() {
    std::lock_guard<std::mutex> lk(mu_);
    user_dir_.clear();
    version_ = 0;
    seen_notify_ = notify_seq().load(std::memory_order_acquire);
    last_check_ms_ = 0;
    has_checked_ = false;
    sig_settings_ = {};
    sig_rank_ = {};
    values_.clear();
}

// ---------------------------------------------------------------- OverlayConfigReader

std::optional<bool> OverlayConfigReader::get_bool(const std::string & key) const {
    auto it = over_.values.find(key);
    if (it != over_.values.end()) {
        if (auto b = parse_bool_val(it->second)) return b;
    }
    return base_.get_bool(key);
}

std::optional<int> OverlayConfigReader::get_int(const std::string & key) const {
    auto it = over_.values.find(key);
    if (it != over_.values.end()) {
        if (auto v = parse_int_val(it->second)) return v;
    }
    return base_.get_int(key);
}

std::optional<double> OverlayConfigReader::get_double(const std::string & key) const {
    auto it = over_.values.find(key);
    if (it != over_.values.end()) {
        if (auto v = parse_double_val(it->second)) return v;
    }
    return base_.get_double(key);
}

std::optional<std::string> OverlayConfigReader::get_string(const std::string & key) const {
    auto it = over_.values.find(key);
    if (it != over_.values.end()) return it->second;
    return base_.get_string(key);
}

}  // namespace suzu::logic
