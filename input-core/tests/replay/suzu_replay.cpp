// 无 UI 命令行确定性回放测试器（T2 / ime-106）。
// 直接通过 suzu_core.h 窄 C ABI 驱动 libsuzu_input_core，验证逐键候选、AI 重排/生成/二段、
// 用户词频学习与按键延迟分布（P50/P95/P99/max）。
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "suzu_core.h"

namespace {

using Clock = std::chrono::steady_clock;

// 超时补刷：事件线程收到 SUZU_EVENT_CANDIDATES_STALE 时记下令牌，主线程在等待间隙里调用 SUZU_CMD_REFRESH
std::atomic<int32_t> g_stale_token{0};

void replay_event_cb(void *, SuzuEventType type, SuzuSession *, const char * detail) {
    if (type == SUZU_EVENT_CANDIDATES_STALE && detail) g_stale_token.store(std::atoi(detail));
}

double elapsed_ms(Clock::time_point t0, Clock::time_point t1) {
    return std::chrono::duration<double, std::milli>(t1 - t0).count();
}

double percentile(std::vector<double> vals, double p) {
    if (vals.empty()) return 0.0;
    std::sort(vals.begin(), vals.end());
    const double idx = (p / 100.0) * static_cast<double>(vals.size() - 1);
    const size_t lo = static_cast<size_t>(std::floor(idx));
    const size_t hi = static_cast<size_t>(std::ceil(idx));
    if (lo == hi) return vals[lo];
    const double frac = idx - static_cast<double>(lo);
    return vals[lo] * (1.0 - frac) + vals[hi] * frac;
}

std::string json_escape(const char * s) {
    if (!s) return "null";
    std::string out = "\"";
    for (const unsigned char * p = reinterpret_cast<const unsigned char *>(s); *p; ++p) {
        switch (*p) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (*p < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(*p));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(*p));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

std::string snapshot_to_json(const SuzuSnapshot * snap, const std::string & event, double dt_ms) {
    std::ostringstream oss;
    oss << "{\"event\":" << json_escape(event.c_str())
        << ",\"serial\":" << snap->serial
        << ",\"handled\":" << (snap->handled ? "true" : "false")
        << ",\"ms\":" << dt_ms
        << ",\"commit\":" << json_escape(snap->commit_text)
        << ",\"preedit\":" << json_escape(snap->preedit)
        << ",\"raw\":" << json_escape(snap->raw_input)
        << ",\"caret\":" << snap->preedit_caret
        << ",\"sel\":[" << snap->preedit_sel_start << "," << snap->preedit_sel_end << "]"
        << ",\"page_no\":" << snap->page_no
        << ",\"highlighted\":" << snap->highlighted
        << ",\"ai_state\":" << snap->ai_state
        << ",\"cands\":[";
    for (uint32_t i = 0; i < snap->candidate_count; ++i) {
        if (i > 0) oss << ",";
        oss << "{\"text\":" << json_escape(snap->candidates[i].text);
        if (snap->candidates[i].comment) {
            oss << ",\"comment\":" << json_escape(snap->candidates[i].comment);
        }
        oss << "}";
    }
    oss << "]}";
    return oss.str();
}

// 解析特殊键名（X11 keysym，与 librime 一致）
bool parse_special_key(const std::string & name, int32_t & keycode) {
    if (name == "space")          { keycode = 0x0020; return true; }
    if (name == "enter" || name == "return") { keycode = 0xff0d; return true; }
    if (name == "backspace" || name == "bs") { keycode = 0xff08; return true; }
    if (name == "esc" || name == "escape")   { keycode = 0xff1b; return true; }
    if (name == "tab")            { keycode = 0xff09; return true; }
    if (name == "left")           { keycode = 0xff51; return true; }
    if (name == "up")             { keycode = 0xff52; return true; }
    if (name == "right")          { keycode = 0xff53; return true; }
    if (name == "down")           { keycode = 0xff54; return true; }
    if (name == "pgup")           { keycode = 0xff55; return true; }
    if (name == "pgdn")           { keycode = 0xff56; return true; }
    return false;
}

struct KeyToken {
    int32_t keycode = 0;
    int32_t modifiers = 0;
    std::string label;
};

std::vector<KeyToken> parse_key_sequence(const std::string & seq) {
    std::vector<KeyToken> out;
    for (size_t i = 0; i < seq.size();) {
        if (seq[i] == '{') {
            size_t end = seq.find('}', i + 1);
            if (end != std::string::npos) {
                std::string name = seq.substr(i + 1, end - i - 1);
                int32_t kc = 0;
                if (parse_special_key(name, kc)) {
                    out.push_back({kc, 0, "{" + name + "}"});
                    i = end + 1;
                    continue;
                }
                // {shift}：与 macOS 前端短按左 Shift 松开时发给 Rime 的一对事件相同（按下带 Shift 位，松开带 Release 位）
                if (name == "shift") {
                    out.push_back({0xffe1, 1 << 0, "{shift}"});
                    out.push_back({0xffe1, 1 << 30, "{shift-up}"});
                    i = end + 1;
                    continue;
                }
            }
        }
        unsigned char ch = static_cast<unsigned char>(seq[i]);
        // 大写字母按住 Shift 打出：带 Shift 位，与 macOS 前端一致
        out.push_back({static_cast<int32_t>(ch), (ch >= 'A' && ch <= 'Z') ? 1 << 0 : 0, std::string(1, seq[i])});
        ++i;
    }
    return out;
}

void wait_deploy(SuzuCore * core) {
    for (int i = 0; i < 3000; ++i) {
        if (suzu_core_deploy_state(core) != SUZU_DEPLOY_RUNNING) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

void usage(const char * prog) {
    std::fprintf(stderr,
                 "用法：%s --shared <dir> --user <dir> [选项]\n"
                 "  --schema <id>          指定方案（默认沿用用户配置，如 rime_ice）\n"
                 "  --script <path>        执行逐键回放脚本（支持 ctx/keys/select/page_down/page_up/clear/commit/option/sleep/wait_ai/\n"
                 "                         mark/pick/forget/host_edit）\n"
                 "  --trace <path>         将逐键快照写入 JSONL 文件\n"
                 "  --key-interval-ms <N>  按键间固定间隔毫秒（默认 0）\n"
                 "  --paced                按键按固定间隔到达，不等上一键处理完；晚到的时间用 SUZU_CMD_KEY_LATE 报告，\n"
                 "                         此时 JSONL 的 ms 从按下算到出候选\n"
                 "  --full-deploy          启动后执行一次 full_check 部署\n"
                 "  --no-refresh           不响应超时补刷事件（对照用）\n"
                 "  --fast                 快速模式（功能对照用，不能测延迟）：模型请求都等到算完（SUZU_SYNC_AI），\n"
                 "                         忽略按键间隔与 sleep，settle 只在最后记一次快照（probe:end）\n"
                 "脚本命令 settle <ms>：等待 ms 毫秒，期间响应补刷，并在最后一键后 0/30/60/120/200/400 ms 记录快照（probe:<ms>）\n",
                 prog);
}

}  // namespace

int main(int argc, char ** argv) {
    std::string shared_dir;
    std::string user_dir;
    std::string schema_id;
    std::string script_path;
    std::string trace_path;
    int key_interval_ms = 0;
    bool paced = false;
    bool full_deploy = false;
    bool refresh_enabled = true;
    bool fast = false;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next_val = [&](std::string & dst) -> bool {
            if (i + 1 >= argc) return false;
            dst = argv[++i];
            return true;
        };
        if (a == "--shared") { if (!next_val(shared_dir)) return 2; }
        else if (a == "--user") { if (!next_val(user_dir)) return 2; }
        else if (a == "--schema") { if (!next_val(schema_id)) return 2; }
        else if (a == "--script") { if (!next_val(script_path)) return 2; }
        else if (a == "--trace") { if (!next_val(trace_path)) return 2; }
        else if (a == "--key-interval-ms") {
            std::string v;
            if (!next_val(v)) return 2;
            key_interval_ms = std::atoi(v.c_str());
        } else if (a == "--paced") {
            paced = true;
        } else if (a == "--full-deploy") {
            full_deploy = true;
        } else if (a == "--fast") {
            fast = true;
        } else if (a == "--no-refresh") {
            refresh_enabled = false;
        } else {
            usage(argv[0]);
            return 2;
        }
    }

    if (shared_dir.empty() || user_dir.empty() || script_path.empty()) {
        usage(argv[0]);
        return 2;
    }

    if (fast) {
        // 必须在创建核心（启动推理引擎）之前设置
#ifdef _WIN32
        _putenv_s("SUZU_SYNC_AI", "1");
#else
        setenv("SUZU_SYNC_AI", "1", 1);
#endif
        key_interval_ms = 0;
    }

    SuzuBuildInfo binfo;
    SUZU_STRUCT_INIT(SuzuBuildInfo, binfo);
    if (suzu_core_handshake(SUZU_CORE_ABI_VERSION, &binfo) != SUZU_OK) {
        std::fprintf(stderr, "ABI 握手失败\n");
        return 1;
    }

    SuzuCoreConfig cfg;
    SUZU_STRUCT_INIT(SuzuCoreConfig, cfg);
    cfg.shared_data_dir = shared_dir.c_str();
    cfg.user_data_dir = user_dir.c_str();
    cfg.app_name = "rime.suzu.replay";
    cfg.event_callback = replay_event_cb;

    SuzuCore * core = nullptr;
    if (suzu_core_create(&cfg, &core) != SUZU_OK || !core) {
        std::fprintf(stderr, "suzu_core_create 失败\n");
        return 1;
    }
    wait_deploy(core);
    if (full_deploy) {
        suzu_core_deploy(core, true);
        wait_deploy(core);
    }

    SuzuSession * session = nullptr;
    if (suzu_session_create(core, &session) != SUZU_OK || !session) {
        std::fprintf(stderr, "suzu_session_create 失败\n");
        suzu_core_destroy(core);
        return 1;
    }
    // 新引擎在部署之后还要在后台准备一下，没准备好时返回 SUZU_E_NOT_READY
    for (int i = 0; i < 6000; ++i) {
        bool on = false;
        if (suzu_session_get_option(session, "ascii_mode", &on) != SUZU_E_NOT_READY) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    SuzuHostInfo host;
    SUZU_STRUCT_INIT(SuzuHostInfo, host);
    host.app_id = "izumiii.suzu.replay";
    host.secure_input = false;
    const SuzuSnapshot * snap = nullptr;
    suzu_session_activate(session, &host, &snap);
    suzu_snapshot_release(snap);
    snap = nullptr;

    if (!schema_id.empty()) {
        SuzuStatus st = suzu_session_select_schema(session, schema_id.c_str(), &snap);
        suzu_snapshot_release(snap);
        snap = nullptr;
        if (st != SUZU_OK) {
            std::fprintf(stderr, "切换方案 %s 失败（status=%d）\n", schema_id.c_str(), static_cast<int>(st));
            suzu_session_destroy(session);
            suzu_core_destroy(core);
            return 1;
        }
    }

    std::ifstream script(script_path);
    if (!script) {
        std::fprintf(stderr, "打不开脚本：%s\n", script_path.c_str());
        suzu_session_destroy(session);
        suzu_core_destroy(core);
        return 1;
    }

    std::ofstream trace_out;
    if (!trace_path.empty()) {
        trace_out.open(trace_path, std::ios::binary);
    }

    uint64_t ctx_gen = 0;
    std::vector<double> key_latencies;
    std::vector<double> tail_latencies;  // 每次 keys 命令的最后一个按键（通常触发重排/生成）
    std::string all_commits;
    Clock::time_point last_key = Clock::now();

    // 有待刷新的令牌时调用刷新命令；刷新生效时写一条 refresh 快照（ms 为距最后一键的时间）
    auto poll_refresh = [&]() {
        const int32_t token = g_stale_token.exchange(0);
        if (!token || !refresh_enabled) return;
        const SuzuSnapshot * rs = nullptr;
        if (suzu_session_command(session, SUZU_CMD_REFRESH, token, &rs) == SUZU_OK && rs) {
            if (rs->handled && trace_out) trace_out << snapshot_to_json(rs, "refresh", elapsed_ms(last_key, Clock::now())) << "\n";
            suzu_snapshot_release(rs);
        }
    };
    auto wait_with_refresh = [&](Clock::time_point until) {
        while (Clock::now() < until) {
            poll_refresh();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        poll_refresh();
    };

    std::string line;
    while (std::getline(script, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;

        std::string cmd;
        std::string arg;
        size_t sp = line.find(' ');
        if (sp == std::string::npos) {
            cmd = line;
        } else {
            cmd = line.substr(0, sp);
            arg = line.substr(sp + 1);
        }

        if (cmd == "ctx") {
            SuzuHostContext hctx;
            SUZU_STRUCT_INIT(SuzuHostContext, hctx);
            hctx.text_before_cursor = arg.c_str();
            hctx.source = arg.empty() ? SUZU_CONTEXT_NONE : SUZU_CONTEXT_AX;
            hctx.generation = ++ctx_gen;
            suzu_session_set_host_context(session, &hctx);
        } else if (cmd == "sleep") {
            int ms = std::atoi(arg.c_str());
            if (ms > 0 && !fast) std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        } else if (cmd == "wait_ai") {
            int timeout_ms = arg.empty() ? 5000 : std::atoi(arg.c_str());
            auto deadline = Clock::now() + std::chrono::milliseconds(timeout_ms);
            while (Clock::now() < deadline) {
                SuzuAiStatus ai;
                SUZU_STRUCT_INIT(SuzuAiStatus, ai);
                if (suzu_core_ai_get_status(core, &ai) == SUZU_OK && ai.state == SUZU_AI_READY) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        } else if (cmd == "option") {
            size_t sp2 = arg.find(' ');
            if (sp2 != std::string::npos) {
                std::string opt = arg.substr(0, sp2);
                bool val = std::atoi(arg.substr(sp2 + 1).c_str()) != 0;
                suzu_session_set_option(session, opt.c_str(), val, &snap);
                suzu_snapshot_release(snap);
                snap = nullptr;
            }
        } else if (cmd == "keys") {
            auto tokens = parse_key_sequence(arg);
            const auto first = Clock::now();
            for (size_t i = 0; i < tokens.size(); ++i) {
                const auto due = first + std::chrono::milliseconds(key_interval_ms) * static_cast<int>(i);
                if (paced) {
                    wait_with_refresh(due);
                    const int late = static_cast<int>(elapsed_ms(due, Clock::now()));
                    if (late > 0 && suzu_session_command(session, SUZU_CMD_KEY_LATE, late, &snap) == SUZU_OK) suzu_snapshot_release(snap);
                    snap = nullptr;
                } else if (key_interval_ms > 0 && i > 0) {
                    wait_with_refresh(last_key + std::chrono::milliseconds(key_interval_ms));
                }
                auto t0 = Clock::now();
                suzu_session_process_key(session, tokens[i].keycode, tokens[i].modifiers, &snap);
                auto t1 = Clock::now();
                double dt = elapsed_ms(t0, t1);
                last_key = t1;
                g_stale_token.store(0);
                key_latencies.push_back(dt);
                if (i + 1 == tokens.size()) tail_latencies.push_back(dt);
                if (snap) {
                    if (snap->commit_text) all_commits += snap->commit_text;
                    if (trace_out) trace_out << snapshot_to_json(snap, "key:" + tokens[i].label, paced ? elapsed_ms(due, t1) : dt) << "\n";
                    suzu_snapshot_release(snap);
                    snap = nullptr;
                }
            }
        } else if (cmd == "swap") {
            // swap <光标位置> <文字>：光标换词（只在本机调试用，打印候选与耗时）
            size_t sp2 = arg.find(' ');
            if (sp2 != std::string::npos) {
                const int cur = std::atoi(arg.substr(0, sp2).c_str());
                const std::string text = arg.substr(sp2 + 1);
                char * lines = nullptr;
                auto t0 = Clock::now();
                SuzuStatus st = suzu_core_cursor_swap(core, text.c_str(), cur, &lines);
                std::printf("swap %s @%d status=%d %.0f ms\n%s", text.c_str(), cur, (int)st, elapsed_ms(t0, Clock::now()),
                            lines ? lines : "");
                suzu_string_free(lines);
            }
        } else if (cmd == "settle") {
            const int total = arg.empty() ? 400 : std::atoi(arg.c_str());
            if (fast) {
                poll_refresh();
                const SuzuSnapshot * ps = nullptr;
                if (suzu_session_snapshot(session, &ps) == SUZU_OK && ps) {
                    if (trace_out) trace_out << snapshot_to_json(ps, "probe:end", elapsed_ms(last_key, Clock::now())) << "\n";
                    suzu_snapshot_release(ps);
                }
                continue;
            }
            for (int p : {0, 30, 60, 120, 200, 400}) {
                if (p > total) break;
                wait_with_refresh(last_key + std::chrono::milliseconds(p));
                const SuzuSnapshot * ps = nullptr;
                if (suzu_session_snapshot(session, &ps) == SUZU_OK && ps) {
                    if (trace_out) trace_out << snapshot_to_json(ps, "probe:" + std::to_string(p), elapsed_ms(last_key, Clock::now())) << "\n";
                    suzu_snapshot_release(ps);
                }
            }
            wait_with_refresh(last_key + std::chrono::milliseconds(total));
        } else if (cmd == "mark") {
            if (trace_out) trace_out << "{\"mark\":" << json_escape(arg.c_str()) << "}\n";
        } else if (cmd == "pick" || cmd == "forget") {
            // 按文字找候选（最多翻 20 页），选它或删掉它的学习记录；找不到时记 pick:miss
            const SuzuSnapshot * ps = nullptr;
            int at = -1;
            for (int page = 0; page < 20 && suzu_session_snapshot(session, &ps) == SUZU_OK && ps; ++page) {
                for (uint32_t i = 0; i < ps->candidate_count && at < 0; ++i)
                    if (ps->candidates[i].text && arg == ps->candidates[i].text) at = static_cast<int>(i);
                const int no = ps->page_no;
                suzu_snapshot_release(ps);
                ps = nullptr;
                if (at >= 0 || suzu_session_command(session, SUZU_CMD_PAGE_DOWN, 0, &ps) != SUZU_OK || !ps) break;
                const bool moved = ps->page_no != no;
                suzu_snapshot_release(ps);
                ps = nullptr;
                if (!moved) break;
            }
            if (ps) suzu_snapshot_release(ps);
            suzu_session_command(session, at < 0 ? SUZU_CMD_CLEAR_COMPOSITION : cmd == "pick" ? SUZU_CMD_SELECT : SUZU_CMD_FORGET,
                                 std::max(at, 0), &snap);
            if (snap) {
                if (snap->commit_text) all_commits += snap->commit_text;
                if (trace_out) trace_out << snapshot_to_json(snap, at < 0 ? "pick:miss" : "cmd:" + cmd, 0) << "\n";
                suzu_snapshot_release(snap);
                snap = nullptr;
            }
        } else if (cmd == "host_edit") {
            // 宿主里的编辑：back 退格，word 删词（Ctrl+退格）。刚上屏的词因此撤回学习
            suzu_session_command(session, SUZU_CMD_HOST_EDIT,
                                 SUZU_HOST_EDIT_ARG(arg == "word" ? SUZU_HOST_EDIT_WORD : SUZU_HOST_EDIT_BACKSPACE, 1), &snap);
            if (snap) suzu_snapshot_release(snap);
            snap = nullptr;
        } else if (cmd == "select" || cmd == "highlight" || cmd == "page_down" || cmd == "page_up" ||
                   cmd == "clear" || cmd == "commit") {
            int32_t scmd = SUZU_CMD_CLEAR_COMPOSITION;
            int32_t sarg = arg.empty() ? 0 : std::atoi(arg.c_str());
            if (cmd == "select") scmd = SUZU_CMD_SELECT;
            else if (cmd == "highlight") scmd = SUZU_CMD_HIGHLIGHT;
            else if (cmd == "page_down") scmd = SUZU_CMD_PAGE_DOWN;
            else if (cmd == "page_up") scmd = SUZU_CMD_PAGE_UP;
            else if (cmd == "commit") scmd = SUZU_CMD_COMMIT_COMPOSITION;
            auto t0 = Clock::now();
            suzu_session_command(session, scmd, sarg, &snap);
            auto t1 = Clock::now();
            double dt = elapsed_ms(t0, t1);
            if (snap) {
                if (snap->commit_text) all_commits += snap->commit_text;
                if (trace_out) trace_out << snapshot_to_json(snap, "cmd:" + cmd, dt) << "\n";
                suzu_snapshot_release(snap);
                snap = nullptr;
            }
        }
    }

    SuzuAiStatus ai;
    SUZU_STRUCT_INIT(SuzuAiStatus, ai);
    suzu_core_ai_get_status(core, &ai);

    std::printf(
        "{\"keys\":%zu,\"tail_keys\":%zu,\"key_p50_ms\":%.3f,\"key_p95_ms\":%.3f,\"key_p99_ms\":%.3f,\"key_max_ms\":%.3f,"
        "\"tail_p50_ms\":%.3f,\"tail_p95_ms\":%.3f,\"tail_p99_ms\":%.3f,\"tail_max_ms\":%.3f,"
        "\"ai_state\":%d,\"commits\":%s}\n",
        key_latencies.size(), tail_latencies.size(), percentile(key_latencies, 50), percentile(key_latencies, 95),
        percentile(key_latencies, 99), key_latencies.empty() ? 0.0 : *std::max_element(key_latencies.begin(), key_latencies.end()),
        percentile(tail_latencies, 50), percentile(tail_latencies, 95), percentile(tail_latencies, 99),
        tail_latencies.empty() ? 0.0 : *std::max_element(tail_latencies.begin(), tail_latencies.end()),
        ai.state, json_escape(all_commits.c_str()).c_str());

    suzu_session_destroy(session);
    suzu_core_destroy(core);
    return 0;
}
