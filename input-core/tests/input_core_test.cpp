// Suzu Input Core 集成测试：验证 Rime 部署、快照与 UTF-16 换算、命令、选项、配置 JSON、
// 按应用的选项与重新部署后的会话恢复。宿主上文推入层（ctxlink_host）的单测在 core_unit_tests.cpp。
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "suzu_core.h"
#include <rime_api.h>

namespace fs = std::filesystem;

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            std::fprintf(stderr, "%s:%d: 检查失败：%s\n", __FILE__, __LINE__, #cond);     \
            ++g_failures;                                                                \
        }                                                                                \
    } while (0)

void write_text(const fs::path & p, const std::string & content) {
    fs::create_directories(p.parent_path());
    std::ofstream ofs(p, std::ios::binary);
    ofs << content;
}

struct EventRecorder {
    std::atomic<int> deploy_started{0};
    std::atomic<int> deploy_succeeded{0};
    std::atomic<int> deploy_failed{0};
    std::atomic<int> schema_changed{0};
    std::atomic<int> option_changed{0};
};

void on_event(void * ud, SuzuEventType type, SuzuSession *, const char *) {
    auto * rec = static_cast<EventRecorder *>(ud);
    if (!rec) return;
    switch (type) {
        case SUZU_EVENT_DEPLOY_STARTED:   rec->deploy_started.fetch_add(1); break;
        case SUZU_EVENT_DEPLOY_SUCCEEDED: rec->deploy_succeeded.fetch_add(1); break;
        case SUZU_EVENT_DEPLOY_FAILED:    rec->deploy_failed.fetch_add(1); break;
        case SUZU_EVENT_SCHEMA_CHANGED:   rec->schema_changed.fetch_add(1); break;
        case SUZU_EVENT_OPTION_CHANGED:   rec->option_changed.fetch_add(1); break;
        default:                          break;
    }
}

void wait_deploy_done(SuzuCore * core) {
    for (int i = 0; i < 200; ++i) {
        if (suzu_core_deploy_state(core) != SUZU_DEPLOY_RUNNING) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

// 构造最小自包含 Rime 数据目录：含一个简单拼音方案
void setup_minimal_rime_data(const fs::path & shared_dir, const fs::path & user_dir) {
    write_text(shared_dir / "default.yaml", R"(config_version: '1.0'
schema_list:
  - schema: mini
  - schema: mini_shift
menu:
  page_size: 3
key_binder:
  bindings: []
recognizer:
  patterns: {}
)");

    write_text(shared_dir / "suzu.yaml", R"(config_version: '1.0'
style:
  horizontal: true
  font_point: 16
  scale: 1.25
  theme: "light"
  tags:
    - "alpha"
    - "beta"
app_options:
  com.apple.Terminal:
    ascii_mode: true
)");

    write_text(shared_dir / "mini.dict.yaml", R"(---
name: mini
version: "1.0"
sort: by_weight
...
你好	nihao	100
拟好	nihao	50
泥嚎	nihao	30
你号	nihao	20
你	ni	100
好	hao	100
😀测试	emoji	100
)");

    write_text(shared_dir / "mini.schema.yaml", R"(schema:
  schema_id: mini
  name: "测试方案"
  version: "1.0"

switches:
  - name: ascii_mode
    reset: 0
  - name: ai_rerank
    reset: 1

menu:
  page_size: 3

engine:
  processors:
    - key_binder
    - speller
    - selector
    - navigator
    - express_editor
  segmentors:
    - abc_segmentor
  translators:
    - script_translator

speller:
  alphabet: zyxwvutsrqponmlkjihgfedcba

translator:
  dictionary: mini
)");

    // 带 ascii_composer 的方案：短按左 Shift 上屏原始按键（commit_code），与正式方案相同
    write_text(shared_dir / "mini_shift.schema.yaml", R"(schema:
  schema_id: mini_shift
  name: "Shift 测试方案"
  version: "1.0"

switches:
  - name: ascii_mode
    reset: 0

ascii_composer:
  switch_key:
    Shift_L: commit_code

engine:
  processors:
    - ascii_composer
    - speller
    - selector
    - navigator
    - express_editor
  segmentors:
    - abc_segmentor
  translators:
    - script_translator

speller:
  alphabet: zyxwvutsrqponmlkjihgfedcba

translator:
  dictionary: mini
)");
}

// 短按左 Shift：按下带 Shift 位，松开带 Release 位（与 macOS 前端补发的一对事件相同）
const SuzuSnapshot * tap_shift(SuzuSession * session) {
    const SuzuSnapshot * snap = nullptr;
    CHECK(suzu_session_process_key(session, 0xffe1, 1 << 0, &snap) == SUZU_OK);
    suzu_snapshot_release(snap);
    snap = nullptr;
    CHECK(suzu_session_process_key(session, 0xffe1, 1 << 30, &snap) == SUZU_OK);
    return snap;
}

const SuzuSnapshot * send_text_keys(SuzuSession * session, const std::string & keys) {
    const SuzuSnapshot * snap = nullptr;
    for (char ch : keys) {
        if (snap) {
            suzu_snapshot_release(snap);
            snap = nullptr;
        }
        CHECK(suzu_session_process_key(session, static_cast<int32_t>(ch), 0, &snap) == SUZU_OK);
        CHECK(snap != nullptr);
    }
    return snap;
}

}  // namespace

int run_core_test(const fs::path & root) {
    std::error_code ec;
    fs::remove_all(root, ec);
    const fs::path shared_dir = root / "shared";
    const fs::path user_dir = root / "user";
    setup_minimal_rime_data(shared_dir, user_dir);

    EventRecorder events;
    SuzuCoreConfig cfg;
    SUZU_STRUCT_INIT(SuzuCoreConfig, cfg);
    const std::string shared_s = shared_dir.u8string();
    const std::string user_s = user_dir.u8string();
    cfg.shared_data_dir = shared_s.c_str();
    cfg.user_data_dir = user_s.c_str();
    cfg.app_name = "rime.suzu.ut";
    cfg.event_callback = &on_event;
    cfg.event_user_data = &events;

    SuzuCore * core = nullptr;
    CHECK(suzu_core_create(&cfg, &core) == SUZU_OK);
    CHECK(core != nullptr);
    wait_deploy_done(core);

    // 验证 librime 的 octagram (grammar) 插件已实际加载，librime-lua 不再加载
    {
        RimeApi * api = rime_get_api();
        CHECK(api != nullptr);
        if (api) {
            CHECK(api->find_module("grammar") != nullptr);
#if !defined(_WIN32)
            // Windows 官方预编译的 rime.dll 静态注册了 lua 模块，find_module 查的是注册表（实际由 traits.modules 排除不加载）
            CHECK(api->find_module("lua") == nullptr);
#endif
        }
    }

    // 显式触发一次 full_check 部署并等待完成，确认事件回调
    CHECK(suzu_core_deploy(core, true) == SUZU_OK);
    wait_deploy_done(core);
    CHECK(suzu_core_deploy_state(core) == SUZU_DEPLOY_IDLE);
    CHECK(events.deploy_succeeded.load() >= 1);

    // 方案列表 JSON
    char * json = nullptr;
    CHECK(suzu_core_schema_list_json(core, &json) == SUZU_OK);
    CHECK(json != nullptr && std::strstr(json, "\"id\":\"mini\"") != nullptr);
    suzu_string_free(json);

    // 配置 JSON 读取（对象、布尔、整数、浮点、数组、不存在节点）
    CHECK(suzu_core_config_get_json(core, "suzu", "style/horizontal", &json) == SUZU_OK);
    CHECK(json && std::strcmp(json, "true") == 0);
    suzu_string_free(json);

    CHECK(suzu_core_config_get_json(core, "suzu", "style/font_point", &json) == SUZU_OK);
    CHECK(json && std::strcmp(json, "16") == 0);
    suzu_string_free(json);

    CHECK(suzu_core_config_get_json(core, "suzu", "style/scale", &json) == SUZU_OK);
    CHECK(json && std::strcmp(json, "1.25") == 0);
    suzu_string_free(json);

    CHECK(suzu_core_config_get_json(core, "suzu", "style/tags", &json) == SUZU_OK);
    CHECK(json && std::strcmp(json, "[\"alpha\",\"beta\"]") == 0);
    suzu_string_free(json);

    CHECK(suzu_core_config_get_json(core, "suzu", "style/nonexistent", &json) == SUZU_E_NOT_FOUND);
    CHECK(json == nullptr);

    // 创建会话并激活
    SuzuSession * session = nullptr;
    CHECK(suzu_session_create(core, &session) == SUZU_OK);

    SuzuHostInfo host;
    SUZU_STRUCT_INIT(SuzuHostInfo, host);
    host.app_id = "com.apple.TextEdit";
    host.secure_input = false;
    const SuzuSnapshot * snap = nullptr;
    CHECK(suzu_session_activate(session, &host, &snap) == SUZU_OK);
    CHECK(snap && std::strcmp(snap->schema_id, "mini") == 0);
    CHECK(snap && !snap->ascii_mode);
    suzu_snapshot_release(snap);

    // 按应用选项（com.apple.Terminal 默认 ascii_mode: true）
    host.app_id = "com.apple.Terminal";
    CHECK(suzu_session_activate(session, &host, &snap) == SUZU_OK);
    CHECK(snap && snap->ascii_mode);
    suzu_snapshot_release(snap);

    // 切回 TextEdit 并恢复中文模式
    host.app_id = "com.apple.TextEdit";
    CHECK(suzu_session_activate(session, &host, &snap) == SUZU_OK);
    suzu_snapshot_release(snap);
    CHECK(suzu_session_set_option(session, "ascii_mode", false, &snap) == SUZU_OK);
    CHECK(snap && !snap->ascii_mode);
    suzu_snapshot_release(snap);

    bool opt_val = true;
    CHECK(suzu_session_get_option(session, "ascii_mode", &opt_val) == SUZU_OK);
    CHECK(!opt_val);

    // 跨输入框（不同 session）应沿用全局中英文状态，切到另一个输入框不会跳回旧英文状态
    SuzuSession * session2 = nullptr;
    CHECK(suzu_session_create(core, &session2) == SUZU_OK && session2 != nullptr);
    SuzuHostInfo host2 = host;
    host2.app_id = "com.example.OtherApp";
    CHECK(suzu_session_activate(session2, &host2, &snap) == SUZU_OK);
    CHECK(snap && !snap->ascii_mode);
    suzu_snapshot_release(snap);
    CHECK(suzu_session_set_option(session2, "ascii_mode", true, &snap) == SUZU_OK);
    CHECK(snap && snap->ascii_mode);
    suzu_snapshot_release(snap);
    // 回到 session 切回中文，再切到 session2 时应保持中文
    CHECK(suzu_session_activate(session, &host, &snap) == SUZU_OK);
    suzu_snapshot_release(snap);
    CHECK(suzu_session_set_option(session, "ascii_mode", false, &snap) == SUZU_OK);
    suzu_snapshot_release(snap);
    CHECK(suzu_session_activate(session2, &host2, &snap) == SUZU_OK);
    CHECK(snap && !snap->ascii_mode);
    suzu_snapshot_release(snap);
    suzu_session_destroy(session2);
    CHECK(suzu_session_activate(session, &host, &snap) == SUZU_OK);
    suzu_snapshot_release(snap);

    // 安全输入须同时关闭模型和工坊，并保留进入前已有的隐私设置。
    for (bool previous : {false, true}) {
        CHECK(suzu_session_set_option(session, "ai_no_log", previous, nullptr) == SUZU_OK);
        host.secure_input = true;
        CHECK(suzu_session_activate(session, &host, &snap) == SUZU_OK);
        suzu_snapshot_release(snap);
        CHECK(suzu_session_get_option(session, "ai_no_log", &opt_val) == SUZU_OK && opt_val);
        CHECK(suzu_session_get_option(session, "ai_rerank", &opt_val) == SUZU_OK && !opt_val);
        CHECK(suzu_session_set_option(session, "ai_no_log", false, nullptr) == SUZU_OK);
        CHECK(suzu_session_get_option(session, "ai_no_log", &opt_val) == SUZU_OK && opt_val);
        host.secure_input = false;
        CHECK(suzu_session_activate(session, &host, &snap) == SUZU_OK);
        suzu_snapshot_release(snap);
        CHECK(suzu_session_get_option(session, "ai_no_log", &opt_val) == SUZU_OK && opt_val == previous);
    }
    CHECK(suzu_session_set_option(session, "ai_no_log", false, nullptr) == SUZU_OK);

    // 0) 随时可按的开关键（ime-177）：键位读设置，带 Shift 的符号两种写法都认；改键后旧的默认键交给应用
    {
        constexpr int32_t kS = 1 << 0, kC = 1 << 2, kA = 1 << 3;
        bool ai = false;
        CHECK(suzu_session_get_option(session, "ai_rerank", &ai) == SUZU_OK && ai);
        CHECK(suzu_session_process_key(session, '%', kC | kS, &snap) == SUZU_OK);   // Windows TIP 送 '%'
        CHECK(snap && snap->handled && !snap->composing);
        suzu_snapshot_release(snap);
        CHECK(suzu_session_get_option(session, "ai_rerank", &ai) == SUZU_OK && !ai);
        CHECK(suzu_session_process_key(session, '5', kC | kS, &snap) == SUZU_OK);   // 设置页录成 5
        CHECK(snap && snap->handled);
        suzu_snapshot_release(snap);
        CHECK(suzu_session_get_option(session, "ai_rerank", &ai) == SUZU_OK && ai);
        // Ctrl+C 之类没有绑定的组合键照旧交给应用
        CHECK(suzu_session_process_key(session, 'c', kC, &snap) == SUZU_OK);
        CHECK(snap && !snap->handled);
        suzu_snapshot_release(snap);

        char * errs = nullptr;
        CHECK(suzu_settings_write_json(user_s.c_str(), R"({"key_binder/toggle_ai_rerank": "Control+Alt+a"})", &errs) == SUZU_OK);
        suzu_string_free(errs);
        CHECK(suzu_session_process_key(session, '%', kC | kS, &snap) == SUZU_OK);
        CHECK(snap && !snap->handled);
        suzu_snapshot_release(snap);
        CHECK(suzu_session_get_option(session, "ai_rerank", &ai) == SUZU_OK && ai);
        CHECK(suzu_session_process_key(session, 'a', kC | kA, &snap) == SUZU_OK);
        CHECK(snap && snap->handled);
        suzu_snapshot_release(snap);
        CHECK(suzu_session_get_option(session, "ai_rerank", &ai) == SUZU_OK && !ai);
        CHECK(suzu_session_set_option(session, "ai_rerank", true, &snap) == SUZU_OK);
        suzu_snapshot_release(snap);
        errs = nullptr;
        CHECK(suzu_settings_write_json(user_s.c_str(), R"({"key_binder/toggle_ai_rerank": null})", &errs) == SUZU_OK);
        suzu_string_free(errs);

        // 删除学到的词改键：新键换成 Control+Delete 交给 Rime，旧键不再删词
        suzu_snapshot_release(send_text_keys(session, "nihao"));
        CHECK(suzu_session_process_key(session, 'k', kC, &snap) == SUZU_OK);
        CHECK(snap && !snap->handled && snap->composing);   // 没改键时 Ctrl+K 不归输入法
        suzu_snapshot_release(snap);
        errs = nullptr;
        CHECK(suzu_settings_write_json(user_s.c_str(), R"({"key_binder/delete_candidate": "Control+k"})", &errs) == SUZU_OK);
        suzu_string_free(errs);
        CHECK(suzu_session_process_key(session, 'k', kC, &snap) == SUZU_OK);
        CHECK(snap && snap->handled && snap->composing);
        suzu_snapshot_release(snap);
        CHECK(suzu_session_process_key(session, 0xffff, kC, &snap) == SUZU_OK);
        CHECK(snap && snap->handled && snap->composing);
        suzu_snapshot_release(snap);
        CHECK(suzu_session_process_key(session, 0xff1b, 0, &snap) == SUZU_OK);
        CHECK(snap && !snap->composing);
        suzu_snapshot_release(snap);
        // 不在输入时新键交给应用
        CHECK(suzu_session_process_key(session, 'k', kC, &snap) == SUZU_OK);
        CHECK(snap && !snap->handled);
        suzu_snapshot_release(snap);
        errs = nullptr;
        CHECK(suzu_settings_write_json(user_s.c_str(), R"({"key_binder/delete_candidate": null})", &errs) == SUZU_OK);
        suzu_string_free(errs);
    }

    // 1) 基本拼音组字 + 翻页 + 选词上屏
    snap = send_text_keys(session, "nihao");
    CHECK(snap->handled);
    CHECK(snap->composing);
    CHECK(snap->candidate_count == 3);  // page_size = 3
    CHECK(std::strcmp(snap->candidates[0].text, "你好") == 0);
    CHECK(snap->candidates[0].label && std::strcmp(snap->candidates[0].label, "1") == 0);
    CHECK(!snap->is_last_page);
    CHECK(snap->page_no == 0);
    suzu_snapshot_release(snap);

    // 超时补刷：令牌对不上时不重算，候选不变
    CHECK(suzu_session_command(session, SUZU_CMD_REFRESH, 123456, &snap) == SUZU_OK);
    CHECK(snap && !snap->handled && snap->composing && snap->page_no == 0);
    CHECK(snap && snap->candidate_count == 3 && std::strcmp(snap->candidates[0].text, "你好") == 0);
    suzu_snapshot_release(snap);

    // 翻到下一页
    CHECK(suzu_session_command(session, SUZU_CMD_PAGE_DOWN, 0, &snap) == SUZU_OK);
    CHECK(snap && snap->page_no == 1 && snap->candidate_count >= 1);
    suzu_snapshot_release(snap);

    // 翻回上一页并高亮第 2 项
    CHECK(suzu_session_command(session, SUZU_CMD_PAGE_UP, 0, &snap) == SUZU_OK);
    CHECK(snap && snap->page_no == 0);
    suzu_snapshot_release(snap);

    CHECK(suzu_session_command(session, SUZU_CMD_HIGHLIGHT, 1, &snap) == SUZU_OK);
    CHECK(snap && snap->highlighted == 1);
    suzu_snapshot_release(snap);

    // 选第 0 项上屏
    CHECK(suzu_session_command(session, SUZU_CMD_SELECT, 0, &snap) == SUZU_OK);
    CHECK(snap && snap->commit_text && std::strcmp(snap->commit_text, "你好") == 0);
    CHECK(snap && !snap->composing && snap->candidate_count == 0);
    suzu_snapshot_release(snap);

    // 2) 非 BMP 字符（Emoji 4 字节 UTF-8 -> 2 个 UTF-16 码元）预编辑位置换算
    // 输入 "emojiz" 后选第 0 项 "😀测试"（只覆盖前 5 字节），剩下 "z" 形成两段 preedit："😀测试z"
    snap = send_text_keys(session, "emojiz");
    CHECK(snap && snap->candidate_count >= 1);
    suzu_snapshot_release(snap);
    CHECK(suzu_session_command(session, SUZU_CMD_SELECT, 0, &snap) == SUZU_OK);
    CHECK(snap && snap->composing);
    if (snap && snap->preedit) {
        std::printf("Emoji preedit='%s', caret(UTF-16)=%d, sel=[%d,%d]\n", snap->preedit, snap->preedit_caret,
                    snap->preedit_sel_start, snap->preedit_sel_end);
        // "😀测试" = 2 + 1 + 1 = 4 个 UTF-16 码元（UTF-8 字节数为 10），后接 "z"（1 个 UTF-16 码元）
        // 因此 sel_start == 4, sel_end == 5, caret == 5
        CHECK(snap->preedit_sel_start == 4);
        CHECK(snap->preedit_sel_end == 5);
        CHECK(snap->preedit_caret == 5);
    }
    suzu_snapshot_release(snap);
    CHECK(suzu_session_command(session, SUZU_CMD_CLEAR_COMPOSITION, 0, &snap) == SUZU_OK);
    suzu_snapshot_release(snap);

    // 重新部署后，部署前就存在的会话照常出词：librime 部署时会关闭各会话共用的词典文件，
    // 核心须在部署前清掉全部会话，按键时自动重建并补回按应用的选项（否则只剩用户词库里的词）
    {
        SuzuSession * term = nullptr;
        CHECK(suzu_session_create(core, &term) == SUZU_OK);
        SuzuHostInfo term_host;
        SUZU_STRUCT_INIT(SuzuHostInfo, term_host);
        term_host.app_id = "com.apple.Terminal";
        CHECK(suzu_session_activate(term, &term_host, &snap) == SUZU_OK);
        CHECK(snap && snap->ascii_mode);
        suzu_snapshot_release(snap);
        CHECK(suzu_session_activate(session, &host, &snap) == SUZU_OK);
        suzu_snapshot_release(snap);

        CHECK(suzu_core_deploy(core, true) == SUZU_OK);
        wait_deploy_done(core);
        CHECK(suzu_core_deploy_state(core) == SUZU_DEPLOY_IDLE);

        snap = send_text_keys(session, "nihao");
        CHECK(snap && snap->candidate_count == 3);
        CHECK(snap && snap->candidate_count >= 1 && std::strcmp(snap->candidates[0].text, "你好") == 0);
        suzu_snapshot_release(snap);
        CHECK(suzu_session_command(session, SUZU_CMD_CLEAR_COMPOSITION, 0, &snap) == SUZU_OK);
        suzu_snapshot_release(snap);

        // 重建后的会话仍按宿主应用的选项（Terminal 默认英文）
        CHECK(suzu_session_process_key(term, 'a', 0, &snap) == SUZU_OK);
        CHECK(snap && snap->ascii_mode);
        suzu_snapshot_release(snap);
        suzu_session_destroy(term);
    }

    // 同步用户词库不改 deploy_state，维护期只能用 suzu_core_is_maintaining 观察；维护结束后照常出词
    {
        CHECK(suzu_core_sync_user_data(core) == SUZU_OK);
        CHECK(suzu_core_is_maintaining(core));
        bool finished = false;
        for (int i = 0; i < 1000; ++i) {
            if (!suzu_core_is_maintaining(core)) {
                finished = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        CHECK(finished);
        CHECK(suzu_core_deploy_state(core) == SUZU_DEPLOY_IDLE);
        snap = send_text_keys(session, "nihao");
        CHECK(snap && snap->candidate_count >= 1 && std::strcmp(snap->candidates[0].text, "你好") == 0);
        suzu_snapshot_release(snap);
        CHECK(suzu_session_command(session, SUZU_CMD_CLEAR_COMPOSITION, 0, &snap) == SUZU_OK);
        suzu_snapshot_release(snap);
    }

    // ime-231：组合在 Rime 的上屏流程之外清空后（清空组合、Suzu 自己上屏），短按 Shift 只上屏这次打的字母，
    // 不带上一段的按键（ascii_composer 记着原始按键，只在上屏通知里清零）
    {
        CHECK(suzu_session_select_schema(session, "mini_shift", &snap) == SUZU_OK);
        suzu_snapshot_release(snap);
        snap = send_text_keys(session, "nihao");
        suzu_snapshot_release(snap);
        CHECK(suzu_session_command(session, SUZU_CMD_CLEAR_COMPOSITION, 0, &snap) == SUZU_OK);
        suzu_snapshot_release(snap);
        snap = send_text_keys(session, "ni");
        CHECK(snap && snap->composing);
        suzu_snapshot_release(snap);
        snap = tap_shift(session);
        CHECK(snap && snap->commit_text && std::strcmp(snap->commit_text, "ni") == 0);
        CHECK(snap && snap->ascii_mode);
        suzu_snapshot_release(snap);
        snap = tap_shift(session);   // 回到中文
        CHECK(snap && !snap->ascii_mode);
        suzu_snapshot_release(snap);

        // Rime 自己上屏后同样不带旧按键
        snap = send_text_keys(session, "nihao");
        suzu_snapshot_release(snap);
        CHECK(suzu_session_process_key(session, ' ', 0, &snap) == SUZU_OK);
        CHECK(snap && snap->commit_text && std::strcmp(snap->commit_text, "你好") == 0);
        suzu_snapshot_release(snap);
        snap = send_text_keys(session, "hao");
        suzu_snapshot_release(snap);
        snap = tap_shift(session);
        CHECK(snap && snap->commit_text && std::strcmp(snap->commit_text, "hao") == 0);
        suzu_snapshot_release(snap);
        snap = tap_shift(session);
        suzu_snapshot_release(snap);

        CHECK(suzu_session_select_schema(session, "mini", &snap) == SUZU_OK);
        suzu_snapshot_release(snap);
    }

    suzu_session_destroy(session);
    suzu_core_destroy(core);
    fs::remove_all(root, ec);

    if (g_failures) {
        std::fprintf(stderr, "input_core_test: %d 项失败\n", g_failures);
        return EXIT_FAILURE;
    }
    std::printf("input_core_test 全部通过！\n");
    return EXIT_SUCCESS;
}

#if defined(_WIN32)
int wmain(int argc, wchar_t ** argv) {
    fs::path root = (argc >= 2) ? fs::path(argv[1])
                                : (fs::temp_directory_path() / L"suzu_input_core_test");
    return run_core_test(root);
}
#else
int main(int argc, char ** argv) {
    fs::path root = (argc >= 2) ? fs::u8path(argv[1])
                                : (fs::temp_directory_path() / "suzu_input_core_test");
    return run_core_test(root);
}
#endif
