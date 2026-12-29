// 移植自 rime-ice lua/calc_translator.lua（GPL-3.0）
#include "addons/calc_translator.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include "logic/input_tools.h"

namespace suzu::addons {
namespace {

constexpr double kPi = 3.14159265358979323846;

struct CalcResult {
    bool ok = false;
    bool is_str = false;
    double num = 0.0;
    std::string str;
};

// 安全递归下降表达式求值器
class ExprParser {
public:
    explicit ExprParser(std::string_view src) : s_(src) {}

    CalcResult eval() {
        CalcResult r = parse_add();
        skip_ws();
        if (!r.ok || pos_ != s_.size()) return {};
        return r;
    }

private:
    void skip_ws() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t')) ++pos_;
    }

    char peek() {
        skip_ws();
        return pos_ < s_.size() ? s_[pos_] : '\0';
    }

    CalcResult parse_add() {
        CalcResult lhs = parse_mul();
        if (!lhs.ok) return {};
        while (true) {
            char c = peek();
            if (c != '+' && c != '-') break;
            if (lhs.is_str) return {};
            ++pos_;
            CalcResult rhs = parse_mul();
            if (!rhs.ok || rhs.is_str) return {};
            lhs.num = (c == '+') ? (lhs.num + rhs.num) : (lhs.num - rhs.num);
        }
        return lhs;
    }

    CalcResult parse_mul() {
        CalcResult lhs = parse_unary();
        if (!lhs.ok) return {};
        while (true) {
            char c = peek();
            if (c != '*' && c != '/' && c != '%') break;
            // 后缀百分号已在 parse_postfix 处理；此处 '%' 作为二元取模
            if (lhs.is_str) return {};
            ++pos_;
            CalcResult rhs = parse_unary();
            if (!rhs.ok || rhs.is_str) return {};
            if (c == '*') {
                lhs.num *= rhs.num;
            } else if (c == '/') {
                if (rhs.num == 0.0) return {};  // 除零返回解析失败，避免无意义 inf/nan
                lhs.num /= rhs.num;
            } else {
                if (rhs.num == 0.0) return {};
                lhs.num = lhs.num - std::floor(lhs.num / rhs.num) * rhs.num;
            }
        }
        return lhs;
    }

    CalcResult parse_unary() {
        char c = peek();
        if (c == '+') {
            ++pos_;
            return parse_unary();
        }
        if (c == '-') {
            ++pos_;
            CalcResult r = parse_unary();
            if (!r.ok || r.is_str) return {};
            r.num = -r.num;
            return r;
        }
        return parse_pow();
    }

    CalcResult parse_pow() {
        CalcResult base = parse_postfix();
        if (!base.ok) return {};
        if (peek() == '^') {
            if (base.is_str) return {};
            ++pos_;
            CalcResult exp = parse_unary();  // 右结合，支持 2^-3
            if (!exp.ok || exp.is_str) return {};
            base.num = std::pow(base.num, exp.num);
        }
        return base;
    }

    CalcResult parse_postfix() {
        CalcResult v = parse_primary();
        if (!v.ok) return {};
        while (true) {
            skip_ws();
            if (pos_ < s_.size() && s_[pos_] == '!') {
                if (v.is_str) return {};
                ++pos_;
                double f = factorial(v.num);
                if (std::isnan(f)) return {};
                v.num = f;
            } else if (pos_ < s_.size() && s_[pos_] == '%') {
                // 若 '%' 后面不是数字/小数点/字母/'('，视为百分号 /100；否则留作二元取模
                size_t nxt = pos_ + 1;
                while (nxt < s_.size() && (s_[nxt] == ' ' || s_[nxt] == '\t')) ++nxt;
                bool is_mod_rhs = false;
                if (nxt < s_.size()) {
                    char nc = s_[nxt];
                    if ((nc >= '0' && nc <= '9') || nc == '.' || nc == '(' ||
                        (nc >= 'a' && nc <= 'z') || (nc >= 'A' && nc <= 'Z')) {
                        is_mod_rhs = true;
                    }
                }
                if (!is_mod_rhs) {
                    if (v.is_str) return {};
                    ++pos_;
                    v.num /= 100.0;
                } else {
                    break;
                }
            } else {
                break;
            }
        }
        return v;
    }

    CalcResult parse_primary() {
        char c = peek();
        if (c == '(') {
            ++pos_;
            CalcResult r = parse_add();
            if (!r.ok || peek() != ')') return {};
            ++pos_;
            return r;
        }
        if ((c >= '0' && c <= '9') || c == '.') {
            const char * start = s_.data() + pos_;
            char * end_ptr = nullptr;
            // 确保以 null 结尾的小片段解析
            std::string tmp(s_.substr(pos_, std::min<size_t>(64, s_.size() - pos_)));
            double val = std::strtod(tmp.c_str(), &end_ptr);
            if (end_ptr == tmp.c_str()) return {};
            pos_ += static_cast<size_t>(end_ptr - tmp.c_str());
            (void)start;
            return {true, false, val, {}};
        }
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_') {
            size_t start = pos_;
            while (pos_ < s_.size() &&
                   ((s_[pos_] >= 'a' && s_[pos_] <= 'z') || (s_[pos_] >= 'A' && s_[pos_] <= 'Z') ||
                    (s_[pos_] >= '0' && s_[pos_] <= '9') || s_[pos_] == '_')) {
                ++pos_;
            }
            std::string_view ident = s_.substr(start, pos_ - start);
            if (peek() == '(') {
                ++pos_;
                std::vector<double> args;
                if (peek() != ')') {
                    while (true) {
                        CalcResult a = parse_add();
                        if (!a.ok || a.is_str) return {};
                        args.push_back(a.num);
                        if (peek() == ',') {
                            ++pos_;
                            continue;
                        }
                        break;
                    }
                }
                if (peek() != ')') return {};
                ++pos_;
                return call_func(ident, args);
            }
            if (ident == "pi") return {true, false, kPi, {}};
            if (ident == "e") return {true, false, std::exp(1.0), {}};
            return {};
        }
        return {};
    }

    static double factorial(double x) {
        if (x < 0.0 || x > 170.0 || std::floor(x) != x) return std::nan("");
        double res = 1.0;
        int n = static_cast<int>(x);
        for (int i = 2; i <= n; ++i) res *= i;
        return res;
    }

    static CalcResult call_func(std::string_view fn, const std::vector<double> & a) {
        auto ok1 = [&](double v) -> CalcResult {
            if (std::isnan(v) || std::isinf(v)) return {};
            return {true, false, v, {}};
        };
        if (fn == "sin" && a.size() == 1) return ok1(std::sin(a[0]));
        if (fn == "sinh" && a.size() == 1) return ok1(std::sinh(a[0]));
        if (fn == "asin" && a.size() == 1) return ok1(std::asin(a[0]));
        if (fn == "cos" && a.size() == 1) return ok1(std::cos(a[0]));
        if (fn == "cosh" && a.size() == 1) return ok1(std::cosh(a[0]));
        if (fn == "acos" && a.size() == 1) return ok1(std::acos(a[0]));
        if (fn == "tan" && a.size() == 1) return ok1(std::tan(a[0]));
        if (fn == "tanh" && a.size() == 1) return ok1(std::tanh(a[0]));
        if (fn == "atan" && a.size() == 1) return ok1(std::atan(a[0]));
        if (fn == "atan2" && a.size() == 2) return ok1(std::atan2(a[0], a[1]));
        if (fn == "deg" && a.size() == 1) return ok1(a[0] * 180.0 / kPi);
        if (fn == "rad" && a.size() == 1) return ok1(a[0] * kPi / 180.0);
        if (fn == "exp" && a.size() == 1) return ok1(std::exp(a[0]));
        if (fn == "sqrt" && a.size() == 1) return a[0] >= 0.0 ? ok1(std::sqrt(a[0])) : CalcResult{};
        if (fn == "ldexp" && a.size() == 2) return ok1(std::ldexp(a[0], static_cast<int>(a[1])));
        if (fn == "frexp" && a.size() == 1) {
            int e = 0;
            double m = std::frexp(a[0], &e);
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%.14g * 2^%d", m, e);
            return {true, true, 0.0, buf};
        }
        if (fn == "log" && a.size() == 2) {
            if (a[0] <= 0.0 || a[1] <= 0.0 || a[0] == 1.0) return {};
            return ok1(std::log(a[1]) / std::log(a[0]));
        }
        if (fn == "loge" && a.size() == 1) return a[0] > 0.0 ? ok1(std::log(a[0])) : CalcResult{};
        if (fn == "log10" && a.size() == 1) return a[0] > 0.0 ? ok1(std::log10(a[0])) : CalcResult{};
        if (fn == "fact" && a.size() == 1) return ok1(factorial(a[0]));
        if (fn == "avg" && !a.empty()) {
            double s = 0.0;
            for (double v : a) s += v;
            return ok1(s / static_cast<double>(a.size()));
        }
        if (fn == "var" && !a.empty()) {
            double s = 0.0;
            for (double v : a) s += v;
            double mean = s / static_cast<double>(a.size());
            double sq = 0.0;
            for (double v : a) sq += (v - mean) * (v - mean);
            return ok1(sq / static_cast<double>(a.size()));
        }
        if (fn == "rdm" || fn == "random") {
            static thread_local std::mt19937_64 rng(std::random_device{}());
            if (a.empty()) {
                std::uniform_real_distribution<double> d(0.0, 1.0);
                return ok1(d(rng));
            }
            if (a.size() == 1 && a[0] >= 1.0) {
                std::uniform_int_distribution<long long> d(1, static_cast<long long>(a[0]));
                return ok1(static_cast<double>(d(rng)));
            }
            if (a.size() == 2 && a[0] <= a[1]) {
                std::uniform_int_distribution<long long> d(static_cast<long long>(a[0]), static_cast<long long>(a[1]));
                return ok1(static_cast<double>(d(rng)));
            }
        }
        return {};
    }

    std::string_view s_;
    size_t pos_ = 0;
};

std::string format_number(double v) {
    if (std::fabs(v) == 0.0) v = 0.0;  // 避免 -0
    char buf[64];
    if (std::floor(v) == v && std::fabs(v) < 1e15) {
        std::snprintf(buf, sizeof(buf), "%.0f", v);
    } else {
        std::snprintf(buf, sizeof(buf), "%.14g", v);
    }
    return buf;
}

class CalcTranslator final : public pipeline::Translator {
public:
    const char * name() const override { return "calc_translator"; }

    void configure(pipeline::ToolHost & host) override {
        auto & cfg = host.session().config();
        prefix_ = logic::tools::on(cfg, logic::tools::kCalculator) ? cfg.get_string("calculator/prefix").value_or("cC") : std::string();
        show_prefix_ = cfg.get_bool("calculator/show_prefix").value_or(false);
    }

    bool accepts(const pipeline::InputView & in) const override {
        return !prefix_.empty() && in.input.size() > prefix_.size() &&
               in.input.compare(0, prefix_.size(), prefix_) == 0;
    }

    void translate(const pipeline::InputView & in, std::vector<pipeline::Item> & out) override {
        if (!accepts(in)) return;
        std::string_view s = in.input;
        std::string_view express = s.substr(prefix_.size());
        if (express.empty()) return;

        auto push = [&](std::string text, std::string comment) {
            pipeline::Item it;
            it.cand.type = "calc";
            it.cand.start = 0;
            it.cand.end = s.size();
            it.cand.text = std::move(text);
            it.cand.comment = std::move(comment);
            it.cand.quality = 99999.0;
            if (!show_prefix_) it.cand.preedit.assign(express);
            it.origin = pipeline::Origin::Tool;
            out.push_back(std::move(it));
        };

        ExprParser parser(express);
        CalcResult r = parser.eval();
        if (r.ok && (r.is_str || (!std::isnan(r.num) && !std::isinf(r.num)))) {
            std::string res_str = r.is_str ? r.str : format_number(r.num);
            push(res_str, "");
            push(std::string(express) + "=" + res_str, "");
        } else {
            push(std::string(express), "解析失败");
            push(std::string(express), "入参");
        }
    }

private:
    std::string prefix_ = "cC";
    bool show_prefix_ = false;
};

}  // namespace

std::unique_ptr<pipeline::Translator> make_calc_translator() {
    return std::make_unique<CalcTranslator>();
}

}  // namespace suzu::addons
