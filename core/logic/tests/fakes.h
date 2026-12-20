// 测试用的假 Rime 会话与假推理后端
#pragma once
#include <algorithm>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "logic/ai_backend.h"
#include "logic/host.h"

namespace t {

using namespace suzu::logic;

struct FakeConfig : ConfigReader {
    std::map<std::string, std::string> v;
    std::map<std::string, std::vector<std::string>> lists, keys;
    std::vector<std::string> get_list(const std::string & k) const override {
        auto it = lists.find(k);
        return it == lists.end() ? std::vector<std::string>{} : it->second;
    }
    std::vector<std::string> get_keys(const std::string & k) const override {
        auto it = keys.find(k);
        return it == keys.end() ? std::vector<std::string>{} : it->second;
    }
    std::optional<bool> get_bool(const std::string & k) const override {
        auto it = v.find(k);
        if (it == v.end()) return std::nullopt;
        return it->second == "true";
    }
    std::optional<int> get_int(const std::string & k) const override {
        auto it = v.find(k);
        if (it == v.end()) return std::nullopt;
        return std::stoi(it->second);
    }
    std::optional<double> get_double(const std::string & k) const override {
        auto it = v.find(k);
        if (it == v.end()) return std::nullopt;
        return std::stod(it->second);
    }
    std::optional<std::string> get_string(const std::string & k) const override {
        auto it = v.find(k);
        if (it == v.end()) return std::nullopt;
        return it->second;
    }
};

struct FakeHost : SessionHost {
    std::string sid = "suzu";
    FakeConfig cfg;
    std::map<std::string, bool> opts;
    std::map<std::string, std::string> props;
    std::string in;
    std::vector<CommitRecord> history;
    std::optional<std::string> ctext;
    std::string ud, sd;
    std::unordered_map<std::string, std::string> reverse;           // 字 → 读音
    std::unordered_map<std::string, std::vector<Cand>> tails;       // 查询输入 → 候选
    std::unordered_map<std::string, std::vector<std::string>> dict_texts;  // "schema:code" → 词表
    std::function<void(const std::string &)> on_option;            // set_option 时通知

    std::string schema_id() const override { return sid; }
    const ConfigReader & config() const override { return cfg; }
    bool get_option(const std::string & n) const override {
        auto it = opts.find(n);
        return it != opts.end() && it->second;
    }
    void set_option(const std::string & n, bool v) override {
        opts[n] = v;
        if (on_option) on_option(n);
    }
    void set_property(const std::string & n, const std::string & v) override { props[n] = v; }
    std::string input() const override { return in; }
    std::vector<CommitRecord> commit_history() const override { return history; }
    std::optional<std::string> commit_text() const override { return ctext; }
    std::string confirmed;   // 分段选词已选定、未上屏的文字
    std::string confirmed_text() const override { return confirmed; }
    std::string user_dir() const override { return ud; }
    std::string shared_dir() const override { return sd; }
    std::optional<std::string> reverse_lookup(const std::string &, const std::string & ch) override {
        auto it = reverse.find(ch);
        if (it == reverse.end()) return std::nullopt;
        return it->second;
    }
    std::vector<std::string> dict_lookup_texts(const std::string & schema,
                                               const std::string & code,
                                               int limit) override {
        auto it = dict_texts.find(schema + ":" + code);
        if (it == dict_texts.end()) return {};
        std::vector<std::string> out;
        for (const auto & s : it->second) {
            if (static_cast<int>(out.size()) >= limit) break;
            out.push_back(s);
        }
        return out;
    }

    int queries = 0;
    std::vector<Cand> query(const std::string & input, QuerySegment, int max_scan, bool & ok) override {
        ok = true;
        queries++;
        auto it = tails.find(input);
        if (it == tails.end()) return {};
        std::vector<Cand> out;
        for (auto & c : it->second) {
            if (static_cast<int>(out.size()) >= max_scan) break;
            out.push_back(c);
        }
        return out;
    }
};

struct FakeBackend : AiBackend {
    std::function<std::optional<double>(const std::string &)> score_of;   // 空 = 无效分
    std::string fail_why;                                                  // 非空时 score 失败
    std::optional<std::vector<GenWord>> gen;                               // 有值时提供 generate
    std::optional<std::vector<PathScore>> lat;                             // 有值时提供 lattice
    bool daemon = false, fixnote = false;
    bool sg = false;                                                       // 提供 score_gen
    std::optional<MixedOutcome> mix;                                       // 有值时提供 mixed
    std::optional<TypoOutcome> typo_r;                                     // 有值时提供 typo
    int typo_calls = 0;
    std::string typo_head;                                                 // 最近一次 typo 收到的首位
    bool has_typo() const override { return typo_r.has_value(); }
    TypoOutcome typo(const std::string &, const std::string &, int, int, int, double, int,
                     const std::string & head) override {
        typo_calls++;
        typo_head = head;
        return typo_r ? *typo_r : TypoOutcome{};
    }
    std::vector<std::string> prepared;
    int scores_called = 0;

    bool has_generate() const override { return gen.has_value(); }
    bool has_lattice() const override { return lat.has_value(); }
    bool is_daemon() const override { return daemon; }
    bool has_score_gen() const override { return sg; }
    bool has_mixed() const override { return mix.has_value(); }
    std::vector<MixedOptions> mixed_opts;                                  // 每次 mixed 收到的选项
    MixedOutcome mixed(const std::string &, const std::string &, int, int, double, const MixedOptions & o,
                       bool = false) override {
        mixed_opts.push_back(o);
        return mix ? *mix : MixedOutcome{};
    }
    ScoreGenOutcome score_gen(const std::string & ctx, const std::vector<std::string> & cands, const std::string & in,
                              int, bool gen_first) override {
        gen_inputs.push_back(in);
        ScoreGenOutcome r;
        if (gen_first && !gen) {
            r.score.why = "not_tried";
            r.gen_why = "none";
            return r;
        }
        r.score = score(ctx, cands, false);
        if (gen) { r.gen_ok = true; r.gen = *gen; } else { r.gen_why = "none"; }
        return r;
    }
    bool has_fix_note() const override { return fixnote; }
    std::optional<std::string> host_ctx;                                   // 有值时提供宿主上文
    bool clicked = false, fg = false;
    int kicks = 0, resets = 0, invalidates = 0;
    bool has_host_context() const override { return host_ctx.has_value(); }
    std::optional<std::string> llm_context() override { return host_ctx; }
    void kick_context() override { kicks++; }
    bool reset_clears = false;   // 模拟 ctxlink：作废后读不到宿主快照
    void edit_reset_context() override {
        resets++;
        if (reset_clears) host_ctx.reset();
    }
    void invalidate_context() override { invalidates++; }
    bool fg_changed() override { bool r = fg; fg = false; return r; }
    bool click_happened() override { bool r = clicked; clicked = false; return r; }
    bool match_code(const std::string &, const std::string & code) override {
        if (code.size() < 2) return false;
        for (char c : code) if (c < 'a' || c > 'z') return false;
        return true;
    }
    ScoreOutcome score(const std::string &, const std::vector<std::string> & cands, bool) override {
        scores_called++;
        ScoreOutcome o;
        if (!fail_why.empty()) { o.why = fail_why; return o; }
        o.ok = true;
        std::vector<std::pair<std::string, double>> v;
        for (auto & c : cands) {
            auto s = score_of ? score_of(c) : std::nullopt;
            const double x = s ? *s : -1e12;
            v.emplace_back(c, x);
            o.scores[c] = x;
        }
        std::stable_sort(v.begin(), v.end(), [](auto & a, auto & b) { return a.second > b.second; });
        for (auto & p : v) o.rank.push_back(p.first);
        return o;
    }
    std::vector<std::string> gen_inputs, lat_inputs;                       // generate、lattice、score_gen 收到的拼音
    GenOutcome generate(const std::string &, const std::string & in, int, bool) override {
        gen_inputs.push_back(in);
        GenOutcome g;
        if (gen) { g.ok = true; g.words = *gen; }
        return g;
    }
    std::optional<std::vector<PathScore>> lattice(const std::string &, const std::string & in, int, int, double,
                                                  int, bool = false) override {
        lat_inputs.push_back(in);
        return lat;
    }
    bool prepare(const std::string & c) override { prepared.push_back(c); return true; }
    bool is_ready() override { return true; }
};

}  // namespace t
