// 设置字段描述与读取的单元测试（suzu_core_unit_tests 的一部分）
#include <filesystem>
#include <fstream>
#include <random>
#include <string>

#include "settings/settings.h"
#include "unit_check.h"

namespace fs = std::filesystem;
using namespace suzu::input;

static void spit(const fs::path & p, const std::string & s) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    f.write(s.data(), static_cast<std::streamsize>(s.size()));
}

static const char * kBuilt =
    "__build_info:\n"
    "  rime_version: 1.16.0\n"
    "llm_rerank:\n"
    "  badge: \"◇\"\n"
    "  max_candidates: 12\n"
    "  generate: false\n"
    "  unified:\n"
    "    alpha: 0.05\n"
    "    top_gate: 2.5\n"
    "    pg: 2.5\n"
    "recent_boost_filter:\n"
    "  idx: 2\n"
    "  window_hours: 72\n"
    "switches:\n"
    "  - name: ascii_mode\n"
    "    states: [中, Ａ]\n";

void test_settings_describe_and_read() {
    g_case = "settings_read";
    std::string d = settings::describe_json();
    CHECK(d.front() == '[' && d.back() == ']');
    size_t n = 0;
    for (size_t p = d.find("\"key\":"); p != std::string::npos; p = d.find("\"key\":", p + 1)) n++;
    CHECK_EQ(n, (size_t)56);
    // 每页候选数由 Windows 外观页改，能写、不列出
    CHECK(d.find("menu/page_size") == std::string::npos);
    {
        const fs::path user = fs::temp_directory_path() / ("suzu_page_size_" + std::to_string(std::random_device{}()));   // 两个测试程序会同时跑
        fs::remove_all(user);
        fs::create_directories(user);
        std::string err;
        CHECK_EQ(settings::write_json(user.u8string(), R"({"menu/page_size":7})", &err), SUZU_OK);
        std::ifstream f(user / "suzu_settings.yaml", std::ios::binary);
        const std::string yaml((std::istreambuf_iterator<char>(f)), {});
        CHECK(yaml.find("\"menu/page_size\": 7\n") != std::string::npos);   // Windows 服务端按这一行判断有没有变
        CHECK_EQ(settings::write_json(user.u8string(), R"({"menu/page_size":12})", &err), SUZU_E_VALIDATION);
        f.close();
        fs::remove_all(user);
    }
    // 只在一端有的字段：快捷键、崩溃保护、中英混输只在桌面端，选错修正提示与九键拼音只在 Android；其余三端共用
    {
        const std::string a = settings::describe_json({}, settings::kAndroid);
        size_t na = 0;
        for (size_t p = a.find("\"key\":"); p != std::string::npos; p = a.find("\"key\":", p + 1)) na++;
        CHECK_EQ(na, (size_t)43);
        CHECK(a.find("llm_rerank/mixed_") == std::string::npos && a.find("key_binder/") == std::string::npos);
        CHECK(a.find("suzu_ai/crash_breaker") == std::string::npos && a.find(settings::kHwAccelPath) == std::string::npos);
        CHECK(a.find(R"("key":"suzu_fix/hint","group":"输入编辑","type":"bool")") != std::string::npos);
        CHECK(a.find(R"("key":"suzu_fix/hint_pause")") != std::string::npos);
        CHECK(d.find("suzu_fix/hint") == std::string::npos);
        CHECK(d.find("suzu_fix/predict") == std::string::npos);   // 联想只在 Android，是实验功能
        CHECK(a.find(R"(点按即可上屏。","default":true,"experimental":true,"safe":true})") != std::string::npos);
        for (const char * k : {"llm_rerank/generate", "suzu_personal/phrases", "suzu_personal/recent", "suzu_personal/pairs", "suzu_personal/corr",
                               "llm_rerank/unified/top_gate"}) {
            const std::string key = std::string("\"key\":\"") + k + "\"";
            CHECK(a.find(key) != std::string::npos);
            CHECK(d.find(key) != std::string::npos);
        }
        // GPU 加速跟设备走，备份与同步不带
        const size_t hw = d.find(R"("key":"suzu_ai/hw_accel")");
        CHECK(hw != std::string::npos);
        CHECK(d.substr(hw, d.find('}', hw) - hw).find(R"("device":true)") != std::string::npos);
        CHECK(d.find(R"("device":true)") == d.rfind(R"("device":true)"));
    }
    CHECK(d.find("suzu_ai/fuzzy_penalty") == std::string::npos && d.find("unified/alpha") == std::string::npos);
    // 硬件加速：没有 GPU 后端时不列出；设备不满足要求时置灰并换说明
    {
        settings::DeviceAvailability hide;
        hide.hidden.push_back(settings::kHwAccelPath);
        CHECK(settings::describe_json(hide).find(settings::kHwAccelPath) == std::string::npos);
        settings::DeviceAvailability off;
        off.unavailable.emplace_back(settings::kHwAccelPath, "当前设备不满足要求");
        const std::string o = settings::describe_json(off);
        const size_t at = o.find(R"("key":"suzu_ai/hw_accel")");
        CHECK(at != std::string::npos);
        const std::string item = o.substr(at, o.find('}', at) - at);
        CHECK(item.find(R"("help":"当前设备不满足要求")") != std::string::npos);
        CHECK(item.find(R"("available":false)") != std::string::npos);
        CHECK(item.find("experimental") == std::string::npos);   // GPU 加速不再标为实验功能
        CHECK(d.find(R"("key":"suzu_ai/crash_breaker","group":"AI 重排","type":"bool","label":"崩溃保护")") != std::string::npos);
        CHECK(d.find(R"("available":false)") == std::string::npos);
    }
    CHECK(d.find(R"("key":"llm_rerank/unified/stick")") != std::string::npos);
    // 个人习惯的两项接到统一排序实际读取的键上，短词门控单列一项
    CHECK(d.find(R"("key":"llm_rerank/unified/pg")") != std::string::npos);
    CHECK(d.find(R"("key":"llm_rerank/unified/fb")") != std::string::npos);
    CHECK(d.find(R"("key":"llm_rerank/unified/short_gate")") != std::string::npos);
    CHECK(d.find("pair_gamma") == std::string::npos && d.find("freq_beta") == std::string::npos);
    CHECK(d.find(R"("key":"emoji_defer_filter/min_position","group":"候选显示","type":"int")") != std::string::npos);
    // 输入工具每个一个开关，触发词示例随字段给出
    CHECK(d.find(R"("key":"suzu_tools/date","group":"输入工具","type":"bool","label":"日期与时间")") != std::string::npos);
    CHECK(d.find(R"("keys":["rq","sj","xq","dt","ts"])") != std::string::npos);
    CHECK(d.find(R"("keys":["lin`m"])") != std::string::npos);
    CHECK(d.find(R"("key":"key_binder/drop_cand","group":"快捷键","type":"key")") != std::string::npos);
    // 可以清空的快捷键只有全半角，能录单独修饰键的只有中英切换
    CHECK(d.find(R"("default":"Shift","safe":true,"lone_modifier":true})") != std::string::npos);
    CHECK(d.find(R"("default":"","safe":true,"clearable":true})") != std::string::npos);
    CHECK(d.find(R"("key":"llm_rerank/mixed_ambiguous","group":"中英混输","type":"bool")") != std::string::npos);
    CHECK(d.find(R"("default":false,"safe":true})") != std::string::npos);
    CHECK(d.find(R"("key":"suzu_fix/cursor_swap","group":"输入编辑","type":"bool")") != std::string::npos);
    CHECK(d.find(R"("key":"llm_rerank/typo","group":"输入编辑","type":"bool")") != std::string::npos);
    CHECK(d.find(R"("key":"llm_rerank/lattice_async","group":"AI 重排","type":"bool")") != std::string::npos);
    CHECK(d.find(R"("default":true,"safe":true})") != std::string::npos);
    CHECK(d.find(R"("key":"llm_rerank/long_sentence_keep")") != std::string::npos);
    CHECK(d.find(R"("key":"llm_rerank/generate","group":"AI 重排","type":"bool")") != std::string::npos);
    CHECK(d.find(R"("default":1.5,"min":0,"max":10,"step":0.1)") != std::string::npos);
    // 退格撤回时限：AI 与排序页（不是 safe），0～10 秒，默认 10
    CHECK(d.find(R"("key":"recent_boost_filter/undo_seconds","group":"最近用过的词","type":"int")") != std::string::npos);
    CHECK(d.find(R"("default":10,"min":0,"max":10,"step":1)") != std::string::npos);

    fs::path dir = fresh_dir("settings_read");
    // 空目录：内置默认值
    std::string j = read_settings(dir);
    CHECK(j.find(R"("llm_rerank/unified/top_gate":1.5)") != std::string::npos);
    CHECK(j.find(R"("llm_rerank/generate":true)") != std::string::npos);
    CHECK(j.find(R"("recent_boost_filter/window_hours":72)") != std::string::npos);
    CHECK(j.find(R"("llm_rerank/unified/short_gate":2.5)") != std::string::npos);
    CHECK(j.find(R"("llm_rerank/unified/pg":1.5)") != std::string::npos);
    CHECK(j.find(R"("llm_rerank/unified/fb":0)") != std::string::npos);
    // 有编译产物：取生效值
    spit(dir / "build" / "rime_ice.schema.yaml", kBuilt);
    j = read_settings(dir);
    CHECK(j.find(R"("llm_rerank/unified/top_gate":2.5)") != std::string::npos);
    CHECK(j.find(R"("llm_rerank/max_candidates":12)") != std::string::npos);
    CHECK(j.find(R"("llm_rerank/unified/pg":2.5)") != std::string::npos);
    CHECK(j.find(R"("llm_rerank/generate":false)") != std::string::npos);
    // 覆盖值优先（Python 设置页写出的格式，带注释、引号）
    spit(dir / "suzu_settings.yaml",
         "# 由 Suzu 设置页生成\npatch:\n  \"llm_rerank/unified/top_gate\": 3.0\n  \"llm_rerank/generate\": true  # 注释\n"
         "  \"llm_rerank/unknown\": 1\n  \"recent_boost_filter/idx\": abc\n");
    j = read_settings(dir);
    CHECK(j.find(R"("llm_rerank/unified/top_gate":3)") != std::string::npos);
    CHECK(j.find(R"("llm_rerank/generate":true)") != std::string::npos);
    CHECK(j.find(R"("recent_boost_filter/idx":2)") != std::string::npos);   // 写坏的值回落到生效值
    CHECK(j.find("unknown") == std::string::npos);
    // “提升到第几位”去掉了 1：旧文件里的 1 读成 2
    spit(dir / "suzu_settings.yaml", "patch:\n  \"recent_boost_filter/idx\": 1\n");
    j = read_settings(dir);
    CHECK(j.find(R"("recent_boost_filter/idx":2)") != std::string::npos);

    std::string tmp;
    CHECK_EQ(settings::read_json((g_root / "no_such_dir").u8string(), &tmp), SUZU_E_NOT_FOUND);
}
