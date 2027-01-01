#include "ai/inproc_backend.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <numeric>

#include "platform/ctxlink.h"
#include "runtime/engine.h"
#include "runtime/log.h"

namespace suzu::input {

namespace {

using logic::GenWord;
using logic::PathScore;

Engine & engine() { return suzu::shared_engine(); }

// 没有设置词表时，按模型文件名找同名词表（suzu.gguf → suzu.vocab.txt），与 rime_llm 的 model_path 属性相同
std::string guess_vocab(const std::string & model) {
    if (model.size() < 5 || model.compare(model.size() - 5, 5, ".gguf") != 0) return "";
    std::string v = model.substr(0, model.size() - 5) + ".vocab.txt";
    FILE * f = fopen(v.c_str(), "rb");
    if (!f) return "";
    fclose(f);
    return v;
}

// 按分数降序、同分保持原顺序
std::vector<std::string> ranking(const std::vector<std::string> & cands, const std::vector<double> & scores) {
    std::vector<size_t> order(cands.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return scores[a] > scores[b]; });
    std::vector<std::string> out;
    out.reserve(order.size());
    for (size_t i : order) out.push_back(cands[i]);
    return out;
}

std::vector<GenWord> words_of(const GenResult & r) {
    std::vector<GenWord> out;
    out.reserve(r.words.size());
    for (size_t i = 0; i < r.words.size(); i++) {
        out.push_back({r.words[i], i < r.scores.size() ? r.scores[i] : 0, i < r.ranks.size() ? r.ranks[i] : 0});
    }
    return out;
}

std::vector<PathScore> paths_of(const std::vector<std::string> & texts, const std::vector<double> & scores) {
    std::vector<PathScore> out;
    out.reserve(texts.size());
    for (size_t i = 0; i < texts.size(); i++) out.push_back({texts[i], i < scores.size() ? scores[i] : 0});
    return out;
}

class InprocBackend : public logic::AiBackend {
public:
    bool has_generate() const override { return true; }
    bool has_score_gen() const override { return true; }
    bool has_lattice() const override { return true; }
    bool has_mixed() const override { return true; }
    bool has_typo() const override { return true; }
    bool has_word_freq() const override { return true; }
    bool has_host_context() const override { return true; }

    logic::ScoreOutcome score(const std::string & ctx, const std::vector<std::string> & cands0, bool allow_sync) override {
        std::vector<std::string> cands(cands0.begin(), cands0.begin() + std::min<size_t>(cands0.size(), 64));
        ScoreResult r = engine().score(ctx, cands, allow_sync ? sync_budget_ : budget_);
        logic::ScoreOutcome o;
        if (r.status != ScoreStatus::Ok) {
            o.why = skip(r.status);
            return o;
        }
        remember(r.cands, r.scores);
        o.ok = true;
        o.rank = ranking(r.cands, r.scores);
        o.scores = last_scores();
        return o;
    }

    logic::AsyncScoreOutcome score_async(const std::string & ctx, const std::vector<std::string> & cands0,
                                         const std::string &, bool submit) override {
        logic::AsyncScoreOutcome o;
        if (cands0.size() < 2) {
            o.state = logic::AsyncScoreOutcome::State::Unavailable;
            o.why = "few_candidates";
            return o;
        }
        std::vector<std::string> cands(cands0.begin(), cands0.begin() + std::min<size_t>(cands0.size(), 64));
        ScoreResult r = engine().score_async(ctx, cands, submit);
        if (r.status == ScoreStatus::Ok) {
            o.state = logic::AsyncScoreOutcome::State::Ready;
            o.rank = ranking(r.cands, r.scores);
            for (size_t i = 0; i < r.cands.size() && i < r.scores.size(); ++i) {
                o.scores[r.cands[i]] = r.scores[i];
            }
            return o;
        }
        if (r.status == ScoreStatus::Timeout) {
            o.state = logic::AsyncScoreOutcome::State::Pending;
            o.why = "queued";
            return o;
        }
        o.state = logic::AsyncScoreOutcome::State::Unavailable;
        o.why = score_reason(r.status);
        return o;
    }

    logic::GenOutcome generate(const std::string & ctx, const std::string & in, int k, bool allow_sync) override {
        GenResult r = engine().generate(ctx, in, k, allow_sync ? sync_budget_ : budget_);
        logic::GenOutcome o;
        if (r.status != ScoreStatus::Ok) {
            o.why = skip(r.status);
            return o;
        }
        o.ok = true;
        o.words = words_of(r);
        return o;
    }

    logic::ScoreGenOutcome score_gen(const std::string & ctx, const std::vector<std::string> & cands0,
                                     const std::string & in, int k, bool gen_first) override {
        std::vector<std::string> cands(cands0.begin(), cands0.begin() + std::min<size_t>(cands0.size(), 64));
        ScoreGenResult r = engine().score_gen(ctx, cands, in, k, gen_first ? ScoreGenMode::GenFirst : ScoreGenMode::Both,
                                              budget_);
        const bool score_ok = r.score_tried && r.score.status == ScoreStatus::Ok;
        const bool gen_ok = r.gen_tried && r.gen.status == ScoreStatus::Ok;
        if ((r.score_tried && !score_ok && r.score.status == ScoreStatus::Timeout) ||
            (r.gen_tried && !gen_ok && r.gen.status == ScoreStatus::Timeout)) {
            timeouts_++;
        }
        logic::ScoreGenOutcome o;
        if (score_ok) {
            remember(r.score.cands, r.score.scores);
            o.score.ok = true;
            o.score.rank = ranking(r.score.cands, r.score.scores);
            o.score.scores = last_scores();
        } else {
            o.score.why = r.score_tried ? score_reason(r.score.status) : "not_tried";
        }
        o.gen_ok = gen_ok;
        if (gen_ok) o.gen = words_of(r.gen);
        else o.gen_why = r.gen_tried ? score_reason(r.gen.status) : "not_tried";
        return o;
    }

    std::optional<std::vector<PathScore>> lattice(const std::string & ctx, const std::string & in, int beam, int max_h,
                                                  double budget, int max_abbrev, bool async_refresh) override {
        LatticeResult r = engine().lattice_decode(ctx, in, beam, max_h, budget, max_abbrev,
                                                  async_refresh ? WaitPolicy::AsyncRefresh : WaitPolicy::Sync);
        if (r.status != ScoreStatus::Ok) {
            skip(r.status);
            return std::nullopt;
        }
        return paths_of(r.texts, r.scores);
    }

    logic::MixedOutcome mixed(const std::string & ctx, const std::string & in, int beam, int max_h, double budget,
                              const logic::MixedOptions & m, bool async_refresh) override {
        suzu::MixedOptions opt;
        auto num = [](const std::optional<double> & v, float * dst) { if (v) *dst = static_cast<float>(*v); };
        num(m.dict_letter, &opt.dict_letter);
        num(m.unk_letter, &opt.unk_letter);
        num(m.edge, &opt.edge);
        num(m.cap_pinyin, &opt.cap_pinyin);
        num(m.case_variant, &opt.case_variant);
        num(m.lower_extra, &opt.lower_extra);
        if (m.ctx_mode) opt.ctx_mode = *m.ctx_mode;
        opt.lower = m.lower;
        opt.lower_ambiguous = m.lower_ambiguous;
        MixedResult r = engine().mixed_decode(ctx, in, beam, max_h, budget, opt,
                                              async_refresh ? WaitPolicy::AsyncRefresh : WaitPolicy::Sync);
        logic::MixedOutcome o;
        if (r.status != ScoreStatus::Ok) {
            o.why = skip(r.status);
            return o;
        }
        o.ok = true;
        o.paths = paths_of(r.texts, r.scores);
        if (r.has_plain) o.plain = r.plain;
        o.latin_scored = r.latin_scored;
        return o;
    }

    logic::TypoOutcome typo(const std::string & ctx, const std::string & in, int beam, int beam_corr, int max_h,
                            double budget, int keep, const std::string & head) override {
        TypoOptions opt;
        opt.mode = TypoMode::Cost;
        opt.keep_typo = static_cast<size_t>(keep);
        TypoResult r = engine().typo_decode(ctx, in, beam, beam_corr, max_h, budget, opt, WaitPolicy::Sync, head);
        logic::TypoOutcome o;
        if (r.status != ScoreStatus::Ok) {
            o.why = r.status == ScoreStatus::NotApplicable ? score_reason(r.status) : skip(r.status);
            if (r.status == ScoreStatus::NotApplicable) o.ok = true;   // 没有纠错音节边：确定的结果，可缓存
            return o;
        }
        o.ok = true;
        o.text = r.corr_text;
        o.cost = r.cost;
        if (r.has_margin) o.margin = r.margin;
        if (r.has_head_margin) o.head_margin = r.head_margin;
        return o;
    }

    std::optional<int> word_freq(const std::string & w) override {
        int v = engine().word_weight(w);
        if (v < 0) return std::nullopt;
        return v;
    }

    std::vector<std::pair<std::string, double>> meanings(const std::string & word) override { return engine().meanings(word); }

    bool has_memo() const override { return !engine().config().refiner_path.empty(); }
    void set_seen(const std::string & text, int64_t now_sec) override { engine().set_seen(text, now_sec); }
    void forget_memo() override { engine().forget_memo(); }
    bool prepare(const std::string & ctx) override { return engine().prepare(ctx); }
    bool is_ready() override { return engine().is_ready(); }
    int context_chars() const override { return effective_context_chars(engine().config().context_chars); }
    void touch() override { engine().touch(); }
    std::string status() override { return "{\"backend\":\"inproc\"," + engine().status_fields() + "}"; }

    double budget_ms() const override { return budget_; }
    void set_budget_ms(double v) override { budget_ = v; }
    long long timeouts() const override { return timeouts_; }
    int n_seq_max() const override { return engine().config().max_candidates + 1; }

    void apply_config(const logic::BackendConfig & bc) override {
        // 组合推理：模型 B 与权重和模型 A 放进同一次 set_config，免得中途按半新半旧的组合加载一次
        auto fusion = [&](EngineConfig & c) {
            if (bc.model_b_path) c.model_b_path = *bc.model_b_path;
            if (bc.vocab_b_path) c.vocab_b_path = *bc.vocab_b_path;
            if (bc.weight_a) c.weight_a = std::min(1.0, std::max(0.0, *bc.weight_a));
            if (bc.fusion_schedule) c.fusion_schedule = std::min(2, std::max(0, *bc.fusion_schedule));
            if (bc.refiner_path) {
                c.refiner_path = *bc.refiner_path;
                c.refine.weight = bc.refine_weight.value_or(RefineOptions().weight);
            }
            if (bc.hw_accel) c.hw_accel = *bc.hw_accel;   // 与模型一起下发，免得先按旧设备加载一次
        };
        if (bc.model_path && bc.vocab_path) {
            auto c = engine().config();
            c.model_path = *bc.model_path;
            c.vocab_path = *bc.vocab_path;
            fusion(c);
            engine().set_config(c);
        } else if (bc.model_path) {
            auto c = engine().config();
            c.model_path = *bc.model_path;
            if (c.vocab_path.empty()) c.vocab_path = guess_vocab(c.model_path);
            fusion(c);
            engine().set_config(c);
        } else if (bc.model_b_path || bc.weight_a) {
            auto c = engine().config();
            fusion(c);
            engine().set_config(c);
        }
        if (bc.n_threads) {
            auto c = engine().config();
            c.n_threads = *bc.n_threads > 1 ? *bc.n_threads : 1;
            engine().set_config(c);
        }
        if (bc.min_n_seq_max && n_seq_max() < *bc.min_n_seq_max) {
            auto c = engine().config();
            c.max_candidates = *bc.min_n_seq_max > 2 ? *bc.min_n_seq_max - 1 : 2;
            engine().set_config(c);
        }
        if (bc.lexicon) engine().set_lexicon_dir(*bc.lexicon, bc.lexicon_user_dir.value_or(""), bc.english_dir.value_or(""));
        if (bc.gen_beam) {
            auto c = engine().config();
            c.gen_beam = *bc.gen_beam > 0 ? *bc.gen_beam : 0;
            engine().set_config(c);
        }
        auto c = engine().config();
        c.idle_unload_sec = bc.idle_unload_sec > 0 ? bc.idle_unload_sec : 0;
        if (bc.hw_accel) c.hw_accel = *bc.hw_accel;
        engine().set_config(c);
    }

    std::optional<std::string> llm_context() override {
        std::string text;
        const char * src = nullptr;
        if (suzu::ctxlink::pick(text, src)) return text;
        return std::nullopt;
    }
    void kick_context() override { suzu::ctxlink::kick(); }
    void edit_reset_context() override { suzu::ctxlink::edit_reset(); }
    void invalidate_context() override { suzu::ctxlink::invalidate(); }
    bool fg_changed() override { return suzu::ctxlink::fg_changed(); }
    bool click_happened() override { return suzu::ctxlink::click_happened(); }

private:
    std::string skip(ScoreStatus s) {
        const char * why = score_reason(s);
        if (s == ScoreStatus::Timeout) timeouts_++;
        return why ? why : "";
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

    double budget_ = 60;
    double sync_budget_ = 70;
    long long timeouts_ = 0;
    std::mutex mu_;
    std::vector<std::string> last_cands_;
    std::vector<double> last_scores_;
};

}  // namespace

logic::AiBackend & inproc_backend() {
    static InprocBackend b;
    return b;
}

void inproc_set_log_dir(const std::string & dir) {
    suzu::log_set_dir(dir);
    // 组合推理的加载状态写进用户目录，设置程序据此显示“已加载 / 加载失败”（设置程序在另一个进程里）
    if (dir.empty()) return;
    const std::string path = dir + "/suzu_pleroma_status.json";
    // 路径按 UTF-8 转成 fs::path（Windows 的窄字符 fopen 打不开非 ASCII 路径）；
    // fs::rename 在 Windows 上也能覆盖已有文件，std::rename 不能
    engine().set_load_observer([path](const std::string & status) {
        namespace fs = std::filesystem;
        const fs::path dst = fs::u8path(path);
        fs::path tmp = dst;
        tmp += ".tmp";
        bool ok = false;
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (out) {
                out << status << '\n';
                out.flush();
                ok = static_cast<bool>(out);
            }
        }
        std::error_code ec;
        if (ok) fs::rename(tmp, dst, ec);
        if (!ok || ec) fs::remove(tmp, ec);
    });
}

}  // namespace suzu::input
