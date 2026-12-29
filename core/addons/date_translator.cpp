// 移植自 rime-ice lua/date_translator.lua 与 convert_ar_num_to_zh.lua（GPL-3.0）
#include "addons/date_translator.h"

#include <cstdio>
#include <ctime>
#include <string>
#include <string_view>
#include <vector>

#include "logic/input_tools.h"

namespace suzu::addons {
namespace {

constexpr const char * kMonthLong[12] = {
    "January", "February", "March",     "April",   "May",      "June",
    "July",    "August",   "September", "October", "November", "December",
};
constexpr const char * kWeekCn[7] = {"日", "一", "二", "三", "四", "五", "六"};
constexpr const char * kZhDigits[10] = {"零", "一", "二", "三", "四", "五", "六", "七", "八", "九"};
constexpr const char * kZhUnits[10] = {"", "十", "百", "千", "万", "十", "百", "千", "亿", "十"};

// 等价于 convert_ar_num_to_zh.lua 的 convert(number)
std::string convert_ar_num_to_zh(int n) {
    if (n < 0) return std::to_string(n);
    if (n < 10) return kZhDigits[n];
    if (n < 20) {
        int d = n % 10;
        return d == 0 ? std::string("十") : (std::string("十") + kZhDigits[d]);
    }
    std::string s = std::to_string(n);
    size_t len = s.size();
    bool pre_zero = false;
    std::string res;
    for (size_t i = 0; i < len; ++i) {
        int digit = s[i] - '0';
        const char * unit = (len - i - 1 < 10) ? kZhUnits[len - i - 1] : "";
        if (digit == 0) {
            if (!pre_zero) res += kZhDigits[0];
            pre_zero = true;
        } else {
            res += kZhDigits[digit];
            res += unit;
            pre_zero = false;
        }
    }
    // 去掉尾部多余的 "零"
    constexpr std::string_view kZero = "零";
    while (res.size() >= kZero.size() &&
           res.compare(res.size() - kZero.size(), kZero.size(), kZero) == 0) {
        res.erase(res.size() - kZero.size());
    }
    return res;
}

// 等价于 convert_ar_num_to_zh.lua 的 digits(number, alt_zero)
std::string convert_digits_to_zh(int n, bool alt_zero) {
    std::string s = std::to_string(n);
    std::string res;
    for (char c : s) {
        if (c == '0') res += (alt_zero ? "〇" : "零");
        else if (c >= '1' && c <= '9') res += kZhDigits[c - '0'];
    }
    return res;
}

std::tm to_local_tm(std::time_t t) {
    std::tm tm_val{};
#ifdef _WIN32
    localtime_s(&tm_val, &t);
#else
    localtime_r(&t, &tm_val);
#endif
    return tm_val;
}

void push_cand(std::vector<pipeline::Item> & out, size_t len, std::string text, bool after_first = false) {
    pipeline::Item it;
    it.cand.text = std::move(text);
    it.cand.start = 0;
    it.cand.end = len;
    it.cand.quality = 100.0;
    it.cand.after_first = after_first;
    it.origin = pipeline::Origin::Tool;
    out.push_back(std::move(it));
}

class DateTranslator final : public pipeline::Translator {
public:
    DateTranslator(std::string_view ns, std::function<std::time_t()> now_fn)
        : ns_(ns.empty() ? "date_translator" : ns), now_fn_(std::move(now_fn)) {}

    const char * name() const override { return "date_translator"; }

    void configure(pipeline::ToolHost & host) override {
        auto & cfg = host.session().config();
        enabled_ = logic::tools::on(cfg, logic::tools::kDate);
        kw_date_ = cfg.get_string(ns_ + "/date").value_or("rq");
        kw_time_ = cfg.get_string(ns_ + "/time").value_or("sj");
        kw_week_ = cfg.get_string(ns_ + "/week").value_or("xq");
        kw_datetime_ = cfg.get_string(ns_ + "/datetime").value_or("dt");
        kw_timestamp_ = cfg.get_string(ns_ + "/timestamp").value_or("ts");
        kw_datezh_ = cfg.get_string(ns_ + "/datezh").value_or("rqzh");
        kw_dateen_ = cfg.get_string(ns_ + "/dateen").value_or("rqen");
    }

    bool accepts(const pipeline::InputView & in) const override {
        std::string_view s = in.input;
        if (!enabled_ || s.empty()) return false;
        return s == kw_date_ || s == kw_time_ || s == kw_week_ || s == kw_datetime_ ||
               s == kw_timestamp_ || s == kw_datezh_ || s == kw_dateen_;
    }

    void translate(const pipeline::InputView & in, std::vector<pipeline::Item> & out) override {
        std::string_view s = in.input;
        if (!accepts(in)) return;
        std::time_t now = now_fn_ ? now_fn_() : std::time(nullptr);
        std::tm tm = to_local_tm(now);
        const int year = tm.tm_year + 1900;
        const int mon = tm.tm_mon + 1;
        const int mday = tm.tm_mday;
        const int hour = tm.tm_hour;
        const int min = tm.tm_min;
        const int sec = tm.tm_sec;
        const size_t len = s.size();
        // 两个字母的触发词（rq、sj、xq、dt、ts）也是“热情、手机、心情、地铁、同时”等常用词的简拼，不占首位。
        // 双拼用的 date、timestamp 等全词不会撞上，照常排在最前
        const bool yield = len <= 2;
        char buf[64];

        if (s == kw_date_) {
            std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", year, mon, mday);
            push_cand(out, len, buf, yield);
            std::snprintf(buf, sizeof(buf), "%04d/%02d/%02d", year, mon, mday);
            push_cand(out, len, buf, yield);
            std::snprintf(buf, sizeof(buf), "%04d.%02d.%02d", year, mon, mday);
            push_cand(out, len, buf, yield);
            std::snprintf(buf, sizeof(buf), "%04d%02d%02d", year, mon, mday);
            push_cand(out, len, buf, yield);
            std::snprintf(buf, sizeof(buf), "%04d年%d月%d日", year, mon, mday);
            push_cand(out, len, buf, yield);
        } else if (s == kw_time_) {
            const char * period = "凌晨";
            if (hour >= 5 && hour < 11) period = "早上";
            else if (hour >= 11 && hour < 13) period = "中午";
            else if (hour >= 13 && hour < 18) period = "下午";
            else if (hour >= 18 && hour < 24) period = "晚上";

            int h12 = hour % 12;
            if (h12 == 0) h12 = 12;
            const char * ampm = (hour < 12) ? "AM" : "PM";

            std::snprintf(buf, sizeof(buf), "%02d:%02d", hour, min);
            push_cand(out, len, buf, yield);
            std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d", hour, min, sec);
            push_cand(out, len, buf, yield);
            std::snprintf(buf, sizeof(buf), "%s %02d:%02d", period, h12, min);
            push_cand(out, len, buf, yield);
            std::snprintf(buf, sizeof(buf), "%02d:%02d %s", h12, min, ampm);
            push_cand(out, len, buf, yield);
        } else if (s == kw_week_) {
            const char * w = (tm.tm_wday >= 0 && tm.tm_wday < 7) ? kWeekCn[tm.tm_wday] : "日";
            push_cand(out, len, std::string("星期") + w, true);
            push_cand(out, len, std::string("礼拜") + w, true);
            push_cand(out, len, std::string("周") + w, true);
        } else if (s == kw_datetime_) {
            char tz[16] = {};
            std::strftime(tz, sizeof(tz), "%z", &tm);
            std::string iso_tz;
            std::string_view tz_sv(tz);
            if (tz_sv == "+0000" || tz_sv == "-0000") {
                iso_tz = "Z";
            } else if (tz_sv.size() == 5) {
                iso_tz = std::string(tz_sv.substr(0, 3)) + ":" + std::string(tz_sv.substr(3, 2));
            } else {
                iso_tz = std::string(tz_sv);
            }
            std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02d", year, mon, mday, hour, min, sec);
            push_cand(out, len, std::string(buf) + iso_tz, yield);
            std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d", year, mon, mday, hour, min, sec);
            push_cand(out, len, buf, yield);
            std::snprintf(buf, sizeof(buf), "%04d%02d%02d%02d%02d%02d", year, mon, mday, hour, min, sec);
            push_cand(out, len, buf, yield);
        } else if (s == kw_timestamp_) {
            push_cand(out, len, std::to_string(static_cast<long long>(now)), yield);
        } else if (s == kw_datezh_) {
            std::string y0 = convert_digits_to_zh(year, true);
            std::string yz = convert_digits_to_zh(year, false);
            std::string m = convert_ar_num_to_zh(mon);
            std::string d = convert_ar_num_to_zh(mday);
            push_cand(out, len, y0 + "年" + m + "月" + d + "日");
            push_cand(out, len, yz + "年" + m + "月" + d + "日");
            std::snprintf(buf, sizeof(buf), "%04d年%d月%d日", year, mon, mday);
            push_cand(out, len, buf);
        } else if (s == kw_dateen_) {
            const char * mname = (mon >= 1 && mon <= 12) ? kMonthLong[mon - 1] : "";
            std::snprintf(buf, sizeof(buf), "%d %s %04d", mday, mname, year);
            push_cand(out, len, buf);
            std::snprintf(buf, sizeof(buf), "%s %d, %04d", mname, mday, year);
            push_cand(out, len, buf);
        }
    }

private:
    std::string ns_;
    std::function<std::time_t()> now_fn_;
    bool enabled_ = true;
    std::string kw_date_ = "rq";
    std::string kw_time_ = "sj";
    std::string kw_week_ = "xq";
    std::string kw_datetime_ = "dt";
    std::string kw_timestamp_ = "ts";
    std::string kw_datezh_ = "rqzh";
    std::string kw_dateen_ = "rqen";
};

}  // namespace

std::unique_ptr<pipeline::Translator> make_date_translator(
    std::string_view ns, std::function<std::time_t()> now_fn) {
    return std::make_unique<DateTranslator>(ns, std::move(now_fn));
}

}  // namespace suzu::addons
