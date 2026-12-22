#include "session/lunar.h"

#include <cstdint>

namespace suzu::session {

namespace {

#include "session/lunar_table.inc"

constexpr const char * kStems[] = {"甲", "乙", "丙", "丁", "戊", "己", "庚", "辛", "壬", "癸"};
constexpr const char * kBranches[] = {"子", "丑", "寅", "卯", "辰", "巳", "午", "未", "申", "酉", "戌", "亥"};
constexpr const char * kAnimals[] = {"鼠", "牛", "虎", "兔", "龙", "蛇", "马", "羊", "猴", "鸡", "狗", "猪"};
constexpr const char * kNumbers[] = {"十", "一", "二", "三", "四", "五", "六", "七", "八", "九"};
constexpr const char * kWeek[] = {"日", "一", "二", "三", "四", "五", "六"};
constexpr const char * kTermNames[] = {"小寒", "大寒", "立春", "雨水", "惊蛰", "春分", "清明", "谷雨", "立夏", "小满", "芒种", "夏至",
                                       "小暑", "大暑", "立秋", "处暑", "白露", "秋分", "寒露", "霜降", "立冬", "小雪", "大雪", "冬至"};

bool leap_year(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

std::string month_name(int m) {
    return (m == 1 ? std::string("正") : m > 10 ? std::string("十") + kNumbers[m - 10] : std::string(kNumbers[m % 10])) + "月";
}
std::string day_name(int d) {
    if (d <= 10) return std::string("初") + kNumbers[d % 10];
    if (d == 20 || d == 30) return std::string(kNumbers[d / 10]) + "十";
    return (d < 20 ? std::string("十") : std::string("二十")) + kNumbers[d % 10];
}

}  // namespace

std::optional<std::string> lunar_info(const std::string & date) {
    if (date.size() != 8) return std::nullopt;
    int v = 0;
    for (char c : date) {
        if (c < '0' || c > '9') return std::nullopt;
        v = v * 10 + (c - '0');
    }
    const int year = v / 10000, month = v / 100 % 100, day = v % 100;
    if (year < 1901 || year > 2100 || month < 1 || month > 12) return std::nullopt;
    const int in_month[] = {31, leap_year(year) ? 29 : 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (day < 1 || day > in_month[month - 1]) return std::nullopt;
    int yday = day - 1;
    for (int m = 1; m < month; m++) yday += in_month[m - 1];

    int ly = year;                                   // 农历年：正月初一之前算上一年
    int left = yday - static_cast<int>(kYears[ly - 1900] & 63);
    if (left < 0) {
        ly--;
        left = yday + (leap_year(ly) ? 366 : 365) - static_cast<int>(kYears[ly - 1900] & 63);
    }
    const uint32_t info = kYears[ly - 1900];
    const int leap = static_cast<int>(info >> 6 & 15);
    int k = 0;
    for (;; k++) {
        const int n = 29 + static_cast<int>(info >> (10 + k) & 1);
        if (left < n) break;
        left -= n;
    }
    const bool in_leap = leap && k == leap;
    const int lm = leap && k >= leap ? k : k + 1;

    long days = 1;                                   // 1901-01-01 是星期二；这里数到星期几
    for (int y = 1901; y < year; y++) days += leap_year(y) ? 366 : 365;
    std::string s = std::string(kStems[(ly - 4) % 10]) + kBranches[(ly - 4) % 12] + "-" + (in_leap ? "闰" : "") + month_name(lm) + "-" +
                    day_name(left + 1) + "-星期" + kWeek[(days + yday + 1) % 7] + "-" + kAnimals[(ly - 4) % 12];
    for (int t = month * 2 - 2; t < month * 2; t++)
        if (day == kTermBase[t] + static_cast<int>(kTerms[year - 1901] >> (2 * t) & 3)) s += std::string("-") + kTermNames[t];
    return s;
}

}  // namespace suzu::session
