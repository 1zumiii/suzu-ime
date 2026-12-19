// 双拼方案的设置读写用例（suzu_core_unit_tests 的一部分）
#include <string>

#include "logic/runtime_overrides.h"
#include "logic/shuangpin_schemes.h"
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
