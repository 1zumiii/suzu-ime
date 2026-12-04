#include "rime_backend.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <ctime>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#if !defined(_WIN32)
#include <dlfcn.h>
#endif

#include "build_config.h"
#include "ctxlink_host.h"
#include "suzu_core.h"

#if defined(SUZU_HAS_RIME)
#include <rime_api.h>
#endif

#if defined(SUZU_HAS_AI)
#include "runtime/engine.h"

// core/lua/rime_llm_module.cpp，与本文件编进同一个库。
extern "C" void suzu_lua_collect_garbage();
#endif

// SuzuCore 的部分字段需要从这里读取；定义在 core_internal.h 中共享
#include "core_internal.h"

namespace suzu::input {

// ------------------------------------------------------------------ UTF-8 -> UTF-16

int32_t utf8_byte_offset_to_utf16(const std::string & utf8, int byte_offset) {
    if (byte_offset <= 0 || utf8.empty()) return 0;
    const size_t limit =
        static_cast<size_t>(byte_offset) < utf8.size() ? static_cast<size_t>(byte_offset) : utf8.size();
    int32_t utf16 = 0;
    size_t i = 0;
    while (i < limit) {
        const unsigned char b = static_cast<unsigned char>(utf8[i]);
        if (b < 0x80) {
            i += 1;
            utf16 += 1;
        } else if ((b & 0xE0) == 0xC0) {
            i += (i + 2 <= utf8.size()) ? 2 : 1;
            utf16 += 1;
        } else if ((b & 0xF0) == 0xE0) {
            i += (i + 3 <= utf8.size()) ? 3 : 1;
            utf16 += 1;
        } else if ((b & 0xF8) == 0xF0) {
            if (i + 4 <= utf8.size()) {
                i += 4;
                utf16 += 2;  // 非 BMP 码点在 UTF-16 中占代理对（2 个码元）
            } else {
                i += 1;
                utf16 += 1;
            }
        } else {
            i += 1;
            utf16 += 1;
        }
    }
    return utf16;
}

int32_t rime_core_ai_state() {
#if defined(SUZU_HAS_AI)
    switch (suzu::shared_engine().state()) {
        case suzu::EngineState::Disabled: return SUZU_AI_DISABLED;
        case suzu::EngineState::Loading:  return SUZU_AI_LOADING;
        case suzu::EngineState::Ready:    return SUZU_AI_READY;
        case suzu::EngineState::Idle:
        case suzu::EngineState::Failed:
        default:                          return SUZU_AI_NO_MODEL;
    }
#else
    return SUZU_AI_DISABLED;
#endif
}

namespace {

char * dup_cstr(const std::string & s) {
    char * p = static_cast<char *>(std::malloc(s.size() + 1));
    if (!p) return nullptr;
    std::memcpy(p, s.data(), s.size());
    p[s.size()] = '\0';
    return p;
}

void json_append_escaped(std::string & out, const std::string & s) {
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
}

// 让 librime-lua 启动 Lua VM 时能在 package.cpath 里找到本库同目录下的 rime_llm.so（指向本 dylib 的符号链接），
// 从而 Lua require("rime_llm") 与 C ABI 共用同一个 suzu::shared_engine() 单例。
void ensure_lua_cpath_for_self() {
#if !defined(_WIN32)
    Dl_info info{};
    if (!dladdr(reinterpret_cast<const void *>(&suzu_core_handshake), &info) || !info.dli_fname) {
        return;
    }
    std::error_code ec;
    std::filesystem::path self_path = std::filesystem::weakly_canonical(info.dli_fname, ec);
    if (ec || self_path.empty()) {
        self_path = info.dli_fname;
    }
    const std::string pattern = (self_path.parent_path() / "?.so").string();
    const char * cur = std::getenv("LUA_CPATH_5_4");
    if (!cur || !*cur) cur = std::getenv("LUA_CPATH");
    std::string cur_s = cur ? cur : "";
    if (cur_s.find(pattern) != std::string::npos) return;
    std::string next = cur_s.empty() ? (pattern + ";;") : (pattern + ";" + cur_s);
    setenv("LUA_CPATH_5_4", next.c_str(), 1);
#endif
}

}  // namespace

#if defined(SUZU_HAS_RIME)

struct RimeCoreState {
    SuzuCore * core = nullptr;
    std::mutex rime_mu;  // 串行化全部 librime 调用

    std::mutex sessions_mu;  // 仅保护 rime_id -> SuzuSession* 映射，供通知回调快速查询
    std::unordered_map<RimeSessionId, SuzuSession *> sessions;

    std::atomic<int> deploy_state{SUZU_DEPLOY_IDLE};
    std::string resolved_log_dir;
    bool has_global_ascii_mode = false;
    bool global_ascii_mode = false;
    bool has_global_ascii_punct = false;
    bool global_ascii_punct = false;

    // 候选异常诊断：最近按键的数字摘要（环形），出现异常时连同 Rime 状态写进 suzu_diag.txt（已持有 rime_mu）
    struct KeyDiag {
        int64_t wall_ms = 0;
        int64_t gap_ms = 0;        // 距本会话上一次按键
        uint32_t sid = 0;          // 会话序号（进程内递增）
        char key = '?';            // 按键类别，不记具体字母
        bool handled = false;
        bool last_page = false;
        uint16_t input_len = 0;
        int16_t page_no = 0, count = 0, page_size = 0, highlighted = 0;
        int32_t ai = 0;
    };
    std::vector<KeyDiag> diag_ring;
    size_t diag_next = 0;
    uint32_t diag_sid_seq = 0;
    int64_t diag_last_dump_ms = 0;
    uint32_t diag_dumps = 0;
};

struct RimeSessionState {
    SuzuSession * owner = nullptr;
    RimeSessionId rime_id = 0;
    bool secure_saved_ai_valid = false;
    bool secure_saved_ai_rerank = true;
    // 最近一次激活或按键时的宿主应用与安全输入状态；会话被清掉后重建时据此补回选项
    std::string app_id;
    bool secure_input = false;
    uint32_t diag_sid = 0;
    int64_t diag_last_key_ms = 0;
    int64_t diag_created_ms = 0;
};

namespace {

RimeApi * rime() { return rime_get_api(); }

std::mutex & global_setup_mu() {
    static std::mutex m;
    return m;
}

bool & global_rime_setup_done() {
    static bool done = false;
    return done;
}

void on_rime_notification(void * context_object, RimeSessionId session_id, const char * message_type,
                          const char * message_value) {
    auto * st = static_cast<RimeCoreState *>(context_object);
    if (!st || !st->core || !message_type) return;

    SuzuEventType ev_type{};
    bool should_emit = false;
    const char * detail = message_value;
    SuzuSession * session = nullptr;

    if (std::strcmp(message_type, "deploy") == 0 && message_value) {
        if (std::strcmp(message_value, "start") == 0) {
            st->deploy_state.store(SUZU_DEPLOY_RUNNING, std::memory_order_release);
            ev_type = SUZU_EVENT_DEPLOY_STARTED;
            detail = nullptr;
            should_emit = true;
        } else if (std::strcmp(message_value, "success") == 0) {
            st->deploy_state.store(SUZU_DEPLOY_IDLE, std::memory_order_release);
            ev_type = SUZU_EVENT_DEPLOY_SUCCEEDED;
            detail = nullptr;
            should_emit = true;
        } else if (std::strcmp(message_value, "failure") == 0) {
            st->deploy_state.store(SUZU_DEPLOY_FAILED, std::memory_order_release);
            ev_type = SUZU_EVENT_DEPLOY_FAILED;
            should_emit = true;
        }
    } else if (std::strcmp(message_type, "schema") == 0) {
        ev_type = SUZU_EVENT_SCHEMA_CHANGED;
        should_emit = true;
    } else if (std::strcmp(message_type, "option") == 0) {
        ev_type = SUZU_EVENT_OPTION_CHANGED;
        should_emit = true;
    }

    if (!should_emit) return;

    if (session_id != 0) {
        std::lock_guard<std::mutex> lock(st->sessions_mu);
        auto it = st->sessions.find(session_id);
        if (it != st->sessions.end()) session = it->second;
    }

    if (st->core->events) {
        st->core->events->post(ev_type, session, detail ? std::string(detail) : std::string());
    }
}

RimeTraits make_traits(const SuzuCore * core, const std::string & log_dir) {
    static const char * kModules[] = {"default", "deployer", "lua", "octagram", nullptr};
    RIME_STRUCT(RimeTraits, traits);
    traits.shared_data_dir = core->shared_data_dir.c_str();
    traits.user_data_dir = core->user_data_dir.c_str();
    traits.app_name = core->app_name.empty() ? "rime.suzu" : core->app_name.c_str();
    traits.distribution_name = core->distribution_name.empty() ? "Suzu" : core->distribution_name.c_str();
    traits.distribution_code_name =
        core->distribution_code_name.empty() ? "Suzu" : core->distribution_code_name.c_str();
    traits.distribution_version =
        core->distribution_version.empty() ? SUZU_CORE_VERSION_STRING : core->distribution_version.c_str();
    if (RimeApi * api = rime(); api && RIME_API_AVAILABLE(api, find_module) && api->find_module("lua") != nullptr) {
        traits.modules = kModules;
    }
    traits.min_log_level = 1;  // WARNING
    traits.log_dir = log_dir.c_str();
    return traits;
}

void register_session_mapping(RimeCoreState * st, RimeSessionId id, SuzuSession * owner) {
    if (id == 0) return;
    std::lock_guard<std::mutex> lock(st->sessions_mu);
    st->sessions[id] = owner;
}

void unregister_session_mapping(RimeCoreState * st, RimeSessionId id) {
    if (id == 0) return;
    std::lock_guard<std::mutex> lock(st->sessions_mu);
    st->sessions.erase(id);
}

void apply_app_options_locked(RimeApi * api, RimeSessionId id, const std::string & app_id);
void apply_secure_input_locked(RimeApi * api, RimeSessionState * ss, bool secure_input);

// 把全局中英文状态、按应用的选项和安全输入应用到会话（已持有 rime_mu）
void apply_session_options_locked(RimeCoreState * st, RimeSessionState * ss, RimeApi * api) {
    const RimeSessionId id = ss->rime_id;
    if (id == 0) return;
    if (st->has_global_ascii_mode) api->set_option(id, "ascii_mode", st->global_ascii_mode ? True : False);
    if (st->has_global_ascii_punct) api->set_option(id, "ascii_punct", st->global_ascii_punct ? True : False);
    apply_app_options_locked(api, id, ss->app_id);
    apply_secure_input_locked(api, ss, ss->secure_input);
}

// 在已持有 st->rime_mu 时调用：确保会话拥有有效的 RimeSessionId。
// 部署和同步会清掉全部 Rime 会话，这里按需重建，并补回宿主相关的选项。
RimeSessionId ensure_session_locked(RimeCoreState * st, RimeSessionState * ss) {
    RimeApi * api = rime();
    if (!api) return 0;
    if (api->is_maintenance_mode()) return 0;
    if (ss->rime_id != 0 && api->find_session(ss->rime_id)) {
        return ss->rime_id;
    }
    const bool recreated = ss->rime_id != 0 || !ss->app_id.empty();
    if (ss->rime_id != 0) {
        unregister_session_mapping(st, ss->rime_id);
        ss->rime_id = 0;
    }
    // 旧会话保存的 AI 开关已随会话失效，新会话从方案默认值开始
    ss->secure_saved_ai_valid = false;
    RimeSessionId id = api->create_session();
    if (id != 0) {
        ss->rime_id = id;
        register_session_mapping(st, id, ss->owner);
        if (recreated) apply_session_options_locked(st, ss, api);
    }
    return id;
}

// 读取 app_options/<app_id> 下的布尔选项并应用到 Rime 会话（先查 suzu 配置，再回退 squirrel）
void apply_app_options_locked(RimeApi * api, RimeSessionId id, const std::string & app_id) {
    if (id == 0 || app_id.empty()) return;
    const char * configs[] = {"suzu", "squirrel"};
    const std::string path = "app_options/" + app_id;
    for (const char * cid : configs) {
        RimeConfig cfg{};
        if (!api->config_open(cid, &cfg)) continue;
        RimeConfigIterator it{};
        bool applied = false;
        if (api->config_begin_map(&it, &cfg, path.c_str())) {
            while (api->config_next(&it)) {
                Bool v = False;
                if (it.key && it.path && api->config_get_bool(&cfg, it.path, &v)) {
                    api->set_option(id, it.key, v);
                    applied = true;
                }
            }
            api->config_end(&it);
        }
        api->config_close(&cfg);
        if (applied) break;
    }
}

void apply_secure_input_locked(RimeApi * api, RimeSessionState * ss, bool secure_input) {
    if (!ss || ss->rime_id == 0) return;
    if (secure_input) {
        if (!ss->secure_saved_ai_valid) {
            ss->secure_saved_ai_rerank = api->get_option(ss->rime_id, "ai_rerank") != False;
            ss->secure_saved_ai_valid = true;
        }
        api->set_option(ss->rime_id, "ai_rerank", False);
    } else if (ss->secure_saved_ai_valid) {
        api->set_option(ss->rime_id, "ai_rerank", ss->secure_saved_ai_rerank ? True : False);
        ss->secure_saved_ai_valid = false;
    }
}

// 从 Rime 会话抽取当前完整快照（已持有 rime_mu）
SnapshotData capture_snapshot_locked(RimeApi * api, RimeSessionId id, bool handled) {
    SnapshotData d;
    d.handled = handled;
    d.ai_state = rime_core_ai_state();
    if (!api || id == 0) return d;

    if (RIME_API_AVAILABLE(api, get_input)) {
        if (const char * input = api->get_input(id); input && *input) d.raw_input = input;
    }

    RIME_STRUCT(RimeCommit, commit);
    if (api->get_commit(id, &commit)) {
        if (commit.text && commit.text[0] != '\0') {
            d.commit_text = std::string(commit.text);
        }
        api->free_commit(&commit);
    }

    RIME_STRUCT(RimeContext, ctx);
    if (api->get_context(id, &ctx)) {
        if (ctx.composition.preedit) {
            d.preedit = ctx.composition.preedit;
            d.preedit_caret = utf8_byte_offset_to_utf16(d.preedit, ctx.composition.cursor_pos);
            d.preedit_sel_start = utf8_byte_offset_to_utf16(d.preedit, ctx.composition.sel_start);
            d.preedit_sel_end = utf8_byte_offset_to_utf16(d.preedit, ctx.composition.sel_end);
        }
        if (ctx.commit_text_preview && ctx.commit_text_preview[0] != '\0') {
            d.commit_preview = std::string(ctx.commit_text_preview);
        }

        const auto & menu = ctx.menu;
        d.page_size = menu.page_size > 0 ? static_cast<uint32_t>(menu.page_size) : 0;
        d.page_no = menu.page_no >= 0 ? static_cast<uint32_t>(menu.page_no) : 0;
        d.is_last_page = menu.is_last_page != False;

        const size_t select_keys_len = menu.select_keys ? std::strlen(menu.select_keys) : 0;
        if (menu.num_candidates > 0 && menu.candidates) {
            d.candidates.reserve(static_cast<size_t>(menu.num_candidates));
            for (int i = 0; i < menu.num_candidates; ++i) {
                CandidateData c;
                c.text = menu.candidates[i].text ? menu.candidates[i].text : "";
                if (menu.candidates[i].comment && menu.candidates[i].comment[0] != '\0') {
                    c.comment = std::string(menu.candidates[i].comment);
                }
                if (ctx.select_labels && ctx.select_labels[i] && ctx.select_labels[i][0] != '\0') {
                    c.label = std::string(ctx.select_labels[i]);
                } else if (static_cast<size_t>(i) < select_keys_len) {
                    c.label = std::string(1, menu.select_keys[i]);
                } else {
                    c.label = std::to_string((i + 1) % 10);
                }
                d.candidates.push_back(std::move(c));
            }
            d.highlighted = menu.highlighted_candidate_index;
        } else {
            d.highlighted = -1;
        }
        api->free_context(&ctx);
    }

    RIME_STRUCT(RimeStatus, st);
    if (api->get_status(id, &st)) {
        if (st.schema_id) d.schema_id = st.schema_id;
        if (st.schema_name) d.schema_name = st.schema_name;
        d.composing = st.is_composing != False;
        d.ascii_mode = st.is_ascii_mode != False;
        d.full_shape = st.is_full_shape != False;
        d.simplified = st.is_simplified != False;
        d.ascii_punct = st.is_ascii_punct != False;
        api->free_status(&st);
    }

    return d;
}

// ---- 候选异常诊断 ----
// 只记数字与按键类别，不记拼音、候选文字和上文。规则：一个小写字母键被处理、输入串是纯拼音（2～12 个字母，不以 i、u、v 开头）时，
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
    const std::filesystem::path path = std::filesystem::path(st->core->user_data_dir) / "suzu_diag.txt";
    std::error_code ec;
    if (std::filesystem::file_size(path, ec) > 256 * 1024 && !ec) {
        std::filesystem::path old = path;
        old += ".old";
        std::filesystem::rename(path, old, ec);
    }
    FILE * f = std::fopen(path.string().c_str(), "a");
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

bool serialize_config_node(RimeApi * api, RimeConfig * cfg, const char * key, std::string & out, int depth) {
    if (depth > 32) return false;
    const char * k = (key && key[0] != '\0') ? key : "";

    // 1. Map
    RimeConfigIterator it{};
    if (api->config_begin_map(&it, cfg, k)) {
        out.push_back('{');
        bool first = true;
        while (api->config_next(&it)) {
            if (!first) out.push_back(',');
            first = false;
            json_append_escaped(out, it.key ? it.key : "");
            out.push_back(':');
            std::string val;
            if (!it.path || !serialize_config_node(api, cfg, it.path, val, depth + 1)) {
                out += "null";
            } else {
                out += val;
            }
        }
        api->config_end(&it);
        out.push_back('}');
        return true;
    }

    // 2. List
    if (api->config_begin_list(&it, cfg, k)) {
        out.push_back('[');
        bool first = true;
        while (api->config_next(&it)) {
            if (!first) out.push_back(',');
            first = false;
            std::string val;
            if (!it.path || !serialize_config_node(api, cfg, it.path, val, depth + 1)) {
                out += "null";
            } else {
                out += val;
            }
        }
        api->config_end(&it);
        out.push_back(']');
        return true;
    }

    // 3. Scalar
    const char * raw = api->config_get_cstring(cfg, k);
    if (!raw) return false;

    // 区分字面布尔、整数、浮点与字符串，避免把 "0"/"1" 误判为布尔
    if (std::strcmp(raw, "true") == 0 || std::strcmp(raw, "True") == 0) {
        out += "true";
        return true;
    }
    if (std::strcmp(raw, "false") == 0 || std::strcmp(raw, "False") == 0) {
        out += "false";
        return true;
    }
    int iv = 0;
    if (api->config_get_int(cfg, k, &iv)) {
        // 确认整个字符串就是该整数（排除 "12abc" 或带小数点）
        char * end = nullptr;
        long long parsed = std::strtoll(raw, &end, 10);
        if (end && *end == '\0' && end != raw && parsed == static_cast<long long>(iv)) {
            out += std::to_string(iv);
            return true;
        }
    }
    double dv = 0.0;
    if (api->config_get_double(cfg, k, &dv) && std::isfinite(dv)) {
        char * end = nullptr;
        (void)std::strtod(raw, &end);
        if (end && *end == '\0' && end != raw) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%.15g", dv);
            out += buf;
            return true;
        }
    }
    json_append_escaped(out, raw);
    return true;
}

}  // namespace

SuzuStatus rime_core_init(SuzuCore * core, RimeCoreStatePtr & out_state) {
    RimeApi * api = rime();
    if (!api) return SUZU_E_INTERNAL;

    ensure_lua_cpath_for_self();

    RimeCoreStatePtr st(new RimeCoreState());
    st->core = core;

    std::error_code ec;
    std::filesystem::create_directories(core->user_data_dir, ec);
    if (!core->log_dir.empty()) {
        st->resolved_log_dir = core->log_dir;
        std::filesystem::create_directories(st->resolved_log_dir, ec);
    } else {
        st->resolved_log_dir = (std::filesystem::path(core->user_data_dir) / "logs").string();
        std::filesystem::create_directories(st->resolved_log_dir, ec);
    }

    RimeTraits traits = make_traits(core, st->resolved_log_dir);
    {
        std::lock_guard<std::mutex> lock(global_setup_mu());
        if (!global_rime_setup_done()) {
            api->setup(&traits);
            global_rime_setup_done() = true;
        }
    }

    api->set_notification_handler(&on_rime_notification, st.get());
    api->initialize(&traits);

    // 后台部署检查，不等待完成；先初始化 deployer 再调度 suzu.yaml（与鼠须管部署 squirrel.yaml 同理）
    st->deploy_state.store(SUZU_DEPLOY_RUNNING, std::memory_order_release);
    if (RIME_API_AVAILABLE(api, deployer_initialize)) {
        api->deployer_initialize(&traits);
    }
    if (RIME_API_AVAILABLE(api, deploy_config_file)) {
        api->deploy_config_file("suzu.yaml", "config_version");
    }
    if (!api->start_maintenance(False)) {
        st->deploy_state.store(SUZU_DEPLOY_IDLE, std::memory_order_release);
    }

    out_state = std::move(st);
    return SUZU_OK;
}

void rime_core_shutdown(RimeCoreState * state) {
    if (!state) return;
    RimeApi * api = rime();
    if (api) {
        api->join_maintenance_thread();
        std::lock_guard<std::mutex> lock(state->rime_mu);
        api->set_notification_handler(nullptr, nullptr);
        api->cleanup_all_sessions();
        api->finalize();
    }
    {
        std::lock_guard<std::mutex> lock(state->sessions_mu);
        state->sessions.clear();
    }
}

SuzuStatus rime_core_deploy(RimeCoreState * state, bool full_check) {
    if (!state) return SUZU_E_INVALID_ARGUMENT;
    RimeApi * api = rime();
    if (!api) return SUZU_E_INTERNAL;

    std::lock_guard<std::mutex> lock(state->rime_mu);
    if (api->is_maintenance_mode()) {
        return SUZU_E_NOT_READY;
    }
    state->deploy_state.store(SUZU_DEPLOY_RUNNING, std::memory_order_release);
    // 部署会关闭各会话共用的词典文件，留下的会话只剩用户词库可查（鼠须管、小狼毫同样在部署前清掉会话）。
    // 会话在下次按键时由 ensure_session_locked 重建。
    api->cleanup_all_sessions();
    if (RIME_API_AVAILABLE(api, deploy_config_file)) {
        api->deploy_config_file("suzu.yaml", "config_version");
    }
    if (!api->start_maintenance(full_check ? True : False)) {
        state->deploy_state.store(SUZU_DEPLOY_IDLE, std::memory_order_release);
    }
    return SUZU_OK;
}

SuzuDeployState rime_core_deploy_state(const RimeCoreState * state) {
    if (!state) return SUZU_DEPLOY_IDLE;
    return static_cast<SuzuDeployState>(state->deploy_state.load(std::memory_order_acquire));
}

SuzuStatus rime_core_sync_user_data(RimeCoreState * state) {
    if (!state) return SUZU_E_INVALID_ARGUMENT;
    RimeApi * api = rime();
    if (!api) return SUZU_E_INTERNAL;

    std::lock_guard<std::mutex> lock(state->rime_mu);
    if (api->is_maintenance_mode()) return SUZU_E_NOT_READY;
    // 会话清掉后，Lua 脚本（如 search.lua 的 Memory）仍持有用户词库，要先回收，同步才能打开 LevelDB。
    api->cleanup_all_sessions();
#if defined(SUZU_HAS_AI)
    suzu_lua_collect_garbage();
#endif
    return api->sync_user_data() ? SUZU_OK : SUZU_E_INTERNAL;
}

SuzuStatus rime_core_config_get_json(RimeCoreState * state, const char * config_id, const char * key,
                                     char ** out_json) {
    if (!state || !config_id || !out_json) return SUZU_E_INVALID_ARGUMENT;
    *out_json = nullptr;
    RimeApi * api = rime();
    if (!api) return SUZU_E_INTERNAL;

    std::lock_guard<std::mutex> lock(state->rime_mu);
    if (api->is_maintenance_mode()) return SUZU_E_NOT_READY;

    RimeConfig cfg{};
    if (!api->config_open(config_id, &cfg)) {
        return SUZU_E_NOT_FOUND;
    }
    std::string json;
    const bool ok = serialize_config_node(api, &cfg, key, json, 0);
    api->config_close(&cfg);
    if (!ok) return SUZU_E_NOT_FOUND;

    *out_json = dup_cstr(json);
    return *out_json ? SUZU_OK : SUZU_E_INTERNAL;
}

SuzuStatus rime_core_schema_list_json(RimeCoreState * state, char ** out_json) {
    if (!state || !out_json) return SUZU_E_INVALID_ARGUMENT;
    *out_json = nullptr;
    RimeApi * api = rime();
    if (!api) return SUZU_E_INTERNAL;

    std::lock_guard<std::mutex> lock(state->rime_mu);
    if (api->is_maintenance_mode()) return SUZU_E_NOT_READY;

    RimeSchemaList list{};
    if (!api->get_schema_list(&list)) {
        *out_json = dup_cstr("[]");
        return *out_json ? SUZU_OK : SUZU_E_INTERNAL;
    }
    std::string json = "[";
    for (size_t i = 0; i < list.size; ++i) {
        if (i > 0) json.push_back(',');
        json += "{\"id\":";
        json_append_escaped(json, list.list[i].schema_id ? list.list[i].schema_id : "");
        json += ",\"name\":";
        json_append_escaped(json, list.list[i].name ? list.list[i].name : "");
        json.push_back('}');
    }
    json.push_back(']');
    api->free_schema_list(&list);

    *out_json = dup_cstr(json);
    return *out_json ? SUZU_OK : SUZU_E_INTERNAL;
}

RimeSessionStatePtr rime_session_create(RimeCoreState * core_state, SuzuSession * owner) {
    RimeSessionStatePtr ss(new RimeSessionState());
    ss->owner = owner;
    if (core_state) {
        std::lock_guard<std::mutex> lock(core_state->rime_mu);
        (void)ensure_session_locked(core_state, ss.get());
    }
    return ss;
}

void rime_session_destroy(RimeCoreState * core_state, RimeSessionState * session_state) {
    if (!core_state || !session_state) return;
    ctxlink_unbind_session(session_state->owner);
    std::lock_guard<std::mutex> lock(core_state->rime_mu);
    if (session_state->rime_id != 0) {
        RimeApi * api = rime();
        if (api && api->find_session(session_state->rime_id)) {
            api->destroy_session(session_state->rime_id);
        }
        unregister_session_mapping(core_state, session_state->rime_id);
        session_state->rime_id = 0;
    }
}

SnapshotData rime_session_activate(RimeCoreState * core_state, RimeSessionState * session_state,
                                   const SuzuSession * owner, const std::string & app_id, bool secure_input,
                                   int32_t ctx_source, const std::string & ctx_text) {
    ctxlink_bind_session(owner, app_id, secure_input, ctx_source, ctx_text, /*mark_fg_change=*/true);
    std::lock_guard<std::mutex> lock(core_state->rime_mu);
    session_state->app_id = app_id;
    session_state->secure_input = secure_input;
    RimeSessionId id = ensure_session_locked(core_state, session_state);
    RimeApi * api = rime();
    if (id != 0 && api) apply_session_options_locked(core_state, session_state, api);
    return capture_snapshot_locked(api, id, /*handled=*/false);
}

SnapshotData rime_session_deactivate(RimeCoreState * core_state, RimeSessionState * session_state,
                                     const SuzuSession * owner) {
    ctxlink_unbind_session(owner);
    std::lock_guard<std::mutex> lock(core_state->rime_mu);
    RimeApi * api = rime();
    if (!api || session_state->rime_id == 0 || !api->find_session(session_state->rime_id)) {
        SnapshotData d;
        d.ai_state = rime_core_ai_state();
        return d;
    }
    api->commit_composition(session_state->rime_id);
    return capture_snapshot_locked(api, session_state->rime_id, /*handled=*/false);
}

SnapshotData rime_session_process_key(RimeCoreState * core_state, RimeSessionState * session_state,
                                      const SuzuSession * owner, const std::string & app_id, bool secure_input,
                                      int32_t ctx_source, const std::string & ctx_text, int32_t keycode,
                                      int32_t modifiers) {
    ctxlink_bind_session(owner, app_id, secure_input, ctx_source, ctx_text, /*mark_fg_change=*/false);
    std::lock_guard<std::mutex> lock(core_state->rime_mu);
    session_state->app_id = app_id;
    session_state->secure_input = secure_input;
    RimeSessionId id = ensure_session_locked(core_state, session_state);
    RimeApi * api = rime();
    if (!api || id == 0) {
        SnapshotData d;
        d.handled = false;
        d.ai_state = rime_core_ai_state();
        return d;
    }
    const bool handled = api->process_key(id, keycode, modifiers) != False;
    core_state->global_ascii_mode = api->get_option(id, "ascii_mode") != False;
    core_state->has_global_ascii_mode = true;
    core_state->global_ascii_punct = api->get_option(id, "ascii_punct") != False;
    core_state->has_global_ascii_punct = true;
    SnapshotData snap = capture_snapshot_locked(api, id, handled);
    diag_after_key_locked(core_state, session_state, api, id, keycode, modifiers, handled, snap);
    return snap;
}

SuzuStatus rime_session_command(RimeCoreState * core_state, RimeSessionState * session_state,
                                const SuzuSession * owner, const std::string & app_id, bool secure_input,
                                int32_t ctx_source, const std::string & ctx_text, int32_t command, int32_t arg,
                                SnapshotData & out_data) {
    ctxlink_bind_session(owner, app_id, secure_input, ctx_source, ctx_text, /*mark_fg_change=*/false);
    std::lock_guard<std::mutex> lock(core_state->rime_mu);
    session_state->app_id = app_id;
    session_state->secure_input = secure_input;
    RimeSessionId id = ensure_session_locked(core_state, session_state);
    RimeApi * api = rime();
    if (!api || id == 0) {
        return SUZU_E_NOT_READY;
    }

    bool ok = false;
    switch (command) {
        case SUZU_CMD_SELECT:
            if (arg < 0) return SUZU_E_INVALID_ARGUMENT;
            ok = api->select_candidate_on_current_page(id, static_cast<size_t>(arg)) != False;
            break;
        case SUZU_CMD_HIGHLIGHT:
            if (arg < 0) return SUZU_E_INVALID_ARGUMENT;
            if (RIME_API_AVAILABLE(api, highlight_candidate_on_current_page)) {
                ok = api->highlight_candidate_on_current_page(id, static_cast<size_t>(arg)) != False;
            }
            break;
        case SUZU_CMD_FORGET:
            if (arg < 0) return SUZU_E_INVALID_ARGUMENT;
            if (RIME_API_AVAILABLE(api, delete_candidate_on_current_page)) {
                ok = api->delete_candidate_on_current_page(id, static_cast<size_t>(arg)) != False;
            }
            break;
        case SUZU_CMD_PAGE_UP:
            if (RIME_API_AVAILABLE(api, change_page)) {
                ok = api->change_page(id, True) != False;
            }
            break;
        case SUZU_CMD_PAGE_DOWN:
            if (RIME_API_AVAILABLE(api, change_page)) {
                ok = api->change_page(id, False) != False;
            }
            break;
        case SUZU_CMD_COMMIT_COMPOSITION:
            ok = api->commit_composition(id) != False;
            break;
        case SUZU_CMD_CLEAR_COMPOSITION:
            api->clear_composition(id);
            ok = true;
            break;
        case SUZU_CMD_SET_CARET:
            if (arg < 0) return SUZU_E_INVALID_ARGUMENT;
            api->set_caret_pos(id, static_cast<size_t>(arg));
            ok = true;
            break;
        default:
            return SUZU_E_INVALID_ARGUMENT;
    }

    out_data = capture_snapshot_locked(api, id, ok);
    return SUZU_OK;
}

SnapshotData rime_session_snapshot(RimeCoreState * core_state, RimeSessionState * session_state) {
    std::lock_guard<std::mutex> lock(core_state->rime_mu);
    RimeSessionId id = ensure_session_locked(core_state, session_state);
    return capture_snapshot_locked(rime(), id, /*handled=*/false);
}

SuzuStatus rime_session_set_option(RimeCoreState * core_state, RimeSessionState * session_state,
                                   const char * option, bool value, SnapshotData & out_data) {
    if (!option || option[0] == '\0') return SUZU_E_INVALID_ARGUMENT;
    std::lock_guard<std::mutex> lock(core_state->rime_mu);
    RimeSessionId id = ensure_session_locked(core_state, session_state);
    RimeApi * api = rime();
    if (!api || id == 0) return SUZU_E_NOT_READY;
    api->set_option(id, option, value ? True : False);
    if (std::strcmp(option, "ascii_mode") == 0) {
        core_state->global_ascii_mode = value;
        core_state->has_global_ascii_mode = true;
    } else if (std::strcmp(option, "ascii_punct") == 0) {
        core_state->global_ascii_punct = value;
        core_state->has_global_ascii_punct = true;
    }
    out_data = capture_snapshot_locked(api, id, /*handled=*/true);
    return SUZU_OK;
}

SuzuStatus rime_session_get_option(RimeCoreState * core_state, RimeSessionState * session_state,
                                   const char * option, bool * out_value) {
    if (!option || option[0] == '\0' || !out_value) return SUZU_E_INVALID_ARGUMENT;
    std::lock_guard<std::mutex> lock(core_state->rime_mu);
    RimeSessionId id = ensure_session_locked(core_state, session_state);
    RimeApi * api = rime();
    if (!api || id == 0) return SUZU_E_NOT_READY;
    *out_value = api->get_option(id, option) != False;
    return SUZU_OK;
}

SuzuStatus rime_session_select_schema(RimeCoreState * core_state, RimeSessionState * session_state,
                                      const char * schema_id, SnapshotData & out_data) {
    if (!schema_id || schema_id[0] == '\0') return SUZU_E_INVALID_ARGUMENT;
    std::lock_guard<std::mutex> lock(core_state->rime_mu);
    RimeSessionId id = ensure_session_locked(core_state, session_state);
    RimeApi * api = rime();
    if (!api || id == 0) return SUZU_E_NOT_READY;
    if (!api->select_schema(id, schema_id)) return SUZU_E_NOT_FOUND;
    out_data = capture_snapshot_locked(api, id, /*handled=*/true);
    return SUZU_OK;
}

#else  // !SUZU_HAS_RIME

struct RimeCoreState {};
struct RimeSessionState {};

SuzuStatus rime_core_init(SuzuCore *, RimeCoreStatePtr & out_state) {
    out_state.reset(new RimeCoreState());
    return SUZU_OK;
}
void rime_core_shutdown(RimeCoreState *) {}
SuzuStatus rime_core_deploy(RimeCoreState *, bool) { return SUZU_E_NOT_IMPLEMENTED; }
SuzuDeployState rime_core_deploy_state(const RimeCoreState *) { return SUZU_DEPLOY_IDLE; }
SuzuStatus rime_core_sync_user_data(RimeCoreState *) { return SUZU_E_NOT_IMPLEMENTED; }
SuzuStatus rime_core_config_get_json(RimeCoreState *, const char *, const char *, char ** out_json) {
    if (out_json) *out_json = nullptr;
    return SUZU_E_NOT_IMPLEMENTED;
}
SuzuStatus rime_core_schema_list_json(RimeCoreState *, char ** out_json) {
    if (out_json) *out_json = nullptr;
    return SUZU_E_NOT_IMPLEMENTED;
}
RimeSessionStatePtr rime_session_create(RimeCoreState *, SuzuSession *) {
    return RimeSessionStatePtr(new RimeSessionState());
}
void rime_session_destroy(RimeCoreState *, RimeSessionState *) {}
SnapshotData rime_session_activate(RimeCoreState *, RimeSessionState *, const SuzuSession *, const std::string &, bool,
                                   int32_t, const std::string &) {
    return SnapshotData{};
}
SnapshotData rime_session_deactivate(RimeCoreState *, RimeSessionState *, const SuzuSession *) { return SnapshotData{}; }
SnapshotData rime_session_process_key(RimeCoreState *, RimeSessionState *, const SuzuSession *, const std::string &,
                                      bool, int32_t, const std::string &, int32_t, int32_t) {
    return SnapshotData{};
}
SuzuStatus rime_session_command(RimeCoreState *, RimeSessionState *, const SuzuSession *, const std::string &, bool,
                                int32_t, const std::string &, int32_t, int32_t, SnapshotData &) {
    return SUZU_E_NOT_IMPLEMENTED;
}
SnapshotData rime_session_snapshot(RimeCoreState *, RimeSessionState *) { return SnapshotData{}; }
SuzuStatus rime_session_set_option(RimeCoreState *, RimeSessionState *, const char *, bool, SnapshotData &) {
    return SUZU_E_NOT_IMPLEMENTED;
}
SuzuStatus rime_session_get_option(RimeCoreState *, RimeSessionState *, const char *, bool *) {
    return SUZU_E_NOT_IMPLEMENTED;
}
SuzuStatus rime_session_select_schema(RimeCoreState *, RimeSessionState *, const char *, SnapshotData &) {
    return SUZU_E_NOT_IMPLEMENTED;
}

#endif  // SUZU_HAS_RIME

void RimeCoreStateDeleter::operator()(RimeCoreState * p) const { delete p; }
void RimeSessionStateDeleter::operator()(RimeSessionState * p) const { delete p; }

}  // namespace suzu::input
