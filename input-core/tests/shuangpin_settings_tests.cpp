// 双拼方案的设置读写用例（suzu_core_unit_tests 的一部分）
#include <string>

#include "logic/runtime_overrides.h"
#include "logic/shuangpin_schemes.h"
#include "logic/t9.h"
#include "settings/settings.h"
#include "unit_check.h"

using namespace suzu::input;

// 双拼方案：设置页选项与方案表一一对应；补丁整段替换拼写规则（音对派生在前），编译标记是列表，热更新读不到
void test_shuangpin_settings() {
    g_case = "shuangpin_settings";
    namespace sp = suzu::logic::shuangpin;
    const std::string d = settings::describe_json();
    {
        std::string want = "\"options\":[\"全拼\"";
        for (const auto & s : sp::kSchemes) want += std::string(",\"") + s.label + "\"";
        CHECK(d.find(want + "]") != std::string::npos);
        CHECK(settings::describe_json({}, settings::kAndroid).find("suzu_shuangpin/scheme") != std::string::npos);
    }
    auto dir = fresh_dir(g_case);
    const auto file = dir / "suzu_settings.yaml";
    std::string errors;
    // 全拼：不写任何双拼规则
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"suzu_shuangpin/scheme":0})", &errors), SUZU_OK);
    CHECK(slurp(file).find("speller/algebra") == std::string::npos);
    CHECK(slurp(file).find(sp::kCompiledKey) == std::string::npos);
    // 小鹤，模糊音关：整段替换，规则单引号原样写入
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"suzu_shuangpin/scheme":1})", &errors), SUZU_OK);
    std::string yaml = slurp(file);
    CHECK(yaml.find("\"speller/algebra\":\n    - 'erase/^xx$/'\n") != std::string::npos);
    CHECK(yaml.find("speller/algebra/+") == std::string::npos);
    CHECK(yaml.find("\"translator/preedit_format\":") != std::string::npos);
    CHECK(yaml.find("\"recognizer/patterns/punct\": '^V(") != std::string::npos);
    CHECK(yaml.find("__include: symbols_caps_v:/symbols") != std::string::npos);
    CHECK(yaml.find("\"date_translator/date\": date") != std::string::npos);
    CHECK(yaml.find(std::string("\"") + sp::kCompiledKey + "\":\n    - flypy\n") != std::string::npos);
    CHECK(read_settings(dir).find("\"suzu_shuangpin/scheme\":1") != std::string::npos);
    // 显示按键字母：编码显示规则写成空列表，其余双拼规则不变；关掉后恢复展开规则
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"suzu_shuangpin/raw_preedit":true})", &errors), SUZU_OK);
    {
        const std::string raw = slurp(file);
        CHECK(raw.find("\"translator/preedit_format\": []\n") != std::string::npos);
        CHECK(raw.find("\"speller/algebra\":\n    - 'erase/^xx$/'\n") != std::string::npos);
        CHECK(read_settings(dir).find("\"suzu_shuangpin/raw_preedit\":true") != std::string::npos);
    }
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"suzu_shuangpin/raw_preedit":false})", &errors), SUZU_OK);
    CHECK(slurp(file).find("\"translator/preedit_format\":\n    - ") != std::string::npos);
    // 热更新只取平铺标量：编译标记与规则列表都不进覆盖层
    {
        auto flat = suzu::logic::RuntimeOverrides::parse_patch_yaml(yaml);
        CHECK(!flat.count(sp::kCompiledKey));
        CHECK(!flat.count("speller/algebra"));
        CHECK(!flat.count("__include"));
        CHECK(flat.count("suzu_shuangpin/scheme"));
    }
    // 微软双拼的字母表带分号；模糊音开时音对派生排在方案规则之前，同一个列表
    CHECK_EQ(settings::write_json(dir.u8string(),
                                  R"({"suzu_shuangpin/scheme":3,"llm_rerank/unified/fp":true,"suzu_fuzzy/nl":true})", &errors),
             SUZU_OK);
    yaml = slurp(file);
    CHECK(yaml.find("\"speller/alphabet\": 'zyxwvutsrqponmlkjihgfedcbaZYXWVUTSRQPONMLKJIHGFEDCBA;`'") != std::string::npos);
    const size_t head = yaml.find("\"speller/algebra\":\n    - derive/^l/n/\n    - derive/^n/l/\n    - 'erase/^xx$/'");
    CHECK(head != std::string::npos);
    CHECK(yaml.find("speller/algebra", head + 2) == std::string::npos);
    CHECK(yaml.find("    - mspy\n") != std::string::npos);
    // 切回全拼：恢复成追加音对
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"suzu_shuangpin/scheme":0})", &errors), SUZU_OK);
    yaml = slurp(file);
    CHECK(yaml.find("\"speller/algebra/+\":\n    - derive/^l/n/") != std::string::npos);
    CHECK(yaml.find(sp::kCompiledKey) == std::string::npos);
    CHECK(yaml.find("symbols_caps_v") == std::string::npos);
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"suzu_shuangpin/scheme":8})", &errors), SUZU_E_VALIDATION);
}

// 九键拼音：只在 Android 列出、跟设备走；打开时整段替换拼写规则（音对派生在前），优先于双拼；编译标记是列表
void test_t9_settings() {
    g_case = "t9_settings";
    namespace t9 = suzu::logic::t9;
    namespace sp = suzu::logic::shuangpin;
    const auto & A = settings::kAndroid;
    CHECK(settings::describe_json({}, A).find("\"suzu_t9/enabled\"") != std::string::npos);
    CHECK(settings::describe_json().find("suzu_t9/enabled") == std::string::npos);
    auto dir = fresh_dir(g_case);
    const auto file = dir / A.file;
    std::string errors;
    // 关着：不写九键规则
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"suzu_t9/enabled":false})", &errors, A), SUZU_OK);
    CHECK(slurp(file).find(t9::kCompiledKey) == std::string::npos);
    CHECK(slurp(file).find("speller/algebra") == std::string::npos);
    // 打开：整段替换，数字映射与擦除规则在内，字母表加 2～9
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"suzu_t9/enabled":true})", &errors, A), SUZU_OK);
    std::string yaml = slurp(file);
    CHECK(yaml.find("\"speller/algebra\":\n    - 'erase/^hm$/'\n") != std::string::npos);
    CHECK(yaml.find("    - 'derive/[wxyz]/9/'\n    - 'erase/^[a-z]+[2-9].*$/'\n") != std::string::npos);
    CHECK(yaml.find("speller/algebra/+") == std::string::npos);
    CHECK(yaml.find(std::string("\"speller/alphabet\": '") + t9::kAlphabet + "'") != std::string::npos);
    CHECK(yaml.find(std::string("\"speller/initials\": '") + t9::kInitials + "'") != std::string::npos);
    CHECK(yaml.find(std::string("\"") + t9::kCompiledKey + "\":\n    - t9\n") != std::string::npos);
    CHECK(yaml.find("\"translator/keep_comments\": true\n") != std::string::npos);
    {
        auto flat = suzu::logic::RuntimeOverrides::parse_patch_yaml(yaml);
        CHECK(!flat.count(t9::kCompiledKey));
        CHECK(flat.count("suzu_t9/enabled"));
    }
    // 同时选了双拼（比如从电脑同步来）：九键优先，不写双拼规则；音对派生仍在最前
    CHECK_EQ(settings::write_json(dir.u8string(),
                                  R"({"suzu_shuangpin/scheme":1,"llm_rerank/unified/fp":true,"suzu_fuzzy/nl":true})", &errors, A),
             SUZU_OK);
    yaml = slurp(file);
    CHECK(yaml.find("\"speller/algebra\":\n    - derive/^l/n/\n    - derive/^n/l/\n    - 'erase/^hm$/'") != std::string::npos);
    CHECK(yaml.find(sp::kCompiledKey) == std::string::npos);
    CHECK(yaml.find("preedit_format") == std::string::npos);
    CHECK(yaml.find("    - t9\n") != std::string::npos);
    // 关掉九键：回到双拼
    CHECK_EQ(settings::write_json(dir.u8string(), R"({"suzu_t9/enabled":false})", &errors, A), SUZU_OK);
    yaml = slurp(file);
    CHECK(yaml.find(t9::kCompiledKey) == std::string::npos);
    CHECK(yaml.find("keep_comments") == std::string::npos);
    CHECK(yaml.find("    - flypy\n") != std::string::npos);
    // 跟设备走：字段说明带 "device":true，设置备份与设备同步不带它
    {
        const std::string d = settings::describe_json({}, A);
        const size_t at = d.find("\"suzu_t9/enabled\"");
        CHECK(at != std::string::npos && d.find("\"device\":true", at) < d.find('}', at));
    }
    // 桌面端没有这一项
    auto ddir = fresh_dir("t9_settings_desktop");
    CHECK(settings::write_json(ddir.u8string(), R"({"suzu_t9/enabled":true})", &errors) != SUZU_OK ||
          slurp(ddir / settings::kDesktop.file).find(t9::kCompiledKey) == std::string::npos);
}
