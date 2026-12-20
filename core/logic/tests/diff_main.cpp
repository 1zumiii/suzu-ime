// 差分对照：读 data/logic_cases.txt.gz（迁移前 Lua 参考实现的输出，已冻结），用 C++ 重算并逐条比较。
// 用法：suzu_logic_diff < cases.txt
#include <cmath>
#include <cstdio>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "logic/context_text.h"
#include "logic/json.h"
#include "logic/rank_unified.h"

using namespace suzu::logic;

namespace {
std::vector<std::string> split(const std::string & s, char d) {
    std::vector<std::string> o;
    std::string cur;
    std::istringstream in(s);
    while (std::getline(in, cur, d)) o.push_back(cur);
    if (!s.empty() && s.back() == d) o.push_back("");
    return o;
}
std::string unhex(const std::string & h) {
    std::string o;
    for (size_t i = 0; i + 1 < h.size(); i += 2) o += static_cast<char>(std::stoi(h.substr(i, 2), nullptr, 16));
    return o;
}
std::string hex(const std::string & s) {
    std::string o;
    char b[4];
    for (unsigned char c : s) { std::snprintf(b, sizeof b, "%02x", c); o += b; }
    return o;
}
std::string g9(double x) {
    if (std::isinf(x) && x < 0) return "-inf";
    char b[64];
    std::snprintf(b, sizeof b, "%.9g", x);
    return b;
}
std::string g17(double x) {
    char b[64];
    std::snprintf(b, sizeof b, "%.17g", x);
    return b;
}
}  // namespace

int main() {
    std::string line;
    int n = 0, bad = 0;
    while (std::getline(std::cin, line)) {
        auto f = split(line, '\t');
        if (f.empty()) continue;
        n++;
        std::string got, want;
        if (f[0] == "R") {
            UnifiedParams p;
            p.alpha = std::stod(f[1]); p.top_gate = std::stod(f[2]); p.stick = std::stod(f[3]); p.beta = std::stod(f[4]);
            const int ctx = std::stoi(f[5]), inlen = std::stoi(f[6]), cc = std::stoi(f[7]);
            const bool use = f[8] == "1";
            std::vector<Feat> feats;
            for (auto & part : split(f[9], ';')) {
                auto x = split(part, ',');
                Feat ft;
                ft.r = std::stoi(x[0]);
                if (x[1] != "nil") ft.s = std::stod(x[1]);
                ft.wd = x[2] == "1";
                if (x[3] != "nil") ft.dw = std::stod(x[3]);
                ft.fq = std::stod(x[4]); ft.pr = std::stod(x[5]); ft.ch = std::stod(x[6]);
                ft.rec = std::stod(x[7]); ft.fz = x[8] == "1"; ft.stk = x[9] == "1";
                ft.id = ft.r;
                feats.push_back(ft);
            }
            const double lam = unified_lam(p, ctx, inlen, use, cc);
            auto o = unified_order(feats, p, lam);
            auto sorted = o.idx;
            const int base = unified_order(feats, p, 0).idx[0];
            unified_gate_top(sorted, base, feats, p, lam, unified_gate_for(p, ctx, cc));
            std::string ids, tt;
            for (size_t i = 0; i < sorted.size(); i++) ids += (i ? "," : "") + std::to_string(feats[sorted[i]].id);
            for (size_t i = 0; i < o.total.size(); i++) tt += (i ? "," : "") + g9(o.total[i]);
            got = g17(lam) + "\t" + ids + "\t" + tt;
            want = f[10] + "\t" + f[11] + "\t" + f[12];
        } else if (f[0] == "C") {
            got = hex(clean_context(unhex(f[1]), 80));   // 冻结的 Lua 参考只看末尾 81 个字符
            want = f.size() > 2 ? f[2] : "";
        } else if (f[0] == "J") {
            JValue v = JValue::object();
            const std::string s = unhex(f[1]);
            v.set("s", JValue::str(s));
            v.set("x", JValue::number(std::stod(f[2])));
            v.set("i", JValue::integer(std::stoll(f[3])));
            JValue a = JValue::array();
            a.push(JValue::str(s));
            a.push(JValue::integer(std::stoll(f[3])));
            v.set("a", a);
            got = hex(v.encode());
            want = f[4];
        } else {
            continue;
        }
        if (got != want) {
            if (bad < 10) std::fprintf(stderr, "不一致：%s\n  C++ %s\n  Lua %s\n", line.substr(0, 300).c_str(), got.c_str(), want.c_str());
            bad++;
        }
    }
    std::printf("差分 %d 条，不一致 %d 条\n", n, bad);
    return bad == 0 && n > 0 ? 0 : 1;
}
