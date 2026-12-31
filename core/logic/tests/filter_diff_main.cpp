// 过滤器差分：读 data/filter_cases.txt.gz（迁移前 Lua 参考实现的输出，已冻结），用 C++ 过滤器与假后端重放每一步，逐条比较输出与回放数据。
// 用法：suzu_filter_diff < cases.txt
#include <cstdio>
#include <iostream>
#include <sstream>

#include "fakes.h"
#include "logic/rerank_filter.h"

using namespace suzu::logic;

namespace {
std::vector<std::string> split(const std::string & s, char d) {
    std::vector<std::string> o;
    if (s.empty()) return o;
    size_t st = 0;
    for (;;) {
        size_t p = s.find(d, st);
        o.push_back(s.substr(st, p == std::string::npos ? std::string::npos : p - st));
        if (p == std::string::npos) break;
        st = p + 1;
    }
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
Cand parse_cand(const std::string & s) {
    auto f = split(s, ',');
    Cand c;
    c.text = unhex(f[0]);
    c.start = std::stoul(f[1]);
    c.end = std::stoul(f[2]);
    c.type = f[3];
    c.comment = f.size() > 4 ? unhex(f[4]) : "";
    c.preedit = f.size() > 5 ? unhex(f[5]) : "";
    return c;
}
std::string cand_line(const Cand & c) {
    return hex(c.text) + "," + std::to_string(c.start) + "," + std::to_string(c.end) + "," + c.type + "," +
           hex(c.comment) + "," + hex(c.preedit);
}
std::optional<double> hscore(const std::string & text) {
    long long h = 7;
    for (unsigned char c : text) h = (h * 31 + c) % 1000003;
    if (h % 23 == 0) return std::nullopt;
    return -static_cast<double>(h % 1000) / 100 - 0.5;
}

// 有意差异（029fe5a）：混输没有纯拼音基线分、又有覆盖整串的纯中文候选时，C++ 不再把混输候选置顶，改排第 2。
// 冻结数据来自迁移前的 Lua 参考实现，保留旧行为，所以这类步骤只核对“Lua 的首位与第 2 位对调、其余相同”
bool intended_mixed_demote(const std::string & cpp, const std::string & lua, const std::optional<MixedOutcome> & mix) {
    if (!mix || mix->plain) return false;
    const auto c = split(cpp, ';'), l = split(lua, ';');
    if (c.size() != l.size() || c.size() < 2 || c[0] != l[1] || c[1] != l[0]) return false;
    for (size_t i = 2; i < c.size(); i++)
        if (c[i] != l[i]) return false;
    const auto f0 = split(l[0], ','), f1 = split(l[1], ',');
    if (f0.size() < 3 || f1.size() < 3 || f0[1] != f1[1] || f0[2] != f1[2]) return false;   // 两者覆盖同一段输入
    auto has_alpha = [](const std::string & t) {
        for (unsigned char ch : t)
            if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')) return true;
        return false;
    };
    return has_alpha(unhex(f0[0])) && !has_alpha(unhex(f1[0]));
}
}  // namespace

int main() {
    t::FakeHost host;
    host.ud = "/nonexistent/suzu-filter-diff";
    host.cfg.v["translator/dictionary"] = "suzu";
    // 旧 Lua 版没有新基线，门槛也是旧值，对拍时按旧行为配置
    host.cfg.v["llm_rerank/mixed_lower_base"] = "false";
    host.cfg.v["llm_rerank/mixed_lower_show"] = "5";
    host.cfg.v["llm_rerank/mixed_lower_first"] = "10.5";
    host.cfg.v["llm_rerank/sentence_keep"] = "0";   // 旧版不分字数的整句上限不存在
    t::FakeBackend ai;
    // 有意差异：缺字的候选（-1e12）现在留在原位，参考实现一律排到末尾。这里换成别的无效分，恢复旧规则，
    // 其余行为仍逐字比较；新规则由 test_latin_word.cpp 覆盖
    ai.score_of = [](const std::string & text) { return std::optional<double>(hscore(text).value_or(-1e11)); };
    auto st = std::make_unique<SessionState>();
    std::string line;
    int n = 0, bad = 0, scen = 0, intended = 0, stitched = 0, spliced = -1;
    while (std::getline(std::cin, line)) {
        auto f = split(line, '\t');
        if (f.empty()) continue;
        if (f[0] == "R") {
            for (auto & kv : split(f[1], ';')) {
                auto p = split(kv, '=');
                host.reverse[unhex(p[0])] = unhex(p[1]);
            }
            continue;
        }
        if (f[0] == "B") {
            scen = std::stoi(f[1]);
            st = std::make_unique<SessionState>();
            shared().filter_cache.reset();
            shared().cand_cap.reset();
            continue;
        }
        if (f[0] != "K") continue;
        n++;
        host.in = unhex(f[1]);
        const std::string ctx = unhex(f[2]);
        st->history = {ctx};
        host.opts.clear();
        host.opts["ai_rerank"] = f[3] == "1";
        std::vector<Cand> cands;
        for (auto & c : split(f[5], ';')) cands.push_back(parse_cand(c));
        for (size_t i = 0; i < cands.size(); i++) cands[i].src = static_cast<int>(i);
        ai.fail_why = f[6] == "-" ? "" : f[6];
        ai.gen.reset();
        if (f[7] != "-") {
            ai.gen = std::vector<GenWord>{};
            for (auto & x : split(f[7], ';')) {
                auto p = split(x, ',');
                ai.gen->push_back({unhex(p[0]), std::stod(p[1]), std::stoi(p[2])});
            }
        }
        ai.lat.reset();
        if (f[8] != "-") {
            ai.lat = std::vector<PathScore>{};
            for (auto & x : split(f[8], ';')) {
                auto p = split(x, ',');
                ai.lat->push_back({unhex(p[0]), std::stod(p[1])});
            }
        }
        host.tails.clear();
        {
            const size_t eq = f[9].find('=');
            const std::string rest = unhex(f[9].substr(0, eq));
            std::vector<Cand> l;
            for (auto & c : split(f[9].substr(eq + 1), '|')) l.push_back(parse_cand(c));
            host.tails[rest] = l;
        }
        st->rank_hints = RankHints{};
        if (f[10] != "-") {
            st->rank_hints.valid = true;
            st->rank_hints.input = host.in;
            for (auto & x : split(f[10], ';')) {
                auto p = split(x, ',');
                st->rank_hints.ro[unhex(p[0])] = std::stoi(p[1]);
                if (p[2] == "1") st->rank_hints.rec[unhex(p[0])] = 1;
            }
        }
        shared().select_stats_on = f[11] == "1";
        ai.sg = f[12] == "1";
        ai.mix.reset();
        if (f[13] != "-") {
            const size_t bar = f[13].find('|');
            MixedOutcome m;
            m.ok = true;
            for (auto & x : split(f[13].substr(0, bar), ';')) {
                auto p = split(x, ',');
                m.paths.push_back({unhex(p[0]), std::stod(p[1])});
            }
            const std::string pl = f[13].substr(bar + 1);
            if (pl != "nil") m.plain = std::stod(pl);
            ai.mix = m;
        }
        f.erase(f.begin() + 12, f.begin() + 14);

        // 有意差异：前缀稳定性现在只沿用模型参与选出的首选（stick_anchor.h），参考实现一律沿用。
        // 这里把上一键都标成模型选出的，恢复旧规则，其余行为仍逐字比较；新规则由 test_stick_anchor.cpp 覆盖
        if (st->rerank) {
            if (st->rerank->top) st->rerank->top->by_model = true;
            if (st->rerank->prev) st->rerank->prev->by_model = true;
        }
        RerankFilter filter(host, *st, &ai);
        size_t k = 0;
        auto head = filter.begin([&]() -> std::optional<Cand> {
            if (k >= cands.size()) return std::nullopt;
            return cands[k++];
        });
        std::vector<std::string> outl;
        for (auto & c : head) outl.push_back(cand_line(c));
        while (k < cands.size()) {
            const Cand & c = cands[k++];
            if (filter.keep_tail(c)) outl.push_back(cand_line(c));
        }
        std::string got_out;
        for (size_t i = 0; i < outl.size(); i++) got_out += (i ? ";" : "") + outl[i];
        const auto & info = st->select_info;
        // 冻结的 Lua 参考早于 ime-224 的 qa（Rime quality 系数）与 ime-228 的 cv、cw（回放记录格式版本、模型上文窗口）：
        // 比对前去掉这几个数字字段，其余逐字比较
        std::string rp_text = (info && info->rp) ? info->rp->encode() : "";
        for (const char * key : {"\"qa\":", "\"cv\":", "\"cw\":"}) {
            if (auto at = rp_text.find(key); at != std::string::npos) {
                const auto end = rp_text.find_first_of(",}", at);
                rp_text.erase(at, end - at + (rp_text[end] == ',' ? 1 : 0));
            }
        }
        const std::string got_rp = (info && info->rp) ? hex(rp_text) : "-";
        const std::string got_ft = info ? hex(info->ft) : "", got_of = info ? hex(info->of) : "";
        // 有意差异：第二阶段拼句已去掉。参考实现拼出过句子（标记 ◈）后，同一场景的后几步会沿用它的开头，都不比
        if (f[12].find(hex("◈")) != std::string::npos) spliced = scen;
        if (spliced == scen) { stitched++; continue; }
        std::string why;
        if (got_out != f[12]) why = "out";
        if (why == "out" && intended_mixed_demote(got_out, f[12], ai.mix)) {
            why.clear();
            intended++;
        }
        else if (got_rp != f[13]) why = "rp";
        else if (got_ft != f[14] || got_of != f[15]) why = "info";
        if (!why.empty()) {
            if (bad < 5) {
                std::fprintf(stderr, "不一致（场景 %d，%s）：input=%s ctx=%s\n", scen, why.c_str(), host.in.c_str(),
                             ctx.c_str());
                auto show = [](const std::string & s) {
                    std::string o;
                    for (auto & c : split(s, ';')) {
                        auto p = split(c, ',');
                        o += "  " + unhex(p[0]) + " [" + p[1] + "," + p[2] + "," + p[3] + "] 注释=" +
                             (p.size() > 4 ? unhex(p[4]) : "") + " 预编辑=" + (p.size() > 5 ? unhex(p[5]) : "") + "\n";
                    }
                    return o;
                };
                if (why == "out") {
                    std::fprintf(stderr, " C++:\n%s Lua:\n%s", show(got_out).c_str(), show(f[12]).c_str());
                } else if (why == "rp") {
                    std::fprintf(stderr, " C++ rp: %s\n Lua rp: %s\n", unhex(got_rp).c_str(), unhex(f[13]).c_str());
                } else {
                    std::fprintf(stderr, " ft/of C++ %s/%s Lua %s/%s\n", unhex(got_ft).c_str(), unhex(got_of).c_str(),
                                 unhex(f[14]).c_str(), unhex(f[15]).c_str());
                }
            }
            bad++;
        }
    }
    std::printf("过滤器差分 %d 步，不一致 %d 步，有意差异 %d 步，拼句跳过 %d 步\n", n, bad, intended, stitched);
    return bad == 0 && n > 0 ? 0 : 1;
}
