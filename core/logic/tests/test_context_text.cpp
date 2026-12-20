// 上文清洗：窗口长度与截断规则
#include "test_util.h"

#include "logic/context_text.h"

using namespace suzu::logic;

namespace {
std::string repeat(const std::string & s, int n) {
    std::string o;
    for (int i = 0; i < n; i++) o += s;
    return o;
}
}  // namespace

TCASE("clean_context_window") {
    // 默认最多留末尾 kContextLookChars + 1 个字
    CHECK_EQ(clean_context(repeat("文", 100)), repeat("文", 100));
    CHECK_EQ(clean_context(repeat("文", 200)), repeat("文", kContextLookChars + 1));
    // 与冻结的 Lua 参考对照时传 80，只留 81 个字
    CHECK_EQ(clean_context(repeat("文", 100), 80), repeat("文", 81));
    // 窗口内远处的符号照样截断
    CHECK_EQ(clean_context("a/" + repeat("字", 99)), repeat("字", 99));
    CHECK_EQ(clean_context("abc/def" + repeat("字", 99)), repeat("字", 99));
    // 符号落在窗口外的不影响
    CHECK_EQ(clean_context("/" + repeat("字", 140)), repeat("字", kContextLookChars + 1));
    // 超过 10 个的连续英文数字仍截断
    CHECK_EQ(clean_context(repeat("字", 90) + "abcdefghijkl" + "好的"), "好的");
    CHECK_EQ(clean_context("字"), "");
}
