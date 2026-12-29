// 移植自 rime-ice lua/lunar.lua（GPL-3.0）
#include "addons/lunar_translator.h"

#include <cstdio>
#include <ctime>
#include <string>
#include <string_view>
#include <vector>

#include "logic/input_tools.h"

namespace suzu::addons {
namespace {

enum class LunarField : uint8_t {
    Literal,
    GanZhiYear,  // 干支年
    Month,       // 农历月
    Day,         // 农历日
    Weekday,     // 星期
    Zodiac,      // 生肖
    SolarTerm,   // 节气
    CommonMonth, // 俗称农历月
    ShortDay,    // 简记农历日
};

struct TemplatePart {
    LunarField field = LunarField::Literal;
    std::string text;
};

std::tm to_local_tm(std::time_t t) {
    std::tm tm_val{};
#ifdef _WIN32
    localtime_s(&tm_val, &t);
#else
    localtime_r(&t, &tm_val);
#endif
    return tm_val;
}

std::string replace_all(std::string s, std::string_view from, std::string_view to) {
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

class LunarTranslator final : public pipeline::Translator {
public:
    LunarTranslator(std::string_view ns, std::function<std::time_t()> now_fn)
        : ns_(ns.empty() ? "lunar" : ns), now_fn_(std::move(now_fn)) {}

    const char * name() const override { return "lunar"; }

    void configure(pipeline::ToolHost & host) override {
        session_ = &host.session();
        auto & cfg = session_->config();
        call_prefix_ = cfg.get_string(ns_).value_or("lunar");
        std::string g2l = cfg.get_string("recognizer/patterns/gregorian_to_lunar").value_or("^N[0-9]{1,8}");
        g2l_prefix_ = (g2l.size() >= 2) ? g2l[1] : 'N';
        std::string tpl = cfg.get_string(ns_ + "_template").value_or("{干支年}{生肖}年{俗称农历月}{农历日}");
        parse_template(tpl);
        today_on_ = logic::tools::on(cfg, logic::tools::kLunar);
        convert_on_ = logic::tools::on(cfg, logic::tools::kToLunar);
    }

    bool accepts(const pipeline::InputView & in) const override {
        std::string_view s = in.input;
        if (s.empty()) return false;
        if (!call_prefix_.empty() && s == call_prefix_) return today_on_;
        if (convert_on_ && s.size() >= 2 && s.size() <= 9 && s[0] == g2l_prefix_) {
            for (size_t i = 1; i < s.size(); ++i) {
                if (s[i] < '0' || s[i] > '9') return false;
            }
            return true;
        }
        return false;
    }

    void translate(const pipeline::InputView & in, std::vector<pipeline::Item> & out) override {
        if (!accepts(in) || !session_) return;
        std::string_view s = in.input;
        std::string date;

        auto push = [&](std::string text, std::string comment, double quality = 0.0) {
            pipeline::Item it;
            it.cand.type = "lunar";
            it.cand.start = 0;
            it.cand.end = s.size();
            it.cand.text = std::move(text);
            it.cand.comment = std::move(comment);
            it.cand.quality = quality;
            it.cand.after_first = s == call_prefix_;   // 默认的 nl 也是“能力、努力”等常用词的简拼，不占首位
            it.origin = pipeline::Origin::Tool;
            out.push_back(std::move(it));
        };

        if (s == call_prefix_) {
            std::time_t now = now_fn_ ? now_fn_() : std::time(nullptr);
            std::tm tm = to_local_tm(now);
            char buf[16];
            std::snprintf(buf, sizeof(buf), "%04d%02d%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
            date = buf;
        } else {
            date.assign(s.substr(1));
            if (date.size() < 8) {
                push("输入完整的日期", "YYYYMMDD");
                return;
            }
        }

        int year = std::stoi(date.substr(0, 4));
        if (year > 2100 || year < 1900) {
            push("错误", "仅支持1900-2100之间的日期");
            return;
        }

        auto info = session_->reverse_lookup("lua/lunar.db", date);
        if (!info || info->empty()) {
            push("错误", "未找到对应的农历信息");
            return;
        }

        // 拆解 "干支年-农历月-农历日-星期-生肖[-节气]"
        std::string parts[6];
        size_t idx = 0, pos = 0;
        const std::string & raw = *info;
        while (pos < raw.size() && idx < 6) {
            size_t dash = raw.find('-', pos);
            if (dash == std::string::npos) {
                parts[idx++] = raw.substr(pos);
                break;
            }
            parts[idx++] = raw.substr(pos, dash - pos);
            pos = dash + 1;
        }

        std::string common_month = replace_all(parts[1], "十二月", "腊月");
        std::string short_day = parts[2];
        // ^二十([一二三四五六七八九])$ -> 廿$1
        constexpr std::string_view kErShi = "二十";
        if (short_day.size() == kErShi.size() + 3 &&
            short_day.compare(0, kErShi.size(), kErShi) == 0) {
            std::string_view tail(short_day.data() + kErShi.size(), 3);
            if (tail == "一" || tail == "二" || tail == "三" || tail == "四" || tail == "五" ||
                tail == "六" || tail == "七" || tail == "八" || tail == "九") {
                short_day = std::string("廿") + std::string(tail);
            }
        }

        std::string text;
        for (const auto & tp : template_parts_) {
            switch (tp.field) {
                case LunarField::Literal: text += tp.text; break;
                case LunarField::GanZhiYear: text += parts[0]; break;
                case LunarField::Month: text += parts[1]; break;
                case LunarField::Day: text += parts[2]; break;
                case LunarField::Weekday: text += parts[3]; break;
                case LunarField::Zodiac: text += parts[4]; break;
                case LunarField::SolarTerm: text += parts[5]; break;
                case LunarField::CommonMonth: text += common_month; break;
                case LunarField::ShortDay: text += short_day; break;
            }
        }
        std::string comment = parts[3];
        if (!parts[5].empty()) {
            comment += " ";
            comment += parts[5];
        }
        push(std::move(text), std::move(comment), 99999.0);
    }

private:
    void parse_template(std::string_view tpl) {
        template_parts_.clear();
        size_t pos = 0;
        while (pos < tpl.size()) {
            size_t lb = tpl.find('{', pos);
            if (lb == std::string_view::npos) {
                template_parts_.push_back({LunarField::Literal, std::string(tpl.substr(pos))});
                break;
            }
            if (lb > pos) {
                template_parts_.push_back({LunarField::Literal, std::string(tpl.substr(pos, lb - pos))});
            }
            size_t rb = tpl.find('}', lb + 1);
            if (rb == std::string_view::npos) {
                template_parts_.push_back({LunarField::Literal, std::string(tpl.substr(lb))});
                break;
            }
            std::string_view name = tpl.substr(lb + 1, rb - lb - 1);
            if (name == "干支年") template_parts_.push_back({LunarField::GanZhiYear, {}});
            else if (name == "农历月") template_parts_.push_back({LunarField::Month, {}});
            else if (name == "农历日") template_parts_.push_back({LunarField::Day, {}});
            else if (name == "星期") template_parts_.push_back({LunarField::Weekday, {}});
            else if (name == "生肖") template_parts_.push_back({LunarField::Zodiac, {}});
            else if (name == "节气") template_parts_.push_back({LunarField::SolarTerm, {}});
            else if (name == "俗称农历月") template_parts_.push_back({LunarField::CommonMonth, {}});
            else if (name == "简记农历日") template_parts_.push_back({LunarField::ShortDay, {}});
            pos = rb + 1;
        }
    }

    std::string ns_;
    std::function<std::time_t()> now_fn_;
    logic::SessionHost * session_ = nullptr;
    std::string call_prefix_ = "lunar";
    char g2l_prefix_ = 'N';
    bool today_on_ = true, convert_on_ = true;
    std::vector<TemplatePart> template_parts_;
};

}  // namespace

std::unique_ptr<pipeline::Translator> make_lunar_translator(
    std::string_view ns, std::function<std::time_t()> now_fn) {
    return std::make_unique<LunarTranslator>(ns, std::move(now_fn));
}

}  // namespace suzu::addons
