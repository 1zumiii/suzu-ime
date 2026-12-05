// 中英混输候选的预编辑切分
#include "test_util.h"

#include <map>

#include "logic/mixed_preedit.h"

using namespace suzu::logic;

TCASE("mixed_preedit") {
    const std::map<std::string, std::vector<std::string>> dict = {
        {"隔", {"ge"}}, {"壁", {"bi"}}, {"修", {"xiu"}}, {"好", {"hao"}}, {"了", {"le", "liao"}},
        {"你", {"ni"}}, {"看", {"kan"}}, {"中", {"zhong"}}, {"西", {"xi"}}, {"安", {"an"}}, {"先", {"xian"}},
    };
    auto rd = [&](const std::string & ch) -> std::optional<std::vector<std::string>> {
        auto it = dict.find(ch);
        if (it == dict.end()) return std::nullopt;
        return it->second;
    };
    CHECK_EQ(*mixed_preedit("gebiCodexxiuhaole", "隔壁 Codex 修好了", rd), std::string("ge bi Codex xiu hao le"));
    CHECK_EQ(*mixed_preedit("Claudenikankan", "Claude 你看看", rd), std::string("Claude ni kan kan"));
    CHECK_EQ(*mixed_preedit("xian", "西安", rd), std::string("xi an"));
    CHECK_EQ(*mixed_preedit("xian", "先", rd), std::string("xian"));
    CHECK_EQ(*mixed_preedit("zhgbug", "中国 bug", [&](const std::string & ch) -> std::optional<std::vector<std::string>> {
                 if (ch == "国") return std::vector<std::string>{"guo"};
                 return rd(ch);
             }), std::string("zh g bug"));
    CHECK_EQ(*mixed_preedit("ni'hao", "你好", rd), std::string("ni hao"));
    CHECK(!mixed_preedit("nihao", "你们", rd));
    CHECK(!mixed_preedit("nihao", "你好！", rd));
}
