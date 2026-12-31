// Engine 里与精排有关的部分：可见文字的登记、加载，以及打分任务里的重排。
#include "runtime/engine_job.h"
#include "runtime/log.h"

namespace suzu {

void Engine::set_seen(const std::string & text, int64_t now_sec) {
    std::lock_guard<std::mutex> lk(mu_);
    if (text.empty()) {
        seen_ = {};
        return;
    }
    const bool stale = now_sec - seen_last_.at > MemoTrack::kKeepSec || now_sec < seen_last_.at;
    if (text != seen_last_.text || stale) {
        seen_last_.text = text;
        seen_last_.serial++;
    }
    seen_last_.at = now_sec;
    seen_ = seen_last_;
}

void Engine::forget_memo() {
    std::lock_guard<std::mutex> lk(mu_);
    seen_ = {};
    seen_last_.text.clear();
    seen_last_.serial++;
    prepare_seen_ = {};
    for (auto & j : score_queue_) j->seen = {};   // 排队中的任务不能把清掉的文字再读回来
    if (!refine_ready_) return;
    forget_memo_ = true;
    cv_.notify_all();
}

void Engine::set_refiner_loader(RefineStage::Loader loader) {
    std::lock_guard<std::mutex> lk(mu_);
    refiner_loader_ = std::move(loader);
}

// 可见文字须是这次上文的结尾，否则两者说的不是同一处，不用记忆
SeenText Engine::seen_for_locked(const std::string & context) const {
    const std::string & t = seen_.text;
    if (!refine_ready_ || t.empty() || context.size() < t.size() ||
        context.compare(context.size() - t.size(), t.size(), t) != 0) return {};
    return seen_;
}

// 组合模型就绪之后在单独的线程里读，打分不必等它；读不到就一直按组合打分。调用时持有 mu_
void Engine::start_refine_load_locked(const EngineConfig & cfg, uint64_t gen, int n_threads) {
    refine_thread_ = std::thread([this, cfg, gen, n_threads, loader = refiner_loader_] {
        const Clock::time_point t0 = Clock::now();
        std::string err;
        std::unique_ptr<Refiner> r = loader ? loader(cfg.refiner_path, n_threads, cfg.hw_accel, &err) : nullptr;   // 在组合算完之后才算，用全部线程
        if (!r) {
            log_event("WARN: refiner unavailable: %s", err.c_str());
            return;
        }
        std::vector<double> warm;   // 第一次计算要分配缓冲区，别落在用户的按键上
        r->score({Refiner::kStart, Refiner::kUnknown}, {{Refiner::kUnknown + 3}, {Refiner::kUnknown + 3, Refiner::kUnknown + 4}}, &warm);
        r->clear();
        auto stage = std::make_unique<RefineStage>(std::move(r), cfg.refine);
        stage->set_abort(&abort_flag_, &heartbeat_);
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (gen != loaded_gen_ || gen != cfg_gen_ || state_ != EngineState::Ready) return;
            refine_loaded_ = std::move(stage);
            log_event("refiner ready in %.0f ms", ms_between(t0, Clock::now()));
            cv_.notify_all();
        }
        notify_load();
    });
}

// 工作线程接过加载好的精排模型。调用时持有 mu_
void Engine::adopt_refine_locked() {
    refine_ = std::move(refine_loaded_);
    refine_ready_ = true;
}

bool Engine::run_refine(const ScoreJob & job, std::vector<double> * scores) {
    const Clock::time_point t0 = Clock::now();
    const RefineStage::Outcome r = refine_->refine(job.seen, job.cands, job.oov, scores);
    const double ms = ms_between(t0, Clock::now());
    std::lock_guard<std::mutex> lk(mu_);
    if (r == RefineStage::Outcome::Done) {
        stats_.refined++;
        stats_.refine_ms.add(ms);
        return true;
    }
    warming_ = true;   // 跳过时也可能有新文字没读
    if (r == RefineStage::Outcome::Warming) stats_.refine_warming++;
    else stats_.refine_skipped++;
    return r != RefineStage::Outcome::Warming;
}

}  // namespace suzu
