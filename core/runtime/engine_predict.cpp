// 联想：上屏后按上文推荐接下来的词（Engine::predict）
#include <algorithm>
#include <cmath>

#include "runtime/engine.h"
#include "runtime/engine_job.h"

namespace suzu {

namespace {
// 联想（2026-12-17 离线评测，本机输入日志，见 memdb-docs ime/scripts/2026-12-17-prediction-eval）：
// 多字词按词频取前 8 万（扩到 20 万命中不变），束宽 16（受 EngineConfig::gen_beam 限制，Android 为 10），排序分加 0.5·ln(词频) 与每字 1 分
constexpr size_t kPredictMultiWords = 80000;
constexpr int kPredictBeam = 16;
constexpr double kPredictFreqWeight = 0.5, kPredictCharBonus = 1.0;
constexpr int kPredictMaxChars = 3;
}  // namespace

GenResult Engine::predict(const std::string & context, int k, double budget_ms) {
    sync_wait_lexicon();
    budget_ms = effective_budget(budget_ms);
    const Clock::time_point t0 = Clock::now();
    GenResult res;
    std::shared_ptr<const Vocab> vocab;
    std::shared_ptr<const LexiconSnapshot> lex;
    std::shared_ptr<const PredictPool> pool;
    int chars;
    {
        std::lock_guard<std::mutex> lk(mu_);
        stats_.gen_requests++;
        last_use_ms_ = now_ms();
        if (!enabled_) { res.status = ScoreStatus::Disabled; return res; }
        if (fault_) { res.status = ScoreStatus::Fault; return res; }
        if (paused_locked()) { res.status = ScoreStatus::Busy; return res; }
        if (state_ != EngineState::Ready) {
            request_load_locked();
            res.status = state_ == EngineState::Loading ? ScoreStatus::Loading : ScoreStatus::NoModel;
            return res;
        }
        vocab = vocab_;
        lex = lexicon_;
        pool = predict_pool_;
        chars = effective_context_chars(cfg_.context_chars);
    }
    if (!lex) { res.status = ScoreStatus::NoLexicon; return res; }
    const std::string lex_key = lex->cache_key();
    if (!pool || pool->key != lex_key) {
        // 第一次用这份快照：在调用线程上建池（不持锁），建好后存起来给之后的请求共用
        auto p = std::make_shared<PredictPool>();
        p->key = lex_key;
        for (auto & w : lex->predict_pool(kPredictMultiWords, kPredictMaxChars)) {
            p->prior.push_back(kPredictFreqWeight * std::log(std::max(1.0, (double)w.weight)) +
                               kPredictCharBonus * (double)w.tokens.size());
            p->tokens.push_back(std::move(w.tokens));
            p->texts.push_back(std::move(w.text));
        }
        pool = p;
        std::lock_guard<std::mutex> lk(mu_);
        if (lexicon_ == lex) predict_pool_ = pool;
    }
    if (pool->tokens.empty()) { res.status = ScoreStatus::FewCandidates; return res; }
    auto job = std::make_shared<ScoreJob>();
    job->t0 = t0;
    job->gen = true;
    job->background = true;
    job->beam = kPredictBeam;
    job->k = std::max(1, k);
    job->vocab = vocab;
    job->ctx = vocab->encode_context(context, chars);
    job->cand_tokens = pool->tokens;
    job->prior = std::shared_ptr<const std::vector<double>>(pool, &pool->prior);
    job->texts = std::shared_ptr<const std::vector<std::string>>(pool, &pool->texts);
    res.matched = (int)pool->tokens.size();
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (vocab_ != vocab || lexicon_ != lex) { res.status = ScoreStatus::Loading; return res; }
        if (job->ctx.empty()) { res.status = ScoreStatus::NoContext; return res; }
        job->weight_a = cfg_.weight_a;
        job->wgen = weights_gen_;
        job->key = ResultCache::make_key(job->ctx, {"\x01pred", std::to_string(job->beam), std::to_string(job->k), lex_key});
        std::vector<double> flat;
        if (cache_.get(job->key, &flat)) {
            stats_.gen_ok++;
            fill_generated(*job, flat, &res);
            res.status = ScoreStatus::Ok;
            res.cache_hit = true;
            return res;
        }
        if (state_ != EngineState::Ready) { res.status = ScoreStatus::Loading; return res; }
        job->submitted = Clock::now();
        push_job_locked(job);
        cv_.notify_all();
    }
    finish_generate(job, t0 + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double, std::milli>(budget_ms)),
                    budget_ms, &res);
    return res;
}

}  // namespace suzu
