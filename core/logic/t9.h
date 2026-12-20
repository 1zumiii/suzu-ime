// 九键拼音（T9）：数字键 2～9 各对应一组字母，一串数字可以对应多种拼音。
// Rime 负责解码：设置页写的拼写规则给每个全拼拼写派生一份纯数字拼写（同一份方案仍认字母，26 键页照常打全拼），
// 歧义由 Rime 的音节切分和词库查询处理。业务层只需要认出九键输入，并按数字码判断候选的读音能否对上按键。
#pragma once
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace suzu::logic {
class ConfigReader;
}

namespace suzu::logic::t9 {

// 编译标记：部署后编译进方案的列表（与双拼的 suzu_shuangpin/compiled 同理，运行时覆盖层热加载不到列表）
inline constexpr char kCompiledKey[] = "suzu_t9/compiled";
inline constexpr char kCompiledValue[] = "t9";

// 九键的拼写规则。音对派生（模糊音）写在它前面，作用于全拼音节。
// 整段替换方案原有的 speller/algebra：雾凇的自动纠错与邻键误触规则按 26 键键位编写，派生成数字后会变成九键上的错码，
// 所以九键下 26 键页也没有这些纠错（见报告的待决策项）。
// 末尾两条擦掉字母、数字混杂的拼写：逐组派生会产生 n4 这类中间态，九键只需要整段数字；拼音栏选定的音节按字母拼写走
inline constexpr const char * kAlgebra[] = {
    // 超级简拼（与雾凇一致）：擦掉 hm、m、n、ng 的独占，再派生首字母与 zh、ch、sh
    "erase/^hm$/",
    "erase/^m$/",
    "erase/^n$/",
    "erase/^ng$/",
    "abbrev/^([a-z]).+$/$1/",
    "abbrev/^([zcs]h).+$/$1/",
    // v u 互通（与雾凇一致）；九键上 u、v 同键，只影响 26 键页
    "derive/^([nl])ve$/$1ue/",
    "derive/^([jqxy])u/$1v/",
    "derive/^([nl])ue$/$1ve/",
    "derive/^([jqxy])v/$1u/",
    // 九宫格数字映射（与雾凇 t9.schema.yaml 一致）：逐组派生，每个拼写都多出数字版本
    "derive/[abc]/2/",
    "derive/[def]/3/",
    "derive/[ghi]/4/",
    "derive/[jkl]/5/",
    "derive/[mno]/6/",
    "derive/[pqrs]/7/",
    "derive/[tuv]/8/",
    "derive/[wxyz]/9/",
    // 擦掉字母、数字混杂的中间态：只留整段字母（原拼写）和整段数字
    "erase/^[a-z]+[2-9].*$/",
    "erase/^[2-9]+[a-z].*$/",
};
inline constexpr size_t kAlgebraN = sizeof(kAlgebra) / sizeof(kAlgebra[0]);

// 方案字母表与始码：在雾凇原有的字母表后加 2～9（1 是分词键，按键层发隔音符，不进字母表）
inline constexpr char kAlphabet[] = "zyxwvutsrqponmlkjihgfedcbaZYXWVUTSRQPONMLKJIHGFEDCBA`23456789";
inline constexpr char kInitials[] = "zyxwvutsrqponmlkjihgfedcbaZYXWVUTSRQPONMLKJIHGFEDCBA23456789";

// 字母对应的数字键；不是小写字母时返回 0（v 与 u 同在 8 键）
char digit_of(char c);
bool is_digit_key(char c);   // 2～9
// 拼音串的数字码：小写字母换成数字，数字原样，其他字符（隔音符、空格、声调已去掉）丢弃
std::string code_of(std::string_view s);

// 编译后的方案里有九键标记
bool active(const ConfigReader & compiled);

// 九键输入允许的按键：数字 2～9、拼音栏选定后写回的小写字母、隔音符、空格
bool keys(std::string_view s);

// 读音组合能否拼出这一段按键：逐字取一个读音，每个读音可以只取前缀（与全拼的简拼判定一致），
// 按键是数字时比数字码，是字母（拼音栏选定的音节）时比字母本身。sy 是候选每个字的可能读音（v 已换成 u）
bool matches(std::string_view seg, const std::vector<std::vector<std::string>> & sy);

}  // namespace suzu::logic::t9
