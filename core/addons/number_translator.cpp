// 移植自 rime-ice lua/number_translator.lua（GPL-3.0）
#include "addons/number_translator.h"

#include <string>
#include <string_view>
#include <vector>

#include "logic/input_tools.h"

namespace suzu::addons {
namespace {

void replace_all_inplace(std::string & s, std::string_view from, std::string_view to) {
    if (from.empty()) return;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
}

bool starts_with(std::string_view s, std::string_view p) {
    return s.size() >= p.size() && s.compare(0, p.size(), p) == 0;
}

bool ends_with(std::string_view s, std::string_view p) {
    return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0;
}

std::string decimal_func(std::string_view dec_in, bool upper) {
    static constexpr const char * kPosMap[4] = {"角", "分", "厘", "毫"};
    static constexpr const char * kLower[10] = {"〇", "一", "二", "三", "四", "五", "六", "七", "八", "九"};
    static constexpr const char * kUpper[10] = {"零", "壹", "贰", "叁", "肆", "伍", "陆", "柒", "捌", "玖"};
    const char * const * val_map = upper ? kUpper : kLower;

    std::string dec(dec_in.substr(0, std::min<size_t>(4, dec_in.size())));
    while (!dec.empty() && dec.back() == '0') dec.pop_back();
    if (dec.empty()) return "整";

    std::string res;
    for (size_t i = 0; i < dec.size(); ++i) {
        int val = dec[i] - '0';
        if (val != 0) {
            res += val_map[val];
            res += kPosMap[i];
        } else {
            res += val_map[0];
        }
    }
    std::string dbl = std::string(val_map[0]) + val_map[0];
    replace_all_inplace(res, dbl, val_map[0]);
    replace_all_inplace(res, dbl, val_map[0]);
    return res;
}

std::string format_num4(std::string_view num, bool upper) {
    static constexpr const char * kUnitL[4] = {"", "十", "百", "千"};
    static constexpr const char * kUnitU[4] = {"", "拾", "佰", "仟"};
    static constexpr const char * kFigL[10] = {"〇", "一", "二", "三", "四", "五", "六", "七", "八", "九"};
    static constexpr const char * kFigU[10] = {"零", "壹", "贰", "叁", "肆", "伍", "陆", "柒", "捌", "玖"};
    const char * const * unit = upper ? kUnitU : kUnitL;
    const char * const * fig = upper ? kFigU : kFigL;

    if (num.empty() || num.size() > 4) return fig[0];
    bool all_zero = true;
    for (char c : num) if (c != '0') { all_zero = false; break; }
    if (all_zero) return fig[0];

    std::string res;
    size_t len = num.size();
    for (size_t i = 0; i < len; ++i) {
        int d = num[len - 1 - i] - '0';
        if (d != 0) {
            res = std::string(fig[d]) + unit[i] + res;
        } else {
            res = std::string(fig[0]) + res;
        }
    }
    std::string z = fig[0];
    std::string zz = z + z;
    replace_all_inplace(res, zz, z);
    if (ends_with(res, z)) res.erase(res.size() - z.size());
    if (ends_with(res, z)) res.erase(res.size() - z.size());
    return res;
}

std::string number2cn_char(std::string_view num, bool upper,
                           std::string_view u_wan, std::string_view u_yi,
                           std::string_view w_zero, std::string_view w_one,
                           std::string_view w_ten, std::string_view w_tail) {
    size_t len = num.size();
    std::string res;
    if (len < 5) {
        res = format_num4(num, upper);
    } else if (len < 9) {
        res = format_num4(num.substr(0, len - 4), upper) + std::string(u_wan) +
              format_num4(num.substr(len - 4), upper);
    } else if (len < 13) {
        res = format_num4(num.substr(0, len - 8), upper) + std::string(u_yi) +
              format_num4(num.substr(len - 8, 4), upper) + std::string(u_wan) +
              format_num4(num.substr(len - 4), upper);
    } else {
        res.clear();
    }

    if (starts_with(res, w_zero)) res.erase(0, w_zero.size());
    replace_all_inplace(res, std::string(w_zero) + std::string(u_wan), "");
    replace_all_inplace(res, std::string(w_zero) + std::string(u_yi), "");
    replace_all_inplace(res, std::string(w_zero) + std::string(w_zero), w_zero);
    if (ends_with(res, w_zero)) res.erase(res.size() - w_zero.size());
    if (len > 4) {
        std::string one_ten = std::string(w_one) + std::string(w_ten);
        if (starts_with(res, one_ten)) {
            res.replace(0, one_ten.size(), w_ten);
        }
    }
    if (!res.empty()) {
        res += w_tail;
    } else {
        res = "数值超限！";
    }
    return res;
}

std::string number2zh_digits(std::string_view num, bool upper) {
    static constexpr const char * kFigL[10] = {"〇", "一", "二", "三", "四", "五", "六", "七", "八", "九"};
    static constexpr const char * kFigU[10] = {"零", "壹", "贰", "叁", "肆", "伍", "陆", "柒", "捌", "玖"};
    const char * const * fig = upper ? kFigU : kFigL;
    std::string res;
    for (char c : num) {
        if (c >= '0' && c <= '9') res += fig[c - '0'];
    }
    std::string zz = std::string(fig[0]) + fig[0];
    replace_all_inplace(res, zz, fig[0]);
    replace_all_inplace(res, zz, fig[0]);
    return res;
}

class NumberTranslator final : public pipeline::Translator {
public:
    const char * name() const override { return "number_translator"; }

    void configure(pipeline::ToolHost & host) override {
        std::string pat = host.session().config().get_string("recognizer/patterns/number").value_or("^R[0-9]+[.]?[0-9]*");
        prefix_ = (pat.size() >= 2) ? pat[1] : 'R';
        if (!logic::tools::on(host.session().config(), logic::tools::kAmount)) prefix_ = 0;
    }

    bool accepts(const pipeline::InputView & in) const override {
        std::string_view s = in.input;
        return prefix_ != 0 && s.size() >= 2 && s[0] == prefix_;
    }

    void translate(const pipeline::InputView & in, std::vector<pipeline::Item> & out) override {
        if (!accepts(in)) return;
        std::string_view s = in.input;
        // 去掉开头所有字母（对齐 Lua: string.gsub(input, "^(%a+)", "")）
        size_t pos = 0;
        while (pos < s.size() && ((s[pos] >= 'a' && s[pos] <= 'z') || (s[pos] >= 'A' && s[pos] <= 'Z'))) ++pos;
        std::string_view num_str = s.substr(pos);
        if (num_str.empty()) return;

        // splitNumPart: ^(%d*)(%.?)(%d*)
        size_t i = 0;
        while (i < num_str.size() && num_str[i] >= '0' && num_str[i] <= '9') ++i;
        std::string_view int_part = num_str.substr(0, i);
        bool has_dot = (i < num_str.size() && num_str[i] == '.');
        if (has_dot) ++i;
        size_t dec_start = i;
        while (i < num_str.size() && num_str[i] >= '0' && num_str[i] <= '9') ++i;
        std::string_view dec_part = num_str.substr(dec_start, i - dec_start);

        auto push = [&](std::string text, std::string comment) {
            pipeline::Item it;
            it.cand.type = std::string(s);
            it.cand.start = 0;
            it.cand.end = s.size();
            it.cand.text = std::move(text);
            it.cand.comment = std::move(comment);
            it.origin = pipeline::Origin::Tool;
            out.push_back(std::move(it));
        };

        if (has_dot) {
            push(number2cn_char(int_part, false, "万", "亿", "〇", "一", "十", "点") +
                     number2zh_digits(dec_part, false),
                 "〔数字小写〕");
            push(number2cn_char(int_part, true, "萬", "億", "〇", "一", "十", "点") +
                     number2zh_digits(dec_part, true),
                 "〔数字大写〕");
        } else {
            push(number2cn_char(int_part, false, "万", "亿", "〇", "一", "十", ""), "〔数字小写〕");
            push(number2cn_char(int_part, true, "萬", "億", "零", "壹", "拾", ""), "〔数字大写〕");
        }

        push(number2cn_char(int_part, false, "万", "亿", "〇", "一", "十", "元") +
                 decimal_func(dec_part, false),
             "〔金额小写〕");

        std::string amt_int = number2cn_char(int_part, true, "万", "亿", "零", "壹", "拾", "元");
        std::string amt_dec = decimal_func(dec_part, true);
        if (int_part.size() > 4 && starts_with(amt_int, "拾") &&
            (amt_int.find("万") != std::string::npos || amt_int.find("亿") != std::string::npos)) {
            amt_int.replace(0, std::string_view("拾").size(), "壹拾");
        }
        push(amt_int + amt_dec, "〔金额大写〕");
    }

private:
    char prefix_ = 'R';
};

}  // namespace

std::unique_ptr<pipeline::Translator> make_number_translator() {
    return std::make_unique<NumberTranslator>();
}

}  // namespace suzu::addons
