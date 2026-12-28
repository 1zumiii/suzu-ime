#include "client/daemon_backend.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <numeric>

#include "client/client_core.h"

namespace suzu::client {

namespace {

using namespace suzu::logic;
namespace cc = suzu::client;

// 按分数降序、同分保持原顺序（lua_common 的 push_ranking）
std::vector<std::string> ranking(const std::vector<std::string> & cands, const std::vector<double> & scores) {
    std::vector<size_t> order(cands.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return scores[a] > scores[b]; });
    std::vector<std::string> out;
    out.reserve(order.size());
    for (size_t i : order) out.push_back(cands[i]);
    return out;
}

std::vector<GenWord> words_of(const std::vector<std::string> & w, const std::vector<double> & s, const std::vector<int> & r) {
    std::vector<GenWord> out;
    out.reserve(w.size());
    for (size_t i = 0; i < w.size(); i++) out.push_back({w[i], i < s.size() ? s[i] : 0, i < r.size() ? r[i] : 0});
    return out;
}

std::vector<PathScore> paths_of(const std::vector<std::string> & t, const std::vector<double> & s) {
    std::vector<PathScore> out;
    out.reserve(t.size());
    for (size_t i = 0; i < t.size(); i++) out.push_back({t[i], i < s.size() ? s[i] : 0});
    return out;
}

class DaemonBackend : public AiBackend {
public:
    // 与 LuaBackend 包着客户端 Lua 模块时的能力一致：模块表上有 generate、score_gen、lattice、mixed、set_lexicon、
    // fix_note、lookup_take/lookup_put、llm_context、set_enabled、screen_off；没有 word_freq
    bool has_generate() const override { return true; }
    bool has_score_gen() const override { return true; }
    bool has_lattice() const override { return true; }
    unsigned typo_generation() const override { return cc::conn().connected_generation(); }
    void release_typo() override {
        if (typo_used_) cc::release_typo();
        typo_used_ = false;
        want_sent_gen_ = ~0u;
    }
    void want_typo() override {
        // 每条连接只发一次；守护进程重启（换代）后再发
        const unsigned g = cc::conn().connected_generation();
        if (g == want_sent_gen_) return;
        if (cc::want_typo()) want_sent_gen_ = g;
    }
    bool has_typo() const override { return true; }
    bool has_mixed() const override { return true; }
    bool has_word_freq() const override { return false; }
    bool is_daemon() const override { return true; }
    bool has_fix_note() const override { return true; }
    bool has_lookup() const override { return true; }
    bool has_host_context() const override { return true; }
    bool has_set_enabled() const override { return true; }
    bool has_screen_off() const override { return true; }

    ScoreOutcome score(const std::string & ctx, const std::vector<std::string> & cands, bool allow_sync) override {
        ScoreOutcome o;
        std::string why;
        std::vector<std::string> ranked;
        std::vector<double> scores;
        if (!cc::score(ctx, cands, allow_sync ? cc::sync_budget_ms() : cc::budget_ms(), &why, &ranked, &scores)) {
            o.why = skip(why);
            return o;
        }
        remember(ranked, scores);
        o.ok = true;
        o.rank = ranking(ranked, scores);
        o.scores = last_scores();
        return o;
    }

    AsyncScoreOutcome score_async(const std::string & ctx, const std::vector<std::string> & cands,
                                  const std::string & scope, bool submit) override {
        return cc::formula_score_async(ctx, cands, scope, submit);
    }

    GenOutcome generate(const std::string & ctx, const std::string & in, int k, bool allow_sync) override {
        GenOutcome o;
        std::string why;
        std::vector<std::string> words;
        std::vector<double> scores;
        std::vector<int> ranks;
        if (!cc::generate(ctx, in, k, allow_sync ? cc::sync_budget_ms() : cc::budget_ms(), &why, &words, &scores, &ranks)) {
            o.why = skip(why);
            return o;
        }
        o.ok = true;
        o.words = words_of(words, scores, ranks);
        return o;
    }

    ScoreGenOutcome score_gen(const std::string & ctx, const std::vector<std::string> & cands, const std::string & in,
                              int k, bool gen_first) override {
        cc::ScoreGenResult r;
        cc::score_gen(ctx, cands, in, k, gen_first, &r);
        if ((r.score_tried && !r.score_ok && r.why == "timeout") || (r.gen_tried && !r.gen_ok && r.gen_why == "timeout"))
            timeouts_++;
        ScoreGenOutcome o;
        if (r.score_ok) {
            remember(r.cands, r.scores);
            o.score.ok = true;
            o.score.rank = ranking(r.cands, r.scores);
            o.score.scores = last_scores();
        } else {
            o.score.why = r.score_tried ? r.why : "not_tried";
        }
        o.gen_ok = r.gen_ok;
        if (r.gen_ok) o.gen = words_of(r.words, r.gen_scores, r.ranks);
        else o.gen_why = r.gen_tried ? r.gen_why : "not_tried";
        return o;
    }

    std::optional<std::vector<PathScore>> lattice(const std::string & ctx, const std::string & in, int beam, int max_h,
                                                  double budget, int max_abbrev, bool /*async_refresh*/ = false) override {
        std::string why;
        std::vector<std::string> texts;
        std::vector<double> scores;
        if (!cc::lattice(ctx, in, beam, max_h, (int)budget, max_abbrev, &why, &texts, &scores)) {
            skip(why);
            return std::nullopt;
        }
        return paths_of(texts, scores);
    }

    TypoOutcome typo(const std::string & ctx, const std::string & in, int beam, int beam_corr, int max_h,
                     double budget, int keep, const std::string & head) override {
        typo_used_ = true;
        auto out = cc::typo(ctx, in, beam, beam_corr, max_h, (int)budget, keep, head);
        if (!out.ok) skip(out.why);
        return out;
    }

    MixedOutcome mixed(const std::string & ctx, const std::string & in, int beam, int max_h, double budget,
                       const MixedOptions & m, bool /*async_refresh*/ = false) override {
        cc::MixedParams p;
        auto num = [](const std::optional<double> & v) { return v ? cc::format_number(*v) : std::string(); };
        p.dict_letter = num(m.dict_letter);
        p.unk_letter = num(m.unk_letter);
        p.edge = num(m.edge);
        p.cap_pinyin = num(m.cap_pinyin);
        p.case_variant = num(m.case_variant);
        p.ctx_mode = m.ctx_mode ? cc::format_number((double)*m.ctx_mode) : std::string();
        p.lower = m.lower;
        p.lower_ambiguous = m.lower_ambiguous;
        p.lower_extra = num(m.lower_extra);
        MixedOutcome o;
        std::string why;
        cc::MixedReply r;
        if (!cc::mixed(ctx, in, beam, max_h, (int)budget, p, &why, &r)) {
            o.why = skip(why);
            return o;
        }
        o.ok = true;
        o.paths = paths_of(r.texts, r.scores);
        if (r.has_plain) o.plain = r.plain;
        o.latin_scored = r.latin_scored;
        return o;
    }

    bool prepare(const std::string & ctx) override { return cc::prepare(ctx); }
    bool is_ready() override { return cc::is_ready(); }
    void touch() override { cc::touch(); }
    std::string status() override {
        auto s = cc::status();
        return s ? *s : std::string("{}");
    }

    double budget_ms() const override { return cc::budget_ms(); }
    // 原 Lua 属性 budget_ms 只接受整数值（luaL_checkinteger）：非整数的值被忽略，整数值小于 1 取 1
    void set_budget_ms(double v) override {
        if (std::isfinite(v) && v == std::floor(v) && std::fabs(v) < 9e18) cc::set_budget_ms((long long)v);
    }
    long long timeouts() const override { return timeouts_; }
    int n_seq_max() const override { return (int)cc::n_seq_max(); }

    // 与 LuaBackend::apply_config 逐个写属性相同：没有 set_model，model_path 只记录；gen_beam 被客户端忽略
    void apply_config(const BackendConfig & bc) override {
        if (bc.model_path) cc::set_model_path(*bc.model_path);
        if (bc.n_threads) cc::set_n_threads(*bc.n_threads);
        if (bc.min_n_seq_max && n_seq_max() < *bc.min_n_seq_max) cc::set_n_seq_max(*bc.min_n_seq_max);
        if (bc.lexicon) cc::set_lexicon(*bc.lexicon);
        cc::set_idle_unload_sec(bc.idle_unload_sec);
    }

    std::optional<std::string> llm_context() override {
        std::string t = cc::app_context();
        if (t.empty()) return std::nullopt;
        return t;
    }

    void set_enabled(bool v) override { cc::set_enabled(v); }
    void screen_off(bool v) override { cc::screen_off(v); }
    void fix_note(const std::string * text, const std::vector<std::string> & cands, bool aichg) override {
        cc::fix_note(text, cands, aichg);
    }
    std::optional<LookupTask> lookup_take() override {
        auto t = cc::lookup_take();
        if (!t) return std::nullopt;
        LookupTask out;
        out.id = t->id;
        out.text = std::move(t->text);
        out.cur = t->cur;
        return out;
    }
    void lookup_put(long long id, std::optional<int> s, std::optional<int> e, const std::vector<std::string> & list) override {
        cc::lookup_put(id, s.has_value(), s.value_or(0), e.value_or(0), list);
    }

private:
    // 失败原因；超时计数与 Lua 的 push_skip 相同
    std::string skip(const std::string & why) {
        if (why == "timeout") timeouts_++;
        return why;
    }
    void remember(const std::vector<std::string> & cands, const std::vector<double> & scores) {
        std::lock_guard<std::mutex> lk(mu_);
        last_cands_ = cands;
        last_scores_ = scores;
    }
    std::unordered_map<std::string, double> last_scores() {
        std::lock_guard<std::mutex> lk(mu_);
        std::unordered_map<std::string, double> m;
        for (size_t i = 0; i < last_cands_.size() && i < last_scores_.size(); i++) m[last_cands_[i]] = last_scores_[i];
        return m;
    }

    bool typo_used_ = false;
    unsigned want_sent_gen_ = ~0u;
    std::atomic<long long> timeouts_{0};
    std::mutex mu_;
    std::vector<std::string> last_cands_;
    std::vector<double> last_scores_;
};

}  // namespace

suzu::logic::AiBackend & daemon_backend() {
    static DaemonBackend * b = [] {
        jni_link_anchor();
        return new DaemonBackend;   // 故意不析构：与连接单例同理
    }();
    return *b;
}

void daemon_set_endpoint(const std::string & token_dir, int port) {
    conn().set_token_dir(token_dir);
    if (port > 0) conn().set_port(port);
}

}  // namespace suzu::client
