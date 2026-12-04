// 无 UI 命令行确定性回放测试器（T2 / ime-106）。
// 直接通过 suzu_core.h 窄 C ABI 驱动 libsuzu_input_core，验证逐键候选、AI 重排/生成/二段、
// 用户词频学习与按键延迟分布（P50/P95/P99/max）。
#include <algorithm>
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
            }
        }
        unsigned char ch = static_cast<unsigned char>(seq[i]);
        out.push_back({static_cast<int32_t>(ch), 0, std::string(1, seq[i])});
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
                 "  --script <path>        执行逐键回放脚本（支持 ctx/keys/select/page_down/page_up/clear/commit/option/sleep/wait_ai）\n"
                 "  --trace <path>         将逐键快照写入 JSONL 文件\n"
                 "  --key-interval-ms <N>  按键间固定间隔毫秒（默认 0）\n"
                 "  --full-deploy          启动后执行一次 full_check 部署\n",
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
    bool full_deploy = false;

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
        } else if (a == "--full-deploy") {
            full_deploy = true;
        } else {
            usage(argv[0]);
            return 2;
        }
    }

    if (shared_dir.empty() || user_dir.empty() || script_path.empty()) {
        usage(argv[0]);
        return 2;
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
            if (ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(ms));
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
            for (size_t i = 0; i < tokens.size(); ++i) {
                if (key_interval_ms > 0 && i > 0) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(key_interval_ms));
                }
                auto t0 = Clock::now();
                suzu_session_process_key(session, tokens[i].keycode, tokens[i].modifiers, &snap);
                auto t1 = Clock::now();
                double dt = elapsed_ms(t0, t1);
                key_latencies.push_back(dt);
                if (i + 1 == tokens.size()) tail_latencies.push_back(dt);
                if (snap) {
                    if (snap->commit_text) all_commits += snap->commit_text;
                    if (trace_out) trace_out << snapshot_to_json(snap, "key:" + tokens[i].label, dt) << "\n";
                    suzu_snapshot_release(snap);
                    snap = nullptr;
                }
            }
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
