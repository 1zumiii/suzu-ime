#include "runtime/cursor_swap.h"

#include <algorithm>
#include <map>

#include "runtime/engine.h"

namespace suzu {

namespace {

constexpr int kLeftMax = 30;         // 左文最多这么多字
constexpr int kRightMax = 20;        // 右文最多这么多字（截到第一个非汉字为止）
constexpr size_t kOptionsMax = 8;    // 最多列这么多个
constexpr size_t kShowMin = 3;       // 至少列这么多个，分数再低也列
constexpr double kHideBelow = -8.0;  // 比原文的整句分低这么多就不列（与 Android 相同的暂定值）
constexpr double kInvalid = -1e11;   // 引擎对词表外字给的无效分在这以下

std::vector<std::string> split_chars(const std::string & s) {
    std::vector<std::string> out;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = (unsigned char)s[i];
        size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
        if (i + n > s.size()) n = s.size() - i;
        out.push_back(s.substr(i, n));
        i += n;
    }
    return out;
}

// 常用汉字（U+4E00～U+9FFF，UTF-8 三字节 E4 B8 80 ～ E9 BF BF）
bool is_han(const std::string & ch) {
    if (ch.size() != 3) return false;
    const unsigned char a = (unsigned char)ch[0], b = (unsigned char)ch[1];
    return (a > 0xE4 || (a == 0xE4 && b >= 0xB8)) && a <= 0xE9;
}

std::string join(const std::vector<std::string> & cs, int b, int e) {
    std::string out;
    for (int i = std::max(0, b); i < e && i < (int)cs.size(); i++) out += cs[i];
    return out;
}

struct Span {
    int start, end;
    std::string word;
    std::vector<std::string> cands;
};

// 候选在 res 里的分数；不在结果里或无效时返回 false
bool score_of(const ScoreResult & res, const std::string & c, double * out) {
    for (size_t i = 0; i < res.cands.size() && i < res.scores.size(); i++) {
        if (res.cands[i] == c) {
            if (res.scores[i] <= kInvalid) return false;
            *out = res.scores[i];
            return true;
        }
    }
    return false;
}

using SwapClock = std::chrono::steady_clock;

// 这次打分最多等多久：budget 与到 deadline 的剩余时间中小的那个；已经过期时返回 0
double capped(double budget, SwapClock::time_point deadline) {
    if (deadline == SwapClock::time_point::max()) return budget;
    const double left = std::chrono::duration<double, std::milli>(deadline - SwapClock::now()).count();
    return left > 0 ? std::min(budget, left) : 0;
}

// 原词与各候选的整句分（第 0 项为原词）；打不了分时返回 false。打不了分的单个候选记为负无穷
bool score_all(Engine & eng, const std::string & left, const std::string & right, const std::vector<std::string> & all,
               double budget, const std::function<bool()> & alive, SwapClock::time_point deadline,
               std::vector<double> * tot) {
    if (left.empty()) return false;
    const double b0 = capped(budget, deadline);
    if (b0 <= 0) return false;
    ScoreResult s0 = eng.score_quiet(left, all, b0);
    if (s0.status != ScoreStatus::Ok) return false;
    tot->assign(all.size(), -1e300);
    const std::string pad = right == "的" ? "了" : "的";
    for (size_t i = 0; i < all.size(); i++) {
        if (!alive()) return false;
        double a = 0;
        if (!score_of(s0, all[i], &a)) continue;
        double r = 0;
        if (!right.empty()) {
            const double b = capped(budget, deadline);
            if (b <= 0) return false;
            ScoreResult rs = eng.score_quiet(left + all[i], {right, pad}, b);
            if (rs.status != ScoreStatus::Ok || !score_of(rs, right, &r)) return false;
        }
        (*tot)[i] = a + r;
    }
    return (*tot)[0] > -1e299;
}

}  // namespace

std::vector<SwapOption> cursor_swap_offer(Engine & eng, const std::string & text, int cur, double budget,
                                          const std::function<bool()> & alive, SwapClock::time_point deadline) {
    const std::vector<std::string> cs = split_chars(text);
    const int n = (int)cs.size();
    if (cur < 0 || cur > n) return {};

    // 光标处开始和跨过光标的各段：{ 起点, 终点, 最多几个同音词 }。长度越大同音词越少、也越不常要改。
    // 光标前的词不试（句末接着打字时不该弹出来）
    static const int kSpans[][3] = {{0, 1, 6}, {0, 2, 6}, {-1, 1, 6}, {0, 3, 3}, {-1, 2, 3}, {-2, 1, 3}, {0, 4, 3}};
    std::vector<Span> spans;
    for (const auto & sp : kSpans) {
        const int s = cur + sp[0], e = cur + sp[1];
        if (s < 0 || e > n || e <= s) continue;
        bool han = true;
        for (int i = s; i < e && han; i++) han = is_han(cs[i]);
        if (!han) continue;
        std::string word = join(cs, s, e);
        std::vector<std::string> h = eng.homophones(word, (size_t)sp[2]);
        if (!h.empty()) spans.push_back({s, e, std::move(word), std::move(h)});
    }
    if (spans.empty() || !alive()) return {};

    struct Opt {
        SwapOption o;
        std::string result;   // 替换后的整段文字
    };
    std::vector<Opt> opts;
    bool scored = true;
    std::vector<bool> per_span_ok;
    for (const Span & sp : spans) {
        if (!alive()) return {};
        const std::string left = join(cs, sp.start - kLeftMax, sp.start);
        int re = sp.end;
        while (re < n && re < sp.end + kRightMax && is_han(cs[re])) re++;
        const std::string right = join(cs, sp.end, re);
        std::vector<std::string> all = {sp.word};
        all.insert(all.end(), sp.cands.begin(), sp.cands.end());
        std::vector<double> tot;
        const bool ok = score_all(eng, left, right, all, budget, alive, deadline, &tot);
        if (!ok) scored = false;
        per_span_ok.push_back(ok);
        for (size_t i = 1; i < all.size(); i++) {
            Opt x;
            x.o.text = all[i];
            x.o.start = sp.start;
            x.o.end = sp.end;
            x.o.scored = ok && tot[i] > -1e299;
            x.o.margin = x.o.scored ? tot[i] - tot[0] : 0;
            if (ok && !x.o.scored) continue;   // 词表外的候选：不列
            x.result = join(cs, 0, sp.start) + all[i] + join(cs, sp.end, n);
            opts.push_back(std::move(x));
        }
    }
    if (!alive()) return {};
    // 有的段打不了分（多是左文太短）而别的段能打：只留能打分的段，按分数比较
    if (!scored && std::find(per_span_ok.begin(), per_span_ok.end(), true) != per_span_ok.end()) {
        opts.erase(std::remove_if(opts.begin(), opts.end(), [](const Opt & x) { return !x.o.scored; }), opts.end());
        scored = true;
    }

    // 替换后整段文字相同的（如“天气→天起”和“气→起”）只留替换范围小的
    std::vector<Opt> uniq;
    for (Opt & x : opts) {
        auto it = std::find_if(uniq.begin(), uniq.end(), [&](const Opt & u) { return u.result == x.result; });
        if (it == uniq.end()) uniq.push_back(std::move(x));
        else if (x.o.end - x.o.start < it->o.end - it->o.start) *it = std::move(x);
    }
    // 有一段打不了分时不比较分数，按查到的顺序列
    if (scored) {
        std::stable_sort(uniq.begin(), uniq.end(), [](const Opt & a, const Opt & b) { return a.o.margin > b.o.margin; });
    }
    std::vector<SwapOption> out;
    for (size_t i = 0; i < uniq.size() && out.size() < kOptionsMax; i++) {
        if (scored && i >= kShowMin && uniq[i].o.margin < kHideBelow) break;
        SwapOption o = uniq[i].o;
        if (!scored) o.scored = false;
        out.push_back(std::move(o));
    }
    return out;
}

}  // namespace suzu
