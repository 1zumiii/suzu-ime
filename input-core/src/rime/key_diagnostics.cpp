// 候选异常诊断：只记数字与按键类别，不记拼音、候选文字和上文。
#if defined(SUZU_HAS_RIME)

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <string>

#include "api/core_internal.h"
#include "rime/rime_state.h"

namespace suzu::input {

namespace {

// 规则：一个小写字母键被处理、输入串是纯拼音（2～12 个字母，不以 i、u、v 开头）时，
// 候选窗不在第一页、高亮不在第一项、没有候选，或短输入（不超过 6 个字母）的候选不满 3 个，都算异常。
// 同一进程每 30 秒最多写一次，最多 200 次；文件超过 256 KB 时换成 .old。
constexpr size_t kDiagRing = 24;

int64_t diag_wall_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

char diag_key_class(int32_t keycode, int32_t modifiers) {
    if (modifiers & (1 << 30)) return 'r';                       // 松开
    if (keycode >= 0xffe1 && keycode <= 0xffee) return 'M';      // 修饰键
    if (modifiers & ~((1 << 0) | (1 << 1))) return 'C';          // 带 Ctrl / Alt / Cmd 的组合键
    if (keycode >= 'a' && keycode <= 'z') return (modifiers & 1) ? 'U' : 'L';
    if (keycode >= 'A' && keycode <= 'Z') return 'U';
    if (keycode >= '0' && keycode <= '9') return 'D';
    switch (keycode) {
        case 0x20: return 'S';
        case 0xff08: return 'B';
        case 0xff1b: return 'E';
        case 0xff0d: return 'R';
        case 0xff09: return 'T';
        case 0xff51: case 0xff52: case 0xff53: case 0xff54: return 'A';
        case 0xff55: case 0xff56: case 0xff50: case 0xff57: return 'G';
        default: break;
    }
    return keycode < 0x7f ? 'P' : 'O';
}

bool diag_pinyin_input(const std::string & s) {
    if (s.size() < 2 || s.size() > 12) return false;
    if (s[0] == 'i' || s[0] == 'u' || s[0] == 'v') return false;   // 拼音不以这三个字母开头：v 是符号模式等前缀输入
    for (char c : s) {
        if (!((c >= 'a' && c <= 'z') || c == '\'')) return false;
    }
    return true;
}

std::string diag_time_text(int64_t wall_ms) {
    std::time_t t = (std::time_t)(wall_ms / 1000);
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%m-%d %H:%M:%S", &tm);
    char out[48];
    std::snprintf(out, sizeof out, "%s.%03d", buf, (int)(wall_ms % 1000));
    return out;
}

}  // namespace

void diag_after_key_locked(RimeCoreState * st, RimeSessionState * ss, RimeApi * api, RimeSessionId id,
                           int32_t keycode, int32_t modifiers, bool handled, const SnapshotData & d) {
    if (!st || !ss || !api || id == 0) return;
    const int64_t now = diag_wall_ms();
    const std::string raw = d.raw_input.value_or(std::string());
    if (ss->diag_sid == 0) {
        ss->diag_sid = ++st->diag_sid_seq;
        if (ss->diag_created_ms == 0) ss->diag_created_ms = now;
    }
    RimeCoreState::KeyDiag r;
    r.wall_ms = now;
    r.gap_ms = ss->diag_last_key_ms > 0 ? now - ss->diag_last_key_ms : -1;
    r.sid = ss->diag_sid;
    r.key = diag_key_class(keycode, modifiers);
    r.handled = handled;
    r.last_page = d.is_last_page;
    r.input_len = (uint16_t)std::min<size_t>(raw.size(), 0xffff);
    r.page_no = (int16_t)std::min<uint32_t>(d.page_no, 0x7fff);
    r.count = (int16_t)std::min<size_t>(d.candidates.size(), 0x7fff);
    r.page_size = (int16_t)std::min<uint32_t>(d.page_size, 0x7fff);
    r.highlighted = (int16_t)d.highlighted;
    r.ai = d.ai_state;
    if (r.key != 'r' && r.key != 'M') ss->diag_last_key_ms = now;
    if (st->diag_ring.size() < kDiagRing) {
        st->diag_ring.push_back(r);
    } else {
        st->diag_ring[st->diag_next] = r;
    }
    st->diag_next = (st->diag_next + 1) % kDiagRing;

    if (r.key != 'L' || !handled || !diag_pinyin_input(raw)) return;
    std::string why;
    if (d.page_no != 0) why += "page ";
    if (d.highlighted > 0) why += "highlight ";
    if (d.candidates.empty()) why += "empty ";
    else if (raw.size() <= 6 && d.candidates.size() < std::min<uint32_t>(3, d.page_size ? d.page_size : 3))
        why += "few ";
    if (why.empty()) return;
    if (st->diag_dumps >= 200 || (st->diag_last_dump_ms > 0 && now - st->diag_last_dump_ms < 30'000)) return;
    st->diag_last_dump_ms = now;
    st->diag_dumps++;

    // Rime 侧的补充状态：整个候选列表有多少条（至多数到 300）、几个开关、存活会话数
    int total = 0;
    RimeCandidateListIterator it{};
    if (api->candidate_list_begin(id, &it)) {
        while (total < 300 && api->candidate_list_next(&it)) total++;
        api->candidate_list_end(&it);
    }
    static const char * kOpts[] = {"ascii_mode", "ascii_punct", "ai_rerank", "ai_stage2", "search_single_char",
                                   "traditionalization", "emoji", "full_shape", "ai_no_log"};
    std::string opts;
    for (const char * o : kOpts) {
        opts += ' ';
        opts += o;
        opts += '=';
        opts += api->get_option(id, o) ? '1' : '0';
    }
    size_t live = 0;
    {
        std::lock_guard<std::mutex> lock(st->sessions_mu);
        live = st->sessions.size();
    }

    if (!st->core) return;
    const std::filesystem::path path = std::filesystem::u8path(st->core->user_data_dir) / "suzu_diag.txt";
    std::error_code ec;
    if (std::filesystem::file_size(path, ec) > 256 * 1024 && !ec) {
        std::filesystem::path old = path;
        old += ".old";
        std::filesystem::rename(path, old, ec);
    }
#if defined(_WIN32)
    FILE * f = _wfopen(path.c_str(), L"a");
#else
    FILE * f = std::fopen(path.string().c_str(), "a");
#endif
    if (!f) return;
    std::fprintf(f, "=== %s core anomaly=%s sid=%u age_s=%lld input_len=%zu page=%u count=%zu page_size=%u "
                    "highlight=%d last_page=%d total=%d%s ai=%d schema=%s sessions=%zu dump=%u\n",
                 diag_time_text(now).c_str(), why.c_str(), ss->diag_sid,
                 (long long)((now - ss->diag_created_ms) / 1000), raw.size(), d.page_no,
                 d.candidates.size(), d.page_size, d.highlighted, d.is_last_page ? 1 : 0, total,
                 total >= 300 ? "+" : "", d.ai_state, d.schema_id.c_str(), live, st->diag_dumps);
    std::fprintf(f, "opts:%s\n", opts.c_str());
    std::fprintf(f, "recent keys (oldest first): time gap_ms sid key handled input_len page count/page_size "
                    "highlight last_page ai\n");
    const size_t n = st->diag_ring.size();
    for (size_t i = 0; i < n; i++) {
        const auto & k = st->diag_ring[(st->diag_next + i) % n];
        std::fprintf(f, "  %s %lld s%u %c %d %u %d %d/%d %d %d %d\n", diag_time_text(k.wall_ms).c_str(),
                     (long long)k.gap_ms, k.sid, k.key, k.handled ? 1 : 0, k.input_len, k.page_no, k.count,
                     k.page_size, k.highlighted, k.last_page ? 1 : 0, k.ai);
    }
    std::fclose(f);
}

}  // namespace suzu::input

#endif  // SUZU_HAS_RIME
