#include "runtime/engine.h"

#include "lexicon/lexicon_sources.h"

#include <algorithm>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#if defined(__GLIBC__)
#include <malloc.h>
#endif

#if defined(__APPLE__)
#include <pthread/qos.h>
#include <sys/sysctl.h>
#elif defined(__linux__) || defined(__ANDROID__)
#include <unistd.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "llama.h"
#include "runtime/clock.h"
#include "runtime/log.h"

#ifndef SUZU_REPACK_DEFAULT
#define SUZU_REPACK_DEFAULT 0
#endif

namespace suzu {

#ifdef SUZU_TEST_SCORE_ADMISSION
void wait_before_score_admission();
#endif

int count_perf_cores_from_metrics(const std::vector<int> & metrics, double ratio_threshold) {
    int max_v = 0;
    int valid = 0;
    for (int v : metrics) {
        if (v > 0) {
            valid++;
            if (v > max_v) max_v = v;
        }
    }
    if (valid == 0 || max_v <= 0) return 0;
    int perf = 0;
    for (int v : metrics) {
        if (v > 0 && static_cast<double>(v) >= static_cast<double>(max_v) * ratio_threshold) perf++;
    }
    return perf;
}

CpuTopology detect_cpu_topology() {
    CpuTopology topo;
    unsigned hw = std::thread::hardware_concurrency();
    topo.logical_cores = hw > 0 ? static_cast<int>(hw) : 4;

#if defined(__APPLE__)
    int p_cores = 0;
    size_t sz = sizeof(p_cores);
    if (sysctlbyname("hw.perflevel0.logicalcpu", &p_cores, &sz, nullptr, 0) == 0 && p_cores > 0) {
        topo.perf_cores = p_cores;
    } else {
        int phys = 0;
        sz = sizeof(phys);
        if (sysctlbyname("hw.physicalcpu", &phys, &sz, nullptr, 0) == 0 && phys > 0) {
            topo.perf_cores = phys;
        } else {
            topo.perf_cores = topo.logical_cores;
        }
    }
#elif defined(__linux__) || defined(__ANDROID__)
    long nconf = sysconf(_SC_NPROCESSORS_CONF);
    if (nconf > 0) topo.logical_cores = static_cast<int>(nconf);
    const int scan_n = std::min(topo.logical_cores, 128);
    auto read_sysfs_int = [](const std::string & path) -> int {
        std::ifstream in(path);
        int v = 0;
        if (in >> v && v > 0) return v;
        return 0;
    };
    std::vector<int> caps;
    std::vector<int> freqs;
    caps.reserve((size_t)scan_n);
    freqs.reserve((size_t)scan_n);
    for (int i = 0; i < scan_n; i++) {
        std::string base = "/sys/devices/system/cpu/cpu" + std::to_string(i);
        caps.push_back(read_sysfs_int(base + "/cpu_capacity"));
        freqs.push_back(read_sysfs_int(base + "/cpufreq/cpuinfo_max_freq"));
    }
    // 优先用内核调度器算力权重 cpu_capacity（兼容天玑全大核等芯片），读不到时退回最高频率
    int p_cap = count_perf_cores_from_metrics(caps, 0.50);
    if (p_cap > 0) {
        topo.perf_cores = p_cap;
    } else {
        int p_freq = count_perf_cores_from_metrics(freqs, 0.75);
        if (p_freq > 0) {
            topo.perf_cores = p_freq;
        } else {
            topo.perf_cores = std::clamp(topo.logical_cores / 2, 2, 4);
        }
    }
#elif defined(_WIN32)
    DWORD len = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &len);
    if (len > 0) {
        std::vector<unsigned char> buf(len);
        if (GetLogicalProcessorInformationEx(
                RelationProcessorCore, reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data()), &len)) {
            std::vector<int> effs;
            size_t off = 0;
            while (off < len) {
                auto * info = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data() + off);
                if (info->Size == 0) break;
                if (info->Relationship == RelationProcessorCore) {
                    // EfficiencyClass 越大性能越高，加 1 避免 0 被当成无效值
                    effs.push_back(static_cast<int>(info->Processor.EfficiencyClass) + 1);
                }
                off += info->Size;
            }
            int p_win = count_perf_cores_from_metrics(effs, 0.75);
            if (p_win > 0) topo.perf_cores = p_win;
        }
    }
    if (topo.perf_cores <= 0) topo.perf_cores = topo.logical_cores;
#else
    topo.perf_cores = topo.logical_cores;
#endif
    if (topo.perf_cores <= 0) topo.perf_cores = topo.logical_cores;
    if (topo.perf_cores > topo.logical_cores) topo.perf_cores = topo.logical_cores;
    return topo;
}

DefaultThreadPlan default_thread_plan(const CpuTopology & topo, bool is_mobile) {
    const int logical = std::max(1, topo.logical_cores);
    if (logical == 1) return {1, 1};
    const int perf = topo.perf_cores > 0 ? std::min(topo.perf_cores, logical) : logical;
    // 移动端留一颗大核给宿主与输入法 UI 线程，桌面端直接按性能核数封顶 6 线程
    int target = is_mobile ? (perf - 1) : perf;
    target = std::clamp(target, 2, 6);
    if (target > logical - 1) target = std::max(1, logical - 1);
    const int small_cap = is_mobile ? 3 : 4;
    return {target, std::min(target, small_cap)};
}

DefaultThreadPlan default_thread_plan() {
    static const DefaultThreadPlan plan = []() {
#if defined(__ANDROID__)
        constexpr bool kMobile = true;
#else
        constexpr bool kMobile = false;
#endif
        return default_thread_plan(detect_cpu_topology(), kMobile);
    }();
    return plan;
}

int default_inference_threads() {
    return default_thread_plan().n_threads;
}

constexpr double kOovScore = -1e12;   // 低于 Lua 端的有效分下限（-1e9）

namespace {

constexpr int kWarmJobs = 8;   // 预热期最多这么多个任务：GPU 管线按批次形状首次编译，开头几种形状各慢一次（ime-185）
constexpr double kRetryFailedLoadMs = 30000;   // 同一配置加载失败后，30 秒内不再重试（避免每次按键都去读盘）
constexpr int kCandidateMaxChars = 32;   // 评分深度：候选最多打分的字数（ime-113：12 改 32，长句 Top-1 提高约 9 个百分点）
constexpr int kNoContextMinChars = 6;   // 上文不足 2 个字时，最长候选至少这么多字才打分，上文只用开头标记（ime-116：短词没有上文时模型不如词频，整句仍有句内搭配可用）
constexpr int kContextSlots = 2;
constexpr int kLatticeWindowStep = 8;           // 词图前文窗口每次滑动的字数（见 run_lattice 的 make_prefix）               // 第一阶段与第二阶段的上文各占一条
constexpr size_t kGenMaxWords = 4000;          // 生成时一次输入最多考虑的词（按词频取前面的），防止极端输入拖慢
constexpr int kGenMinChars = 2, kGenMaxChars = 3;

// 生成任务的结果在缓存里的存法：[词条下标, 分数, 词条下标, 分数, …]，按分数降序
std::vector<double> top_k_flat(const std::vector<double> & sc, int k) {
    std::vector<int> idx;
    for (size_t i = 0; i < sc.size(); i++) if (sc[i] > SuzuModel::kNotReached / 2) idx.push_back((int)i);
    size_t n = std::min(idx.size(), (size_t)std::max(0, k));
    std::partial_sort(idx.begin(), idx.begin() + (long)n, idx.end(), [&](int a, int b) { return sc[a] > sc[b]; });
    std::vector<double> out;
    for (size_t j = 0; j < n; j++) { out.push_back(idx[j]); out.push_back(sc[idx[j]]); }
    return out;
}

// 实际加载的模型组（权重为 0 的模型不在其中）；只改 (0, 1) 之间的权重时不变，组合即时换权重
std::string plan_key(const EngineConfig & c) {
    const ModelPlan p = model_plan(c);
    if (!p.fused) return p.model + '\t' + p.vocab;
    return p.model + '\t' + p.vocab + '\t' + p.model_b + '\t' + p.vocab_b + '\t' + std::to_string(c.fusion_schedule);
}

bool load_affecting_changed(const EngineConfig & a, const EngineConfig & b) {
    return plan_key(a) != plan_key(b) || a.n_threads != b.n_threads ||
           a.small_batch_threads != b.small_batch_threads ||
           a.context_chars != b.context_chars || a.max_candidates != b.max_candidates || a.repack != b.repack ||
           a.poll != b.poll || a.identify_model != b.identify_model ||
           a.lexicon_dir.empty() != b.lexicon_dir.empty() || a.gen_beam != b.gen_beam ||   // 词典目录换成另一个不在此列：只重读词典
           a.hw_accel != b.hw_accel;
}

// 状态 JSON 里的字符串（路径）：只转义引号、反斜杠与控制字符
std::string json_quote(const std::string & s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    return o + "\"";
}

void quiet_llama_log() {
    // llama.cpp 默认把每次加载的细节打到 stderr：只留错误
    llama_log_set([](ggml_log_level lvl, const char * text, void *) {
        if (lvl == GGML_LOG_LEVEL_ERROR) fputs(text, stderr);
    }, nullptr);
}

}  // namespace

const char * score_reason(ScoreStatus s) {
    switch (s) {
        case ScoreStatus::Ok: return "";
        case ScoreStatus::NoModel: return "no_model";
        case ScoreStatus::Loading: return "loading";
        case ScoreStatus::Disabled: return "off";
        case ScoreStatus::NoContext: return "no_context";
        case ScoreStatus::FewCandidates: return "few_candidates";
        case ScoreStatus::Timeout: return "timeout";
        case ScoreStatus::Error: return "error";
        case ScoreStatus::NoLexicon: return "no_lexicon";
        case ScoreStatus::NotApplicable: return "not_applicable";
        case ScoreStatus::Busy: return "busy";
        case ScoreStatus::Fault: return "fault";
    }
    return "error";
}

namespace {
WaitOutcome wait_outcome(ScoreStatus s) {
    if (s == ScoreStatus::Ok) return WaitOutcome::Ok;
    if (s == ScoreStatus::Timeout) return WaitOutcome::Timeout;
    return WaitOutcome::Other;
}
}  // namespace

const char * state_name(EngineState s) {
    switch (s) {
        case EngineState::Idle: return "idle";
        case EngineState::Loading: return "loading";
        case EngineState::Ready: return "ready";
        case EngineState::Failed: return "failed";
        case EngineState::Disabled: return "off";
    }
    return "idle";
}

ModelPlan model_plan(const EngineConfig & cfg) {
    ModelPlan p;
    const bool has_b = !cfg.model_b_path.empty() && !cfg.vocab_b_path.empty();
    if (has_b && cfg.weight_a <= 0.0) {
        p.model = cfg.model_b_path;
        p.vocab = cfg.vocab_b_path;
        return p;
    }
    p.model = cfg.model_path;
    p.vocab = cfg.vocab_path;
    if (has_b && cfg.weight_a < 1.0) {
        p.fused = true;
        p.model_b = cfg.model_b_path;
        p.vocab_b = cfg.vocab_b_path;
    }
    return p;
}

struct Engine::ScoreJob {
    TokenSeq ctx;
    std::vector<TokenSeq> cand_tokens;
    std::vector<std::string> cands;
    std::string key;
    Clock::time_point submitted;
    std::condition_variable done_cv;
    bool done = false;
    bool abandoned = false;    // 等待方已超时返回
    bool async = false;        // 主动异步提交，仍需完成并通知补刷
    bool ok = false;
    std::vector<double> scores;
    bool is_lattice = false;
    Lattice lattice;
    int ctx_mode = 1;                  // 英文边之后的上文处理（MixedOptions::ctx_mode）
    Token punct_token = kUnkToken;     // ctx_mode = 2 时占位用的逗号
    std::string lex_key;
    std::string lattice_snap_key;
    std::vector<std::string> lattice_texts;
    Clock::time_point t0;      // 调用方开始等待的时刻
    std::vector<char> oov;     // 打分：含词表外字的候选
    // 生成任务
    bool gen = false;
    int beam = 0, k = 0;
    std::shared_ptr<const Vocab> vocab;   // 生成：把词条编号还原成词
    std::shared_ptr<ScoreJob> partner;    // 打分任务捎带的生成任务：两者共用一次解码，一起完成
    std::shared_ptr<ScoreJob> follow_up;  // 混输词图捎带的纯拼音基线词图：主任务唤醒后紧接着算完再发补刷
    int miss_kind = -1;        // 工作线程开始处理时判定的归因（上文真没命中时才计数）
    int est_decodes = 0;       // 打分：候选解码次数（最长候选的字数减一，前缀树逐层一次）
    int est_tokens = 0;        // 打分：送进模型的候选词元数（前缀树里有子节点的节点数）
    double est_ms = 0;         // 入队时按基线估的候选解码耗时，0 = 没有基线
    double weight_a = 1.0;     // 组合推理：提交时的权重与它的代次（工作线程按它设置组合，代次过期的结果不进缓存）
    uint64_t wgen = 0;
    bool background = false;   // 可放弃的后台打分（光标换词）：排在前台任务之后，不发补刷，可整批撤掉
    // 纠错任务（同时标 is_lattice：调度与抢占按词图任务处理）
    bool is_typo = false;
    std::shared_ptr<const TypoLattice> typo_lat;
    int beam_corr = 1;
    TokenSeq typo_head;   // 调用方给的首位（编码后）；空 = 不算 head_margin
    TypoResult typo_out;
};

struct Engine::PendingGpuSwap {
    uint64_t gen = 0;
    std::shared_ptr<Scorer> model;
    FusedModel * fused = nullptr;
    std::vector<PoolEntry> pool;
    HwAccelState accel;
    bool ok = false;   // true = 切到 GPU；false = 加载失败或比 CPU 慢，只更新 hw_ 原因
};

namespace {
constexpr size_t kPrepTrack = 8;          // 记最近几段上文的准备状态
constexpr double kOtherCtxWindowMs = 3000; // 这段时间内有过别的预解码请求：算 other_ctx
constexpr double kLateWindowMs = 2000;     // 任务之后这段时间内才到的同一段上文的预解码：算 late
constexpr double kMissLogIntervalMs = 600000;   // 归因计数写进日志的最短间隔
}  // namespace

Engine::Engine() {
    cfg_.repack = SUZU_REPACK_DEFAULT != 0;
}

Engine::~Engine() { shutdown(); }

EngineConfig Engine::config() const {
    std::lock_guard<std::mutex> lk(mu_);
    return cfg_;
}

void Engine::set_config(const EngineConfig & cfg) {
    std::lock_guard<std::mutex> lk(mu_);
    bool reload = load_affecting_changed(cfg, cfg_);
    bool relex = !reload && (cfg.lexicon_dir != cfg_.lexicon_dir || cfg.lexicon_user_dir != cfg_.lexicon_user_dir);
    // 组合不变、只改权重：不重新加载，旧权重算出的结果作废（任务按提交时的权重算，代次不符的不进缓存）
    const bool reweight = !reload && model_plan(cfg).fused && cfg.weight_a != cfg_.weight_a;
    const std::string old_lex_dir = cfg_.lexicon_dir, old_lex_user_dir = cfg_.lexicon_user_dir;
    cfg_ = cfg;
    if (reweight) {
        weights_gen_++;
        cache_.clear();
        lattice_snap_cache_.clear();
        lattice_snap_ctx_.clear();
        log_event("fusion weight_a=%.3f", cfg_.weight_a);
    }
    if (relex && worker_running_) {
        lexicon_.reset();            // 旧词典的词不属于新方案：立即撤回，新索引读完后再发布
        lex_base_.reset();
        lex_bindings_.clear();
        lex_base_sig_.clear();
        relex_requested_ = true;
    }
    if (reload) {
        cfg_gen_++;
        gpu_cancel_.store(true, std::memory_order_relaxed);
        pending_gpu_.reset();
        // 换模型时保留 lex_base_ 与 lex_bindings_，新模型就绪后在同一代文本索引上直接重绑或复用视图
        // 调用方立即看到“未就绪”；真正的释放在工作线程上做
        vocab_.reset();
        lexicon_.reset();
        cache_.clear();
        if (state_ != EngineState::Disabled) state_ = EngineState::Idle;
        if (worker_running_) unload_requested_ = true;
        last_prepared_.clear();
        clear_prep_track_locked();
    }
    cv_.notify_all();   // 空闲时限可能变了：让工作线程重算
}

// 候选生成读哪些文件：规则见 lexicon/lexicon_sources.h（附加词库只读 enabled.txt 里启用的，不读 .ref.yaml 原稿）
static std::vector<std::string> lexicon_files(const std::string & dir, const std::string & user_dir) {
    return lexicon_source_files(dir, user_dir);
}

// 各文件的路径、大小与修改时间；不存在的文件记为 -
static std::string lexicon_signature(const std::string & dir, const std::string & user_dir) {
    std::string sig;
    for (const std::string & f : lexicon_files(dir, user_dir)) {
        std::error_code e1, e2;
        auto size = std::filesystem::file_size(f, e1);
        auto mtime = std::filesystem::last_write_time(f, e2);
        sig += f;
        sig += '\t';
        if (e1 || e2) sig += "-";
        else sig += std::to_string((unsigned long long)size) + "," + std::to_string((long long)mtime.time_since_epoch().count());
        sig += '\n';
    }
    return sig;
}

void Engine::refresh_lexicon() {
    EngineConfig c = config();
    set_lexicon_dir(c.lexicon_dir, c.lexicon_user_dir);
}

void Engine::set_lexicon_dir(const std::string & dir, const std::string & user_dir) {
    EngineConfig c = config();
    if (c.lexicon_dir != dir || c.lexicon_user_dir != user_dir) {
        c.lexicon_dir = dir;
        c.lexicon_user_dir = user_dir;
        set_config(c);
        return;
    }
    // 目录没变。输入法每次初始化都会再下发一次目录名，绝大多数时候文件没动：只做几次 stat。
    // 没读过词典（模型未加载、未开生成）时不用管，之后加载时读到的就是当前的文件
    if (dir.empty()) return;
    std::string sig = lexicon_signature(dir, user_dir);
    std::lock_guard<std::mutex> lk(mu_);
    if (!worker_running_ || lexicon_sig_.empty() || sig == lexicon_sig_ || cfg_.lexicon_dir != dir ||
        cfg_.lexicon_user_dir != user_dir)
        return;
    log_event("lexicon files changed: rereading");
    relex_requested_ = true;
    cv_.notify_all();
}

void Engine::set_enabled(bool on) {
    std::lock_guard<std::mutex> lk(mu_);
    if (enabled_ == on) {
        // 已开启但模型没在内存里（空闲卸载后的待机）：再“开启”一次 = 立刻加载，徽标点待机就是走这里
        if (on) { request_load_locked(); cv_.notify_all(); }
        return;
    }
    enabled_ = on;
    if (!on) {
        gpu_cancel_.store(true, std::memory_order_relaxed);
        pending_gpu_.reset();
        vocab_.reset();
        cache_.clear();
        lattice_snap_cache_.clear();
        lattice_snap_ctx_.clear();
        last_prepared_.clear();
        clear_prep_track_locked();
        state_ = EngineState::Disabled;
        if (worker_running_) unload_requested_ = true;
        log_event("disabled");
    } else {
        state_ = EngineState::Idle;
        log_event("enabled");
        request_load_locked();   // 手动开启 = 马上要用：立刻开始加载
    }
    cv_.notify_all();
}

bool Engine::enabled() const {
    std::lock_guard<std::mutex> lk(mu_);
    return enabled_;
}

void Engine::ensure_worker_locked() {
    if (worker_running_ || worker_abandoned_) return;
    static bool log_quieted = false;
    if (!log_quieted) { log_quieted = true; quiet_llama_log(); }
    stop_ = false;
    worker_running_ = true;
    worker_exited_ = false;
    worker_ = std::thread([this] { worker_main(); });
}

void Engine::request_load_locked() {
    if (!enabled_) return;
    if (state_ == EngineState::Ready || state_ == EngineState::Loading) return;
    {
        const ModelPlan plan = model_plan(cfg_);
        if (plan.model.empty() || plan.vocab.empty()) return;
    }
    if (state_ == EngineState::Failed && failed_gen_ == cfg_gen_ && now_ms() - failed_at_ms_ < kRetryFailedLoadMs) return;
    state_ = EngineState::Loading;
    load_requested_ = true;
    ensure_worker_locked();
    cv_.notify_all();
}

int Engine::word_weight(const std::string & word) const {
    sync_wait_lexicon();
    std::shared_ptr<const LexiconSnapshot> lex;
    {
        std::lock_guard<std::mutex> lk(mu_);
        lex = lexicon_;
    }
    if (!lex) return -1;
    return lex->word_weight(word);
}

std::vector<std::string> Engine::homophones(const std::string & word, size_t max) const {
    sync_wait_lexicon();
    std::shared_ptr<const LexiconSnapshot> lex;
    {
        std::lock_guard<std::mutex> lk(mu_);
        lex = lexicon_;
    }
    if (!lex) return {};
    return lex->homophones(word, max);
}

void Engine::touch() {
    std::lock_guard<std::mutex> lk(mu_);
    last_use_ms_ = now_ms();
}

bool Engine::is_ready() const {
    std::lock_guard<std::mutex> lk(mu_);
    return state_ == EngineState::Ready;
}

EngineState Engine::state() const {
    std::lock_guard<std::mutex> lk(mu_);
    return state_;
}

EngineStats Engine::stats() const {
    std::lock_guard<std::mutex> lk(mu_);
    EngineStats s = stats_;
    s.warm_timeouts = warm_timeouts_.load(std::memory_order_relaxed);
    return s;
}

ModelIdentity Engine::model_identity() const {
    std::lock_guard<std::mutex> lk(mu_);
    return state_ == EngineState::Ready ? identity_ : ModelIdentity{};
}

std::string Engine::status_fields() const {
    std::lock_guard<std::mutex> lk(mu_);
    char b[320];
    snprintf(b, sizeof b,
             "\"loaded\":%s,\"student\":true,\"state\":\"%s\",\"enabled\":%s,\"threads\":%d,\"max_candidates\":%d,"
             "\"idle_unload_sec\":%d,\"repack\":%s,\"poll\":%d,",
             state_ == EngineState::Ready ? "true" : "false", state_name(state_), enabled_ ? "true" : "false",
             cfg_.n_threads, cfg_.max_candidates, cfg_.idle_unload_sec, cfg_.repack ? "true" : "false", cfg_.poll);
    std::string s = std::string(b);
    if (model_plan(cfg_).fused) {
        char f[96];
        std::snprintf(f, sizeof f, "\"fusion_weight_a\":%.4f,\"fusion_schedule\":%d,", cfg_.weight_a, cfg_.fusion_schedule);
        s += f;
    }
    if (hw_.requested) {
        char h[160];
        std::snprintf(h, sizeof h, "\"hw_accel\":{\"active\":%s,\"warmup_ms\":%.0f,\"gpu_ms\":%.2f,\"cpu_ms\":%.2f,",
                      // 只有模型就绪时才算在用：卸载是异步的，模型释放到 hw_ 清掉之间可能有短暂空档
                      hw_.active && state_ == EngineState::Ready ? "true" : "false", hw_.warmup_ms, hw_.gpu_ms,
                      hw_.cpu_ms);
        s += h;
        s += "\"device\":" + json_quote(hw_.device) + ",\"reason\":" + json_quote(hw_.reason) + "},";
    }
    return s + stats_.json();
}

static bool sync_ai();

bool Engine::prepare(const std::string & context) {
    std::shared_ptr<const Vocab> vocab;
    int chars;
    {
        std::lock_guard<std::mutex> lk(mu_);
        last_use_ms_ = now_ms();
        if (!enabled_) return false;
        if (fault_ || paused_locked()) return false;   // 熔断器让出 CPU：预解码也停
        if (state_ != EngineState::Ready) { request_load_locked(); return false; }
        vocab = vocab_;
        chars = cfg_.context_chars;
    }
    TokenSeq ctx = vocab->encode_context(context, chars);
    if (ctx.empty()) return false;
    std::lock_guard<std::mutex> lk(mu_);
    if (state_ != EngineState::Ready || vocab_ != vocab) return false;   // 分词期间换了词表：词元不属于现在的模型
    stats_.prepares++;
    const double t = now_ms();
    for (auto it = miss_recent_.begin(); it != miss_recent_.end(); ++it) {
        if (it->second == ctx && t - it->first <= kLateWindowMs) {
            stats_.ctx_miss_late++;
            miss_recent_.erase(it);
            break;
        }
    }
    if (ctx == last_prepared_) { track_prep_locked(ctx, kPrepDone, t); return true; }
    if (prepare_pending_ && ctx == prepare_ctx_) { track_prep_locked(ctx, kPrepPending, t); return true; }
    if (prepare_pending_) track_prep_locked(prepare_ctx_, kPrepReplaced, t);   // 还没轮到就被新的上文顶掉
    track_prep_locked(ctx, kPrepPending, t);
    prepare_ctx_ = std::move(ctx);
    prepare_pending_ = true;
    cv_.notify_all();
    if (sync_ai()) {
        // 只用于回放测试：等工作线程做完这次预解码（最多 10 秒）
        for (int i = 0; i < 10000 && prepare_pending_ && state_ == EngineState::Ready; ++i) {
            mu_.unlock();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            mu_.lock();
        }
    }
    return true;
}

void Engine::track_prep_locked(const TokenSeq & ctx, PrepState state, double t_ms, bool by_job) {
    for (auto it = prep_recent_.begin(); it != prep_recent_.end(); ++it) {
        if (it->ctx == ctx) {
            // 已有记录：预解码请求的记录不因任务算过同一段上文而改成 by_job，时刻也保留请求到达时的值。
            // 否则任务算完会把旧请求“刷新”成刚发生，紧接着打另一段上文就被误计为 other_ctx
            const bool keep_request = by_job && !it->by_job;
            PrepRec r{ctx, keep_request ? it->t_ms : t_ms, state, by_job && it->by_job};
            prep_recent_.erase(it);
            prep_recent_.push_back(std::move(r));
            return;
        }
    }
    prep_recent_.push_back(PrepRec{ctx, t_ms, state, by_job});
    while (prep_recent_.size() > kPrepTrack) prep_recent_.pop_front();
}

int Engine::classify_miss_locked(const TokenSeq & ctx, double t_ms) const {
    for (auto it = prep_recent_.rbegin(); it != prep_recent_.rend(); ++it) {
        if (it->ctx != ctx) continue;
        switch (it->state) {
            case kPrepPending: return EngineStats::kMissQueued;     // 同一段上文的预解码还在排队，被任务抢先
            case kPrepReplaced: return EngineStats::kMissReplaced;  // 没轮到执行就被更新的请求顶掉
            default: return EngineStats::kMissEvicted;              // 准备好（或算过）了，槽位后来又被改写
        }
    }
    for (const auto & r : prep_recent_)
        if (!r.by_job && t_ms - r.t_ms <= kOtherCtxWindowMs) return EngineStats::kMissOtherCtx;   // 准备的是另一段上文
    return EngineStats::kMissNoPrepare;
}

void Engine::clear_prep_track_locked() {
    prep_recent_.clear();
    miss_recent_.clear();
}

// 回放与冒烟测试用：环境变量 SUZU_SYNC_AI=1 时，所有请求都等到算完（时限当作 10 分钟），
// 结果与机器快慢、负载无关，回放可以不按真人节奏等待。正常使用不设置。
// 预解码也等到算完再返回：否则后台预解码与前台打分可能拼进同一批计算，分数有微小漂移，分数接近的候选会换位。
static bool sync_ai() {
    static const bool sync = [] {
        const char * v = std::getenv("SUZU_SYNC_AI");
        return v && *v && *v != '0';
    }();
    return sync;
}

void Engine::sync_wait_lexicon() const {
    if (!sync_ai()) return;
    std::unique_lock<std::mutex> lk(mu_);
    for (int i = 0; i < 10000 && !lexicon_ && !cfg_.lexicon_dir.empty() &&
                    (state_ == EngineState::Ready || state_ == EngineState::Loading);
         ++i) {
        lk.unlock();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        lk.lock();
    }
}

static double effective_budget(double budget_ms) { return sync_ai() ? 600000.0 : budget_ms; }

// ---- 打分与生成都分两段：begin_* 在调用方线程上分词、查缓存、入队，不等待；finish_* 等到截止时刻并填写结果。
// begin_* 返回 nullptr 表示结果已经确定（失败或缓存命中），不必等待。score、generate、score_gen 共用这两段。

void Engine::wait_job(std::unique_lock<std::mutex> & lk, const std::shared_ptr<ScoreJob> & job, Clock::time_point deadline,
                      double budget_ms) {
    auto pred = [&] { return job->done; };
    if (budget_ms > 0) job->done_cv.wait_until(lk, deadline, pred);
    else job->done_cv.wait(lk, pred);
}

std::shared_ptr<Engine::ScoreJob> Engine::begin_score(const std::string & context, const std::vector<std::string> & cands,
                                                      Clock::time_point t0, ScoreResult * res, bool enqueue,
                                                      bool background, bool async) {
    std::shared_ptr<const Vocab> vocab;
    int chars, max_cands;
    {
        std::lock_guard<std::mutex> lk(mu_);
        stats_.requests++;
        last_use_ms_ = now_ms();
        if (!enabled_) { stats_.skip_off++; res->status = ScoreStatus::Disabled; return nullptr; }
        if (fault_) { stats_.skip_fault++; res->status = ScoreStatus::Fault; return nullptr; }
        if (paused_locked()) { stats_.skip_busy++; res->status = ScoreStatus::Busy; return nullptr; }
        if (cands.size() < 2) { stats_.few_candidates++; res->status = ScoreStatus::FewCandidates; return nullptr; }
        if (state_ != EngineState::Ready) {
            request_load_locked();
            if (state_ == EngineState::Loading) { stats_.skip_loading++; res->status = ScoreStatus::Loading; }
            else { stats_.skip_no_model++; res->status = ScoreStatus::NoModel; }
            return nullptr;
        }
        vocab = vocab_;
        chars = cfg_.context_chars;
        max_cands = cfg_.max_candidates;
    }

    // 分词在锁外做（词表是只读的共享对象）
    auto job = std::make_shared<ScoreJob>();
    job->t0 = t0;
    job->background = background;
    job->ctx = vocab->encode_context(context, chars);
    job->cands.assign(cands.begin(), cands.begin() + (long)std::min(cands.size(), (size_t)max_cands));
    for (auto & c : job->cands) job->cand_tokens.push_back(vocab->encode_candidate(c));
    {
        // 与 SuzuModel::score 的前缀树一致：每一层送进模型的是还有后续字的前缀，共享前缀只算一次
        std::set<TokenSeq> prefixes;
        for (const auto & t : job->cand_tokens) {
            const int n = std::min((int)t.size(), kCandidateMaxChars);
            job->est_decodes = std::max(job->est_decodes, n - 1);
            for (int len = 1; len < n; len++) prefixes.emplace(t.begin(), t.begin() + len);
        }
        job->est_tokens = (int)prefixes.size();
    }
    res->cands = job->cands;
    if (job->ctx.empty()) {
        int longest = 0;
        for (const auto & c : job->cands) {
            int n = 0;
            for (unsigned char ch : c) n += (ch & 0xC0) != 0x80;
            longest = std::max(longest, n);
        }
        if (longest >= kNoContextMinChars) {
            job->ctx = vocab->encode(context);
            job->ctx.insert(job->ctx.begin(), kBosToken);
        }
    }
    // 含词表外字（编成 <unk>）的候选：模型分不可信。<unk> 在训练语料里很常见，单个 <unk> 的对数概率远高于
    // 任何真实的词，生僻字候选会因此排到首位。这类候选记为无效分，由 Lua 排到同组末尾。
    job->oov.assign(job->cand_tokens.size(), 0);
    for (size_t i = 0; i < job->oov.size(); i++)
        for (Token t : job->cand_tokens[i]) if (vocab->is_unknown(t)) { job->oov[i] = 1; break; }

#ifdef SUZU_TEST_SCORE_ADMISSION
    wait_before_score_admission();
#endif
    std::lock_guard<std::mutex> lk(mu_);
    // 锁外分词期间换了组合：词元按旧词表编号，不能交给新模型，也不能按它查缓存
    if (vocab_ != vocab) { stats_.skip_loading++; res->status = ScoreStatus::Loading; return nullptr; }
    if (job->ctx.empty()) { stats_.no_context++; res->status = ScoreStatus::NoContext; return nullptr; }
    job->weight_a = cfg_.weight_a;
    job->wgen = weights_gen_;
    job->key = ResultCache::make_key(job->ctx, job->cands);
    if (cache_.get(job->key, &res->scores)) {
        stats_.ok++;
        stats_.cache_hits++;
        stats_.wait_ms.add(ms_between(t0, Clock::now()));
        mark_oov(*job, &res->scores);
        res->status = ScoreStatus::Ok;
        res->cache_hit = true;
        return nullptr;
    }
    if (state_ != EngineState::Ready) { stats_.skip_loading++; res->status = ScoreStatus::Loading; return nullptr; }
    job->submitted = Clock::now();
    // 每层词元少时耗时由解码次数决定，每层词元多时由词元数决定，取两者中大的
    job->est_ms = std::max(decode_ms_base_ * job->est_decodes, token_ms_base_ * job->est_tokens);
    if (async) {
        // 与缓存检查共用同一把锁，排队及执行中的请求都要去重。
        auto same = [&](const auto & other) {
            return other && other->async && other->wgen == job->wgen && other->key == job->key;
        };
        if (same(running_async_) || std::any_of(score_queue_.begin(), score_queue_.end(), same)) {
            res->status = ScoreStatus::Timeout;
            return nullptr;
        }
        if (!enqueue || score_queue_.size() >= 8) {
            res->status = ScoreStatus::Busy;
            return nullptr;
        }
        job->async = true;
    }
    if (enqueue) {
        push_job_locked(job);
        cv_.notify_all();
    }
    return job;
}

void Engine::finish_score(const std::shared_ptr<ScoreJob> & job, Clock::time_point deadline, double budget_ms,
                          ScoreResult * res) {
    std::unique_lock<std::mutex> lk(mu_);
    wait_job(lk, job, deadline, budget_ms);
    double waited = ms_between(job->t0, Clock::now());
    stats_.wait_ms.add(waited);
    if (!job->done) {
        job->abandoned = true;
        stats_.skip_timeout++;
        res->status = ScoreStatus::Timeout;
        res->over_budget = job->est_ms > budget_ms;
        if (res->over_budget) stats_.over_budget++;
        log_event("score timeout wait=%.1f budget=%.0f est=%.1f(%d tok, %d decodes) queue=%zu", waited, budget_ms,
                  job->est_ms, job->est_tokens, job->est_decodes, score_queue_.size());
        return;
    }
    if (!job->ok) { stats_.skip_error++; res->status = ScoreStatus::Error; return; }
    stats_.ok++;
    res->scores = job->scores;
    mark_oov(*job, &res->scores);
    res->status = ScoreStatus::Ok;
}

void Engine::mark_oov(const ScoreJob & job, std::vector<double> * sc) {
    for (size_t i = 0; i < sc->size() && i < job.oov.size(); i++) if (job.oov[i]) (*sc)[i] = kOovScore;
}

void Engine::fill_generated(const ScoreJob & job, const std::vector<double> & flat, GenResult * res) {
    for (size_t j = 0; j + 1 < flat.size(); j += 2) {
        size_t i = (size_t)flat[j];
        if (i >= job.cand_tokens.size()) continue;
        std::string w;
        for (Token t : job.cand_tokens[i]) w += job.vocab->piece(t);
        res->words.push_back(std::move(w));
        res->scores.push_back(flat[j + 1]);
        res->ranks.push_back((int)i + 1);
    }
}

std::shared_ptr<Engine::ScoreJob> Engine::begin_generate(const std::string & context, const std::string & input, int k,
                                                         Clock::time_point t0, GenResult * res, bool enqueue) {
    std::shared_ptr<const Vocab> vocab;
    std::shared_ptr<const LexiconSnapshot> lex;
    int chars, beam;
    {
        std::lock_guard<std::mutex> lk(mu_);
        stats_.gen_requests++;
        last_use_ms_ = now_ms();
        if (!enabled_) { res->status = ScoreStatus::Disabled; return nullptr; }
        if (fault_) { res->status = ScoreStatus::Fault; return nullptr; }
        if (paused_locked()) { res->status = ScoreStatus::Busy; return nullptr; }
        if (state_ != EngineState::Ready) {
            request_load_locked();
            res->status = state_ == EngineState::Loading ? ScoreStatus::Loading : ScoreStatus::NoModel;
            return nullptr;
        }
        vocab = vocab_;
        lex = lexicon_;
        chars = cfg_.context_chars;
        beam = cfg_.gen_beam;
    }
    if (!lex || beam <= 0) { res->status = ScoreStatus::NoLexicon; return nullptr; }

    // 切分与匹配在锁外做（不可变快照只读）
    bool full = false;
    auto segs = lex->segment(input, &full);
    if (full || segs.empty()) { res->status = ScoreStatus::NotApplicable; return nullptr; }
    std::vector<uint32_t> entries = lex->match(segs);
    res->matched = (int)entries.size();
    if (entries.empty()) { res->status = ScoreStatus::FewCandidates; return nullptr; }   // 只匹配到一个词也生成：它可能正是 Rime 没给的那个
    if (entries.size() > kGenMaxWords) entries.resize(kGenMaxWords);
    auto job = std::make_shared<ScoreJob>();
    job->t0 = t0;
    job->gen = true;
    job->beam = beam;
    job->k = std::max(1, k);
    job->vocab = vocab;
    job->ctx = vocab->encode_context(context, chars);
    for (uint32_t e : entries) {
        TokenSeq t;
        if (lex->encode(e, &t)) job->cand_tokens.push_back(std::move(t));
    }
    if (job->cand_tokens.empty()) { res->status = ScoreStatus::FewCandidates; return nullptr; }

    std::lock_guard<std::mutex> lk(mu_);
    if (vocab_ != vocab || lexicon_ != lex) { res->status = ScoreStatus::Loading; return nullptr; }
    if (job->ctx.empty()) { res->status = ScoreStatus::NoContext; return nullptr; }
    job->weight_a = cfg_.weight_a;
    job->wgen = weights_gen_;
    // 缓存的值是词条在这份快照匹配结果里的下标：键里必须带快照的 cache_key（索引代次 + 视图编号）
    job->key = ResultCache::make_key(job->ctx, {"\x01gen", input, std::to_string(beam), std::to_string(job->k),
                                                lex->cache_key()});
    std::vector<double> flat;
    if (cache_.get(job->key, &flat)) {
        stats_.gen_ok++;
        fill_generated(*job, flat, res);
        res->status = ScoreStatus::Ok;
        res->cache_hit = true;
        return nullptr;
    }
    if (state_ != EngineState::Ready) { res->status = ScoreStatus::Loading; return nullptr; }
    job->submitted = Clock::now();
    if (enqueue) {
        push_job_locked(job);
        cv_.notify_all();
    }
    return job;
}

void Engine::finish_generate(const std::shared_ptr<ScoreJob> & job, Clock::time_point deadline, double budget_ms,
                             GenResult * res) {
    std::unique_lock<std::mutex> lk(mu_);
    wait_job(lk, job, deadline, budget_ms);
    if (!job->done) {
        job->abandoned = true;
        stats_.gen_timeout++;
        res->status = ScoreStatus::Timeout;
        return;
    }
    if (!job->ok) { res->status = ScoreStatus::Error; return; }
    stats_.gen_ok++;
    fill_generated(*job, job->scores, res);
    res->status = ScoreStatus::Ok;
}

ScoreResult Engine::score(const std::string & context, const std::vector<std::string> & cands, double budget_ms) {
    budget_ms = effective_budget(budget_ms);
    const Clock::time_point t0 = Clock::now();
    ScoreResult res;
    auto job = begin_score(context, cands, t0, &res);
    if (job) finish_score(job, t0 + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double, std::milli>(budget_ms)),
                          budget_ms, &res);
    notify_wait(res.over_budget ? WaitOutcome::Deferred : wait_outcome(res.status));
    return res;
}

ScoreResult Engine::score_async(const std::string & context, const std::vector<std::string> & cands, bool submit) {
    ScoreResult res;
    if (begin_score(context, cands, Clock::now(), &res, submit, false, true)) {
        res.status = ScoreStatus::Timeout;  // Pending，不等待也不计入熔断
    }
    return res;
}

ScoreResult Engine::score_quiet(const std::string & context, const std::vector<std::string> & cands, double budget_ms) {
    budget_ms = effective_budget(budget_ms);
    const Clock::time_point t0 = Clock::now();
    ScoreResult res;
    auto job = begin_score(context, cands, t0, &res, true, true);
    if (job) finish_score(job, t0 + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double, std::milli>(budget_ms)),
                          budget_ms, &res);
    return res;
}

void Engine::drop_background_jobs() {
    std::lock_guard<std::mutex> lk(mu_);
    for (auto it = score_queue_.begin(); it != score_queue_.end();) {
        if (!(*it)->background) { ++it; continue; }
        fail_job_locked(**it);
        stats_.jobs_dropped++;
        it = score_queue_.erase(it);
    }
}

GenResult Engine::generate(const std::string & context, const std::string & input, int k, double budget_ms) {
    sync_wait_lexicon();
    budget_ms = effective_budget(budget_ms);
    const Clock::time_point t0 = Clock::now();
    GenResult res;
    auto job = begin_generate(context, input, k, t0, &res);
    if (job) finish_generate(job, t0 + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double, std::milli>(budget_ms)),
                             budget_ms, &res);
    notify_wait(wait_outcome(res.status));
    return res;
}

MixedResult Engine::mixed_decode(const std::string & context, const std::string & input, int beam,
                                 int max_homophones, double budget_ms, const MixedOptions & opt, WaitPolicy policy) {
    sync_wait_lexicon();
    budget_ms = effective_budget(budget_ms);
    MixedResult out;
    bool has_plain = false;
    double plain = 0.0;
    LatticeResult m = lattice_decode_impl(context, input, beam, max_homophones, budget_ms, 0, &opt, &has_plain, &plain);
    out.status = m.status;
    if (m.status == ScoreStatus::Ok) {
        out.texts = std::move(m.texts);
        out.scores = std::move(m.scores);
        out.has_plain = has_plain;
        out.plain = plain;
    }
    const WaitOutcome wo = (policy == WaitPolicy::AsyncRefresh && out.status == ScoreStatus::Timeout)
                               ? WaitOutcome::Deferred
                               : wait_outcome(out.status);
    notify_wait(wo);
    return out;
}

LatticeResult Engine::lattice_decode(const std::string & context, const std::string & input, int beam,
                                     int max_homophones, double budget_ms, int max_abbrev, WaitPolicy policy) {
    sync_wait_lexicon();
    budget_ms = effective_budget(budget_ms);
    LatticeResult res = lattice_decode_impl(context, input, beam, max_homophones, budget_ms, max_abbrev);
    const WaitOutcome wo = (policy == WaitPolicy::AsyncRefresh && res.status == ScoreStatus::Timeout)
                               ? WaitOutcome::Deferred
                               : wait_outcome(res.status);
    notify_wait(wo);
    return res;
}

LatticeResult Engine::lattice_decode_impl(const std::string & context, const std::string & input, int beam,
                                          int max_homophones, double budget_ms, int max_abbrev,
                                          const MixedOptions * mixed, bool * has_plain_out, double * plain_out) {
    const Clock::time_point t0 = Clock::now();
    const Clock::time_point deadline =
        t0 + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double, std::milli>(budget_ms));
    LatticeResult res;
    if (has_plain_out) *has_plain_out = false;
    if (plain_out) *plain_out = 0.0;
    if (beam <= 0 || input.empty()) {
        res.status = ScoreStatus::NotApplicable;
        return res;
    }
    beam = std::min(beam, 8);
    if (max_homophones <= 0) max_homophones = 7;

    std::shared_ptr<const Vocab> vocab;
    std::shared_ptr<const LexiconSnapshot> lex;
    int chars = 30;
    {
        std::lock_guard<std::mutex> lk(mu_);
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
        chars = cfg_.context_chars;
    }
    if (!lex || !vocab) { res.status = ScoreStatus::NoLexicon; return res; }
    const std::string lex_key = lex->cache_key();

    TokenSeq ctx = vocab->encode(context);
    if (chars > 0 && (int)ctx.size() > chars) ctx.erase(ctx.begin(), ctx.end() - chars);
    ctx.insert(ctx.begin(), kBosToken);

    std::string snap_key = input + "|" + std::to_string(beam) + "|" + std::to_string(max_homophones) + "|" +
                           std::to_string(max_abbrev);
    std::string lower_input;
    std::string plain_snap_key;
    const bool want_plain = mixed != nullptr && has_plain_out != nullptr && plain_out != nullptr;
    if (mixed) {
        char buf[200];
        std::snprintf(buf, sizeof(buf), "|mixed %.3f %.3f %.3f %.3f %.3f %d %d %d %.3f %d", mixed->dict_letter,
                      mixed->unk_letter, mixed->edge, mixed->cap_pinyin, mixed->case_variant, mixed->ctx_mode,
                      mixed->lower ? 1 : 0, mixed->lower_ambiguous ? 1 : 0, mixed->lower_extra, mixed->lower_min_len);
        snap_key += buf;
        if (want_plain) {
            lower_input = input;
            for (char & c : lower_input) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
            plain_snap_key = lower_input + "|1|" + std::to_string(max_homophones) + "|0";
        }
    }
    bool main_hit = false;
    bool plain_hit = false;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (vocab_ != vocab || lexicon_ != lex) { res.status = ScoreStatus::Loading; return res; }
        if (ctx == lattice_snap_ctx_ && lex_key == lattice_snap_lex_key_) {
            auto it = lattice_snap_cache_.find(snap_key);
            if (it != lattice_snap_cache_.end()) {
                res.texts = it->second.texts;
                res.scores = it->second.scores;
                res.status = ScoreStatus::Ok;
                res.cache_hit = true;
                main_hit = true;
            }
            if (want_plain) {
                auto pit = lattice_snap_cache_.find(plain_snap_key);
                if (pit != lattice_snap_cache_.end() && !pit->second.scores.empty()) {
                    *has_plain_out = true;
                    *plain_out = pit->second.scores[0];
                    plain_hit = true;
                }
            }
        }
    }
    if (main_hit && (!want_plain || plain_hit)) return res;

    if (main_hit && want_plain && !plain_hit) {
        const double left = budget_ms - ms_between(t0, Clock::now());
        if (left > 1) {
            LatticeResult p = lattice_decode_impl(context, lower_input, 1, max_homophones, left, 0);
            if (p.status == ScoreStatus::Ok && !p.scores.empty()) {
                *has_plain_out = true;
                *plain_out = p.scores[0];
            }
        }
        return res;
    }

    // 锁外构词图（不可变快照只读）
    Lattice lattice = mixed ? lex->mixed_lattice(input, max_homophones, max_abbrev, *mixed)
                            : lex->lattice(input, max_homophones, max_abbrev);
    if (lattice.empty()) { res.status = ScoreStatus::NotApplicable; return res; }

    auto job = std::make_shared<ScoreJob>();
    job->t0 = t0;
    job->is_lattice = true;
    job->ctx = ctx;
    job->beam = beam;
    job->lex_key = lex_key;
    job->lattice_snap_key = snap_key;
    job->lattice = std::move(lattice);
    if (mixed) {
        job->ctx_mode = mixed->ctx_mode;
        const TokenSeq comma = vocab->encode("，");
        if (comma.size() == 1) job->punct_token = comma[0];
        if (want_plain && !plain_hit) {
            Lattice plain_lat = lex->lattice(lower_input, max_homophones, 0);
            if (!plain_lat.empty()) {
                auto pjob = std::make_shared<ScoreJob>();
                pjob->t0 = t0;
                pjob->is_lattice = true;
                pjob->ctx = ctx;
                pjob->beam = 1;
                pjob->lex_key = lex_key;
                pjob->lattice_snap_key = plain_snap_key;
                pjob->lattice = std::move(plain_lat);
                pjob->vocab = vocab;
                job->follow_up = std::move(pjob);
            }
        }
    }
    job->vocab = vocab;

    {
        std::lock_guard<std::mutex> lk(mu_);
        // 构词图期间可能换了模型或词典。
        if (state_ != EngineState::Ready || vocab_ != vocab || lexicon_ != lex) {
            res.status = ScoreStatus::Loading;
            return res;
        }
        if (fault_) { res.status = ScoreStatus::Fault; return res; }        // 构词图期间熔断器可能已关闸
        if (paused_locked()) { res.status = ScoreStatus::Busy; return res; }
        job->submitted = Clock::now();
        job->weight_a = cfg_.weight_a;
        job->wgen = weights_gen_;
        if (job->follow_up) {
            job->follow_up->weight_a = job->weight_a;
            job->follow_up->wgen = job->wgen;
        }
        push_job_locked(job);
        cv_.notify_all();
    }

    std::unique_lock<std::mutex> lk(mu_);
    wait_job(lk, job, deadline, budget_ms);
    if (!job->done) {
        job->abandoned = true;
        res.status = ScoreStatus::Timeout;
        return res;
    }
    if (!job->ok) { res.status = ScoreStatus::Error; return res; }
    res.texts = std::move(job->lattice_texts);
    res.scores = std::move(job->scores);
    if (want_plain && !plain_hit && job->follow_up) {
        // 主词图 m 已完成：在剩余预算内等待纯拼音基线 p，超时也不影响 m 返回
        const double left = budget_ms - ms_between(t0, Clock::now());
        if (left > 1) {
            wait_job(lk, job->follow_up, deadline, left);
        }
        if (job->follow_up->done && job->follow_up->ok && !job->follow_up->scores.empty()) {
            *has_plain_out = true;
            *plain_out = job->follow_up->scores[0];
        }
    }
    res.status = ScoreStatus::Ok;
    return res;
}

ScoreGenResult Engine::score_gen(const std::string & context, const std::vector<std::string> & cands,
                                 const std::string & input, int k, ScoreGenMode mode, double budget_ms) {
    sync_wait_lexicon();
    budget_ms = effective_budget(budget_ms);
    ScoreGenResult out = score_gen_impl(context, cands, input, k, mode, budget_ms);
    // 一次调用只算一次：打分预计本来就超预算时按延后计（生成随打分一起撤掉）；
    // 否则任一部分超时就是白等了时限，任一部分拿到结果算成功
    if (out.score_tried && out.score.over_budget) {
        notify_wait(WaitOutcome::Deferred);
        return out;
    }
    const WaitOutcome so = out.score_tried ? wait_outcome(out.score.status) : WaitOutcome::Other;
    const WaitOutcome go = out.gen_tried ? wait_outcome(out.gen.status) : WaitOutcome::Other;
    if (so == WaitOutcome::Timeout || go == WaitOutcome::Timeout) notify_wait(WaitOutcome::Timeout);
    else if (so == WaitOutcome::Ok || go == WaitOutcome::Ok) notify_wait(WaitOutcome::Ok);
    else notify_wait(WaitOutcome::Other);
    return out;
}

ScoreGenResult Engine::score_gen_impl(const std::string & context, const std::vector<std::string> & cands,
                                      const std::string & input, int k, ScoreGenMode mode, double budget_ms) {
    const Clock::time_point t0 = Clock::now();
    const Clock::time_point deadline =
        t0 + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double, std::milli>(budget_ms));
    ScoreGenResult out;
    std::shared_ptr<const Vocab> vocab;
    std::shared_ptr<const LexiconSnapshot> lex;
    {
        std::lock_guard<std::mutex> lk(mu_);
        stats_.sg_requests++;
        if (mode != ScoreGenMode::GenFirst) {
            vocab = vocab_;
            lex = lexicon_;
        }
    }
    if (mode == ScoreGenMode::GenFirst) {
        // 编码不合打分规则（如两个字母的简拼）：先生成，能生成才打分
        out.gen_tried = true;
        auto gj = begin_generate(context, input, k, t0, &out.gen);
        if (gj) finish_generate(gj, deadline, budget_ms, &out.gen);
        if (out.gen.status != ScoreStatus::Ok) return out;
        out.score_tried = true;
        auto sj = begin_score(context, cands, t0, &out.score);
        if (sj) finish_score(sj, deadline, budget_ms, &out.score);
        return out;
    }
    // 打分与生成一起入队（打分在前），共用一个截止时刻。打分当场失败时不生成：Lua 只在有模型分时使用生成结果
    out.score_tried = true;
    auto sj = begin_score(context, cands, t0, &out.score, false);
    std::shared_ptr<ScoreJob> gj;
    if (sj || out.score.status == ScoreStatus::Ok) {
        out.gen_tried = true;
        gj = begin_generate(context, input, k, t0, &out.gen, false);
    }
    {
        // 两边都要算：合成一个任务，工作线程共用一次解码（share_decode 关闭时照旧各排一个）
        std::lock_guard<std::mutex> lk(mu_);
        // 两个任务分别准备，期间模型可能已经换完并重新就绪。
        if (state_ != EngineState::Ready || vocab_ != vocab) {
            if (sj || out.score.status == ScoreStatus::Ok) {
                stats_.skip_loading++;
                out.score = {};
                out.score.status = ScoreStatus::Loading;
            }
            if (gj || out.gen.status == ScoreStatus::Ok) {
                out.gen = {};
                out.gen.status = ScoreStatus::Loading;
            }
            return out;
        }
        if (lexicon_ != lex && (gj || out.gen.status == ScoreStatus::Ok)) {
            gj.reset();
            out.gen = {};
            out.gen.status = ScoreStatus::Loading;
        }
        if (sj && gj && cfg_.share_decode && sj->ctx == gj->ctx) {
            sj->partner = gj;
            stats_.shared_jobs++;
            push_job_locked(sj);
        } else {
            if (sj) push_job_locked(sj);
            if (gj) push_job_locked(gj);
        }
        if (sj || gj) cv_.notify_all();
    }
    if (sj) finish_score(sj, deadline, budget_ms, &out.score);
    if (!gj) return out;
    if (out.score.status == ScoreStatus::Timeout) {
        // 打分超时：还在排队的生成任务撤掉。否则工作线程会因为“后面还有任务”丢弃已被放弃的打分任务，
        // 下一次按键就拿不到这次打分的缓存（单独调用 score 时，超时的任务会算完进缓存）
        std::lock_guard<std::mutex> lk(mu_);
        auto it = std::find(score_queue_.begin(), score_queue_.end(), gj);
        if (it != score_queue_.end()) {
            score_queue_.erase(it);
            gj->done = true;
            stats_.gen_timeout++;
            out.gen.status = ScoreStatus::Timeout;
            return out;
        }
    }
    finish_generate(gj, deadline, budget_ms, &out.gen);
    return out;
}

void Engine::set_wait_observer(WaitObserver observer) {
    std::shared_ptr<const WaitObserver> p;
    if (observer) p = std::make_shared<const WaitObserver>(std::move(observer));
    std::lock_guard<std::mutex> lk(observer_mu_);
    observer_ = std::move(p);
}

void Engine::set_late_result_observer(LateResultObserver observer) {
    std::shared_ptr<const LateResultObserver> p;
    if (observer) p = std::make_shared<const LateResultObserver>(std::move(observer));
    std::lock_guard<std::mutex> lk(observer_mu_);
    late_observer_ = std::move(p);
}

std::shared_ptr<const LateResultObserver> Engine::late_observer_for_locked(const ScoreJob & job) {
    if (job.background || (!job.abandoned && !job.async) || !job.ok || !score_queue_.empty()) return {};
    std::lock_guard<std::mutex> lk(observer_mu_);
    return late_observer_;
}

void Engine::notify_wait(WaitOutcome outcome) {
    if (outcome == WaitOutcome::Ok) {
        warm_.store(false, std::memory_order_relaxed);
    } else if (outcome == WaitOutcome::Timeout && warm_.load(std::memory_order_relaxed)) {
        outcome = WaitOutcome::Deferred;
        if (warm_timeouts_.fetch_add(1, std::memory_order_relaxed) == 0) log_event("timeout during warm-up, not counted as busy");
    }
    std::shared_ptr<const WaitObserver> p;
    {
        std::lock_guard<std::mutex> lk(observer_mu_);
        p = observer_;
    }
    if (p) (*p)(outcome);
}

bool Engine::paused_locked() const { return pause_until_ms_ > 0 && now_ms() < pause_until_ms_; }

// 等待方已放弃的排队任务一律丢掉（结果没人要，只会继续占 CPU）
void Engine::drop_abandoned_locked() {
    for (auto it = score_queue_.begin(); it != score_queue_.end();) {
        auto & job = *it;
        if (!job->abandoned) { ++it; continue; }
        job->done = true;
        job->done_cv.notify_all();
        if (job->partner) { job->partner->done = true; job->partner->done_cv.notify_all(); }
        stats_.jobs_dropped++;
        it = score_queue_.erase(it);
    }
}

// 入队并限制积压：工作线程慢或卡住时，每次按键都会留下一个已放弃的任务，超过上限就先丢掉它们
void Engine::push_job_locked(const std::shared_ptr<ScoreJob> & job) {
    constexpr size_t kMaxQueued = 4;
    if (score_queue_.size() >= kMaxQueued) drop_abandoned_locked();
    if (job->background) {
        score_queue_.push_back(job);
        return;
    }
    // 前台任务排在尚未开始的后台打分之前，前台之间保持先来后到
    auto it = std::find_if(score_queue_.begin(), score_queue_.end(), [&](const auto & j) { return j->background || (!job->async && j->async); });
    score_queue_.insert(it, job);
}

void Engine::pause_for(double ms) {
    std::lock_guard<std::mutex> lk(mu_);
    if (ms <= 0) {
        if (pause_until_ms_ > 0) log_event("pause cleared");
        pause_until_ms_ = 0;
        return;
    }
    pause_until_ms_ = now_ms() + ms;
    drop_abandoned_locked();
    if (prepare_pending_) {
        prepare_pending_ = false;
        track_prep_locked(prepare_ctx_, kPrepReplaced, now_ms());
    }
    log_event("paused %.0f ms (busy)", ms);
}

void Engine::set_fault(bool on) {
    std::lock_guard<std::mutex> lk(mu_);
    if (fault_ == on) return;
    fault_ = on;
    if (!on) {
        log_event("fault cleared");
        return;
    }
    drop_abandoned_locked();
    prepare_pending_ = false;
    if (running_since_ms_ > 0) abort_flag_.store(true, std::memory_order_relaxed);
    log_event("fault: job stalled %.0f ms, abort requested", running_since_ms_ > 0 ? now_ms() - running_since_ms_ : 0.0);
}

double Engine::stall_ms() {
    std::lock_guard<std::mutex> lk(mu_);
    if (running_since_ms_ <= 0) return 0;
    const double t = now_ms();
    const uint64_t b = heartbeat_.load(std::memory_order_relaxed);
    if (b != beat_sample_) {
        beat_sample_ = b;
        beat_sample_ms_ = t;
    }
    return t - beat_sample_ms_;
}

size_t Engine::queue_length() const {
    std::lock_guard<std::mutex> lk(mu_);
    return score_queue_.size();
}

bool Engine::job_running() const {
    std::lock_guard<std::mutex> lk(mu_);
    return running_since_ms_ > 0;
}

void Engine::set_fault_injection(const FaultInjection & f) {
    std::lock_guard<std::mutex> lk(inject_mu_);
    inject_ = f;
}

bool Engine::injected_stall() {
    FaultInjection f;
    {
        std::lock_guard<std::mutex> lk(inject_mu_);
        f = inject_;
    }
    if (f.stall_ms <= 0) return false;
    const double t0 = now_ms();
    while (now_ms() - t0 < f.stall_ms) {
        if (f.abortable && abort_flag_.load(std::memory_order_relaxed)) return true;
        if (f.progress) heartbeat_.fetch_add(1, std::memory_order_relaxed);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
}

void Engine::shutdown() {
    std::thread t;
    const bool shared = this == &shared_engine();
    {
        std::unique_lock<std::mutex> lk(mu_);
        if (!worker_running_ || worker_abandoned_) return;
        stop_ = true;
        gpu_cancel_.store(true, std::memory_order_relaxed);
        cv_.notify_all();
        t = std::move(worker_);
        if (shared) {
            // 正在算的任务可能卡住：先请求取消，最多等 2 秒
            if (running_since_ms_ > 0) abort_flag_.store(true, std::memory_order_relaxed);
            if (!exit_cv_.wait_for(lk, std::chrono::seconds(2), [this] { return worker_exited_; })) {
                log_event("WARN: worker did not exit within 2 s, detaching");
                t.detach();   // 实例不析构，线程以后醒来也只访问仍然有效的内存
                worker_abandoned_ = true;   // 不再起新的工作线程，免得与旧线程同时碰模型
                return;
            }
        }
    }
    if (t.joinable()) t.join();
    if (lexicon_thread_.joinable()) lexicon_thread_.join();
    if (gpu_thread_.joinable()) gpu_thread_.join();
    std::lock_guard<std::mutex> lk(mu_);
    worker_running_ = false;
    stop_ = false;
    load_requested_ = unload_requested_ = prepare_pending_ = false;
    pending_gpu_.reset();
    vocab_.reset();
    lexicon_.reset();
    hw_ = HwAccelState{};
    cache_.clear();
    last_prepared_.clear();
    clear_prep_track_locked();
    if (state_ != EngineState::Disabled) state_ = EngineState::Idle;
}

// ---------------------------------------------------------------- 工作线程

void Engine::worker_main() {
#if defined(__APPLE__)
    // macOS 上新线程不继承创建者的 QoS，一律从 DEFAULT 开始（2026-11-19 实测）。输入法线程是 USER_INTERACTIVE，
    // 它在等这个线程的结果，所以把工作线程提到同一级。ggml 线程池的线程由 llama.cpp 创建，仍是 DEFAULT，暂不处理
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
    std::unique_lock<std::mutex> lk(mu_);
    while (!stop_) {
        if (unload_requested_) {
            unload_requested_ = false;
            // 关闭时连同实例池一起释放；只是换配置时留着，下一次加载可以复用仍被选中的模型
            const bool keep = enabled_;
            lk.unlock();
            do_unload(keep ? "config" : "off", keep);
            lk.lock();
            continue;
        }
        if (release_typo_requested_) {
            release_typo_requested_ = false;
            lk.unlock();
            if (typo_model_) {
                drop_typo_model();
                log_event("typo context released");
            }
            typo_load_failed_ = false;
            lk.lock();
            continue;
        }
        if (relex_requested_) {
            relex_requested_ = false;
            if (state_ == EngineState::Ready && model_ && !cfg_.lexicon_dir.empty()) {
                EngineConfig cfg = cfg_;
                uint64_t gen = loaded_gen_;
                lk.unlock();
                if (lexicon_thread_.joinable()) lexicon_thread_.join();   // 上一个索引线程（可能是旧目录的）读完再换
                lk.lock();
                if (state_ == EngineState::Ready && loaded_gen_ == gen) start_lexicon_load_locked(cfg, gen);
            }
            continue;
        }
        if (load_requested_) {
            load_requested_ = false;
            EngineConfig cfg = cfg_;
            lk.unlock();
            do_load(cfg);
            lk.lock();
            continue;
        }
        if (pending_gpu_) {
            auto swap = std::move(pending_gpu_);
            lk.unlock();
            apply_pending_gpu(std::move(swap));
            lk.lock();
            continue;
        }
        if (!score_queue_.empty()) {
            auto job = score_queue_.front();
            score_queue_.pop_front();
            if (job->async) running_async_ = job;
            if (job->abandoned && (job->is_typo || !score_queue_.empty())) {   // 纠错无后台结果，超时即丢弃
                job->done = true;
                job->done_cv.notify_all();
                if (job->partner) { job->partner->done = true; job->partner->done_cv.notify_all(); }
                stats_.jobs_dropped++;
                continue;
            }
            stats_.queue_ms.add(ms_between(job->submitted, Clock::now()));
            job->miss_kind = classify_miss_locked(job->ctx, now_ms());   // 按开始这一刻的准备状态归因
            running_since_ms_ = beat_sample_ms_ = now_ms();
            beat_sample_ = heartbeat_.load(std::memory_order_relaxed);
            lk.unlock();
            if (injected_stall()) {
                // 停顿期间被取消：按失败结束，不进模型
                lk.lock();
                fail_job_locked(*job);
                lk.unlock();
            } else if (job->is_typo) {
                run_typo(job);
            } else if (job->is_lattice) {
                run_lattice(job);
            } else {
                run_score(job);
            }
            // 被取消的解码可能停在半途：清空模型的上文缓存（只有本线程碰模型，这里是安全的）
            const bool aborted = abort_flag_.exchange(false, std::memory_order_relaxed);
            if (aborted && model_) model_->reset();
            if (aborted && typo_model_) typo_model_->reset();
            lk.lock();
            running_async_.reset();
            running_since_ms_ = 0;
            if (warm_.load(std::memory_order_relaxed) && ++warm_jobs_ >= kWarmJobs) {
                warm_.store(false, std::memory_order_relaxed);
                log_event("warm-up ended after %d jobs", warm_jobs_);
            }
            if (aborted) {
                stats_.aborts++;
                last_prepared_.clear();
                clear_prep_track_locked();
                log_event("job aborted, context cache cleared");
            }
            // 等待方已超时返回、结果已进缓存，后面也没有更新的请求：通知调用方可以重新请求（在锁外回调）
            if (!aborted) {
                if (auto observer = late_observer_for_locked(*job)) {
                    lk.unlock();
                    (*observer)();
                    lk.lock();
                }
            }
            continue;
        }
        if (prepare_pending_) {
            prepare_pending_ = false;
            TokenSeq ctx = std::move(prepare_ctx_);
            if (ctx == last_prepared_) {   // 排队期间打分任务已经算过同一段上文（前台接手）：不再做
                track_prep_locked(ctx, kPrepDone, now_ms());
                continue;
            }
            running_since_ms_ = beat_sample_ms_ = now_ms();
            beat_sample_ = heartbeat_.load(std::memory_order_relaxed);
            lk.unlock();
            if (!injected_stall()) run_prepare(ctx);
            const bool aborted = abort_flag_.exchange(false, std::memory_order_relaxed);
            if (aborted && model_) model_->reset();
            lk.lock();
            running_since_ms_ = 0;
            if (aborted) {
                stats_.aborts++;
                last_prepared_.clear();
                clear_prep_track_locked();
            }
            continue;
        }
        if (typo_wanted_ && state_ == EngineState::Ready && model_ && !typo_model_ && !typo_load_failed_ &&
            !typo_plan_.model.empty()) {
            // 空闲时预建纠错上下文。期间来的请求排队等它建完（通常几十毫秒）
            running_since_ms_ = beat_sample_ms_ = now_ms();
            beat_sample_ = heartbeat_.load(std::memory_order_relaxed);
            lk.unlock();
            ensure_typo_model();
            lk.lock();
            running_since_ms_ = 0;
            continue;
        }
        // 空闲：按需等到空闲卸载的时刻
        if (state_ == EngineState::Ready && cfg_.idle_unload_sec > 0) {
            double due = last_use_ms_ + cfg_.idle_unload_sec * 1000.0;
            double left = due - now_ms();
            if (left <= 0) {
                lk.unlock();
                do_unload("idle", false);
                lk.lock();
                continue;
            }
            cv_.wait_for(lk, std::chrono::duration<double, std::milli>(left + 20));
        } else {
            cv_.wait(lk);
        }
    }
    // 退出：还在排队的请求一律以失败结束
    fail_queue_locked();
    lk.unlock();
    cancel_and_join_gpu();
    drop_typo_model();
    fused_ = nullptr;
    model_.reset();
    pool_.clear();
    lk.lock();
    lex_base_.reset();
    lex_bindings_.clear();
    lexicon_.reset();
    worker_exited_ = true;
    exit_cv_.notify_all();
}

namespace {

std::string model_pool_key(const std::string & path, const std::string & vocab, const ModelOptions & o) {
    char opts[160];
    std::snprintf(opts, sizeof opts, "|%d|%d|%d|%d|%d|%d|%d|%d|%d", o.n_threads, o.small_batch_threads,
                  o.max_candidates, o.gen_beam, o.repack ? 1 : 0, o.poll, o.identify_model ? 1 : 0, o.context_slots,
                  o.use_gpu ? 1 : 0);
    return path + '\t' + vocab + opts;
}

}  // namespace

void Engine::cancel_and_join_gpu() {
    gpu_cancel_.store(true, std::memory_order_relaxed);
    if (gpu_thread_.joinable()) gpu_thread_.join();
    std::unique_ptr<PendingGpuSwap> stale;
    {
        std::lock_guard<std::mutex> lk(mu_);
        stale = std::move(pending_gpu_);
    }
    stale.reset();
}

void Engine::start_gpu_warmup(const EngineConfig & cfg, const ModelPlan & plan, const ModelOptions & gpu_mo,
                              uint64_t gen, const HwAccelState & base_accel) {
    if (gpu_thread_.joinable()) gpu_thread_.join();
    gpu_cancel_.store(false, std::memory_order_relaxed);
    log_event("hw accel: CPU serving while GPU warms up in background (%s)", base_accel.device.c_str());
    gpu_thread_ = std::thread([this, cfg, plan, gpu_mo, gen, base_accel] {
        auto cancelled = [&] { return gpu_cancel_.load(std::memory_order_relaxed); };
        HwAccelState accel = base_accel;
        accel.reason.clear();
        std::vector<PoolEntry> next_pool;
        std::string err;
        auto load_one = [&](const std::string & path, const std::string & vocab,
                            const char * which) -> std::shared_ptr<SuzuModel> {
            if (cancelled()) return nullptr;
            ModelOptions o = gpu_mo;
            o.model_path = path;
            o.vocab_path = vocab;
            o.cancel = &gpu_cancel_;
            const std::string key = model_pool_key(path, vocab, o);
            for (auto & e : next_pool) if (e.key == key) return e.model;
            std::string e1;
            std::unique_ptr<SuzuModel> m = SuzuModel::load(o, &e1);
            if (!m) {
                if (err.empty()) err = std::string(which) + ": " + e1;
                return nullptr;
            }
            std::shared_ptr<SuzuModel> sp(std::move(m));
            next_pool.push_back({key, sp});
            return sp;
        };

        std::shared_ptr<SuzuModel> ma = load_one(plan.model, plan.vocab, plan.fused ? "model A" : "model");
        std::shared_ptr<SuzuModel> mb = plan.fused && ma ? load_one(plan.model_b, plan.vocab_b, "model B") : nullptr;
        if (cancelled()) return;

        bool keep = ma && (!plan.fused || mb);
        if (!keep) accel.reason = "gpu_load_failed: " + err;
        if (keep) {
            accel.warmup_ms = ma->warmup_ms() + (mb ? mb->warmup_ms() : 0);
            ModelOptions co = gpu_mo;
            co.use_gpu = false;
            co.identify_model = false;
            co.model_path = plan.model;
            co.vocab_path = plan.vocab;
            co.cancel = &gpu_cancel_;
            std::string ce;
            std::unique_ptr<SuzuModel> cpu_copy = SuzuModel::load(co, &ce);
            if (cancelled()) return;
            accel.gpu_ms = ma->measure_decode_ms();
            if (accel.gpu_ms >= 0 && mb && !cancelled()) {
                const double b_ms = mb->measure_decode_ms();
                if (b_ms < 0) accel.gpu_ms = -1;
            }
            if (cancelled()) return;
            accel.cpu_ms = cpu_copy ? cpu_copy->measure_decode_ms() : -1;
            cpu_copy.reset();
            if (cancelled()) return;
            if (accel.gpu_ms < 0) {
                keep = false;
                accel.reason = "gpu_decode_failed";
            } else if (accel.cpu_ms > 0 && accel.gpu_ms >= accel.cpu_ms * kHwAccelMinGain) {
                keep = false;
                accel.reason = "slower_than_cpu";
            }
        }

        auto swap = std::make_unique<PendingGpuSwap>();
        swap->gen = gen;
        swap->accel = accel;
        if (keep) {
            std::shared_ptr<Scorer> m;
            FusedModel * fm = nullptr;
            if (plan.fused) {
                std::unique_ptr<FusedModel> f = FusedModel::create(ma, mb, cfg.fusion_schedule != 0, &err);
                if (f) {
                    f->set_weight_a(cfg.weight_a);
                    fm = f.get();
                    m = std::shared_ptr<Scorer>(std::move(f));
                }
            } else {
                m = ma;
            }
            if (m && !cancelled()) {
                TokenSeq warm = {kBosToken, kUnkToken, kUnkToken};
                std::vector<double> sc;
                m->score(warm, {{kUnkToken}, {kUnkToken, kUnkToken}}, &sc, nullptr);
                m->reset();
                swap->model = std::move(m);
                swap->fused = fm;
                swap->pool = std::move(next_pool);
                swap->accel.active = true;
                swap->accel.reason.clear();
                swap->ok = true;
            } else {
                swap->accel.active = false;
                swap->accel.reason = "gpu_load_failed: " + err;
                swap->ok = false;
            }
        }
        if (cancelled()) return;

        std::unique_ptr<PendingGpuSwap> dropped;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (!cancelled() && !stop_ && gen == loaded_gen_ && state_ == EngineState::Ready && enabled_) {
                pending_gpu_ = std::move(swap);
                cv_.notify_all();
            } else {
                dropped = std::move(swap);
            }
        }
        dropped.reset();
    });
}

void Engine::apply_pending_gpu(std::unique_ptr<PendingGpuSwap> swap) {
    if (!swap) return;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (swap->gen != loaded_gen_ || state_ != EngineState::Ready || !enabled_ || unload_requested_ ||
            load_requested_) {
            return;   // 配置已变或已卸载：在锁外释放 swap
        }
        if (!swap->ok) {
            hw_ = swap->accel;
            hw_.active = false;
            log_event("hw accel off: %s (gpu %.2f ms, cpu %.2f ms)", hw_.reason.c_str(), hw_.gpu_ms, hw_.cpu_ms);
        }
    }
    if (!swap->ok) {
        notify_load();
        return;
    }

    // 锁外热切工作线程独占的模型与实例池，旧 CPU 实例在函数返回时于锁外析构
    drop_typo_model();
    typo_mo_.use_gpu = true;
    typo_load_failed_ = false;
    swap->model->set_abort(&abort_flag_, &heartbeat_);
    std::shared_ptr<Scorer> old_model = std::move(model_);
    std::vector<PoolEntry> old_pool = std::move(pool_);
    model_ = std::move(swap->model);
    fused_ = swap->fused;
    pool_ = std::move(swap->pool);
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (swap->gen == loaded_gen_ && state_ == EngineState::Ready) {
            hw_ = swap->accel;
            hw_.active = true;
            decode_ms_base_ = token_ms_base_ = 0;
            last_prepared_.clear();
            clear_prep_track_locked();
            log_event("hw accel on (switched from CPU): %s (warmup %.0f ms, gpu %.2f ms, cpu %.2f ms)",
                      hw_.device.c_str(), hw_.warmup_ms, hw_.gpu_ms, hw_.cpu_ms);
        }
    }
    old_model.reset();
    old_pool.clear();
    notify_load();
}

void Engine::do_load(const EngineConfig & cfg) {
    uint64_t gen;
    {
        std::lock_guard<std::mutex> lk(mu_);
        gen = cfg_gen_;
        stats_.loads++;
        hw_ = HwAccelState{};   // 旧模型马上释放：加载完成前不再报告硬件加速状态
    }
    if (lexicon_thread_.joinable()) lexicon_thread_.join();   // 上一次加载的词典索引线程（它结束时要拿 mu_，此处不持锁）
    cancel_and_join_gpu();
    drop_typo_model();
    fused_ = nullptr;
    model_.reset();
    const ModelPlan plan = model_plan(cfg);
    if (plan.fused) log_event("loading fusion: A=%s B=%s weight_a=%.3f schedule=%d threads=%d", plan.model.c_str(),
                              plan.model_b.c_str(), cfg.weight_a, cfg.fusion_schedule, cfg.n_threads);
    else log_event("loading model: %s threads=%d", plan.model.c_str(), cfg.n_threads);
    const Clock::time_point t0 = Clock::now();
    ModelOptions mo;
    mo.identify_model = cfg.identify_model;
    // 线程数不超过核数减一：线程数等于核数时，任何一个线程被别的进程抢占都会让整批解码停下来等它（实测偶发 50~90 ms 的毛刺）
    unsigned hw = std::thread::hardware_concurrency();
    mo.n_threads = cfg.n_threads > 0 ? cfg.n_threads : default_thread_plan().n_threads;
    if (hw > 1 && (unsigned)mo.n_threads > hw - 1) mo.n_threads = (int)hw - 1;
    // 组合且同时算、线程对半分：两个模型各用一半，总线程数不变
    if (plan.fused && cfg.fusion_schedule == 1) mo.n_threads = std::max(1, mo.n_threads / 2);
    mo.small_batch_threads = cfg.small_batch_threads > 0 ? std::min(cfg.small_batch_threads, mo.n_threads) : 0;
    mo.max_candidates = cfg.max_candidates;
    mo.gen_beam = cfg.lexicon_dir.empty() ? 0 : std::max(0, cfg.gen_beam);
    mo.context_slots = kContextSlots;
    mo.candidate_max_chars = kCandidateMaxChars;
    mo.repack = cfg.repack;
    mo.poll = cfg.poll;
    // 硬件加速（ime-188）：设置打开且检测到可用独显时，模型放到 GPU 上；加载后再与 CPU 比一次速度
    HwAccelState accel;
    accel.requested = cfg.hw_accel;
    if (cfg.hw_accel) {
        const GpuProbe & gp = gpu_probe();
        accel.device = gp.device;
        if (gp.supported) {
            mo.use_gpu = true;
        } else {
            accel.reason = gp.reason;
            log_event("hw accel off: %s", gp.reason.c_str());
        }
    }
    // 纠错用的第二套上下文按需创建：只走 score_groups，不预留候选生成序列与双槽，按实际前文长度收紧 KV/batch，
    // 创建时直接复用主模型的只读权重（含 repack）与常驻线程池，降低内存与冷启动开销
    typo_mo_ = mo;
    typo_mo_.gen_beam = 0;
    typo_mo_.context_slots = 1;
    typo_mo_.prefix_pool = 8;
    typo_mo_.compact_prefix_max = 31;
    typo_mo_.identify_model = false;   // 状态页只用主模型的身份，避免再次读取整份权重计算哈希
    typo_plan_ = plan;
    typo_sched_ = cfg.fusion_schedule;
    typo_load_failed_ = false;

    // 已在池里、路径与选项都相同的实例直接复用；池里只留这次用到的
    // 硬件加速冷加载（池里尚无 GPU 实例且非同步回放）时：工作线程先用 CPU 秒开顶班，
    // 后台线程加载并预热 GPU，就绪后无缝热切，免得冷缓存首次预热（~9 s）期间 AI 不可用
    bool defer_gpu = false;
    ModelOptions gpu_mo;
    if (mo.use_gpu && !sync_ai()) {
        auto in_pool = [&](const std::string & path, const std::string & vocab) {
            const std::string key = model_pool_key(path, vocab, mo);
            for (const auto & e : pool_) if (e.key == key && e.model) return true;
            return false;
        };
        const bool all_cached = in_pool(plan.model, plan.vocab) && (!plan.fused || in_pool(plan.model_b, plan.vocab_b));
        if (!all_cached) {
            defer_gpu = true;
            gpu_mo = mo;
            mo.use_gpu = false;
            typo_mo_.use_gpu = false;
            accel.reason = "warming_up";
        }
    }

    std::vector<PoolEntry> next_pool;
    std::string err;
    auto acquire = [&](const std::string & path, const std::string & vocab, const char * which) -> std::shared_ptr<SuzuModel> {
        ModelOptions o = mo;
        o.model_path = path;
        o.vocab_path = vocab;
        const std::string key = model_pool_key(path, vocab, o);
        for (auto & e : next_pool) if (e.key == key) return e.model;
        for (auto & e : pool_) {
            if (e.key == key && e.model) {
                e.model->reset();
                next_pool.push_back({key, e.model});
                return e.model;
            }
        }
        std::string e1;
        std::unique_ptr<SuzuModel> m = SuzuModel::load(o, &e1);
        if (!m) {
            if (err.empty()) err = std::string(which) + ": " + e1;
            return nullptr;
        }
        std::shared_ptr<SuzuModel> sp(std::move(m));
        next_pool.push_back({key, sp});
        return sp;
    };
    // 先放掉这次不用的实例，再读新的：换专家时内存里不同时留三份
    {
        std::vector<PoolEntry> keep;
        for (auto & e : pool_) {
            const bool used = e.key.rfind(plan.model + '\t' + plan.vocab + '|', 0) == 0 ||
                              (plan.fused && e.key.rfind(plan.model_b + '\t' + plan.vocab_b + '|', 0) == 0);
            if (used) keep.push_back(std::move(e));
        }
        pool_.swap(keep);
    }
    std::shared_ptr<SuzuModel> ma = acquire(plan.model, plan.vocab, plan.fused ? "model A" : "model");
    std::shared_ptr<SuzuModel> mb = plan.fused && ma ? acquire(plan.model_b, plan.vocab_b, "model B") : nullptr;
    if (mo.use_gpu) {
        // 加载失败，或 GPU 单次解码不比 CPU 快（例如显卡很弱、被别的程序占满）：改用 CPU 重新加载
        bool keep = ma && (!plan.fused || mb);
        if (!keep) accel.reason = "gpu_load_failed: " + err;
        if (keep) {
            accel.warmup_ms = ma->warmup_ms() + (mb ? mb->warmup_ms() : 0);
            ModelOptions co = mo;
            co.use_gpu = false;
            co.identify_model = false;
            co.model_path = plan.model;
            co.vocab_path = plan.vocab;
            std::string ce;
            std::unique_ptr<SuzuModel> cpu_copy = SuzuModel::load(co, &ce);
            accel.gpu_ms = ma->measure_decode_ms();
            if (accel.gpu_ms >= 0 && mb) {
                const double b_ms = mb->measure_decode_ms();   // 模型 B 也在 GPU 上：同样要能正常解码
                if (b_ms < 0) accel.gpu_ms = -1;
            }
            accel.cpu_ms = cpu_copy ? cpu_copy->measure_decode_ms() : -1;
            if (accel.gpu_ms < 0) {
                keep = false;
                accel.reason = "gpu_decode_failed";
            } else if (accel.cpu_ms > 0 && accel.gpu_ms >= accel.cpu_ms * kHwAccelMinGain) {
                keep = false;
                accel.reason = "slower_than_cpu";
            }
        }
        if (!keep) {
            log_event("hw accel off: %s (gpu %.2f ms, cpu %.2f ms)", accel.reason.c_str(), accel.gpu_ms, accel.cpu_ms);
            ma.reset();
            mb.reset();
            next_pool.clear();
            err.clear();
            mo.use_gpu = false;
            typo_mo_.use_gpu = false;
            ma = acquire(plan.model, plan.vocab, plan.fused ? "model A" : "model");
            mb = plan.fused && ma ? acquire(plan.model_b, plan.vocab_b, "model B") : nullptr;
        } else {
            accel.active = true;
            log_event("hw accel on: %s (warmup %.0f ms, gpu %.2f ms, cpu %.2f ms)", accel.device.c_str(), accel.warmup_ms,
                      accel.gpu_ms, accel.cpu_ms);
        }
    }
    std::shared_ptr<Scorer> m;
    FusedModel * fm = nullptr;
    if (ma && (!plan.fused || mb)) {
        if (plan.fused) {
            std::unique_ptr<FusedModel> f = FusedModel::create(ma, mb, cfg.fusion_schedule != 0, &err);
            if (f) {
                f->set_weight_a(cfg.weight_a);
                fm = f.get();
                m = std::shared_ptr<Scorer>(std::move(f));
            }
        } else {
            m = ma;
        }
    }
    pool_.swap(next_pool);
    if (m) {
        // 预热：第一次解码要分配计算缓冲区，别让它落在用户的第一次按键上
        TokenSeq warm = {kBosToken, kUnkToken, kUnkToken};
        std::vector<double> sc;
        m->score(warm, {{kUnkToken}, {kUnkToken, kUnkToken}}, &sc, nullptr);
        m->reset();
        m->set_abort(&abort_flag_, &heartbeat_);   // 熔断器取消任务、观察进展都经由它
    }
    double ms = ms_between(t0, Clock::now());
    std::shared_ptr<const Lexicon> rebind_base;
    std::shared_ptr<const Vocab> rebind_vocab;
    std::string rebind_sig;

    {
        std::lock_guard<std::mutex> lk(mu_);
        if (gen != cfg_gen_ || !enabled_) {      // 加载期间配置变了或被关闭：作废，按新配置再来
            log_event("load discarded (config changed)");
            if (state_ == EngineState::Loading) state_ = EngineState::Idle;
            if (enabled_) request_load_locked();
            return;
        }
        if (!m) {
            stats_.load_failures++;
            state_ = EngineState::Failed;
            failed_at_ms_ = now_ms();
            failed_gen_ = gen;
            fusion_error_ = err;
            fusion_loaded_.clear();
            hw_ = accel;            // 保留没启用的原因，但模型没加载上，不算在用
            hw_.active = false;
            log_event("ERROR: load failed: %s", err.c_str());
        } else {
            // 进程退出时先停工作线程、释放模型，再让 ggml 的静态对象析构。atexit 的处理函数按注册的逆序执行，
            // 所以必须在 ggml 初始化（第一次加载模型）之后注册，否则它会排在 ggml 的析构之后，退出时正在算的解码会崩溃。
            static std::once_flag exit_hook;
            if (this == &shared_engine()) std::call_once(exit_hook, [] { std::atexit([] { shared_engine().shutdown(); }); });
            model_ = std::move(m);
            fused_ = fm;
            hw_ = accel;
            identity_ = model_->identity();
            vocab_ = std::make_shared<Vocab>(model_->vocab());
            loaded_gen_ = gen;
            state_ = EngineState::Ready;
            decode_ms_base_ = token_ms_base_ = 0;   // 换了模型或线程数，解码耗时重新取样
            warm_jobs_ = 0;
            warm_.store(true, std::memory_order_relaxed);
            stats_.last_load_ms = ms;
            last_use_ms_ = now_ms();
            fusion_error_.clear();
            {
                std::string d = std::string("\"mode\":\"") + (plan.fused ? "fused" : "single") + "\",\"model\":" +
                                json_quote(plan.model);
                if (plan.fused) {
                    char b[96];
                    std::snprintf(b, sizeof b, ",\"schedule\":%d,\"threads_each\":%d", cfg.fusion_schedule,
                                  mo.n_threads);
                    d += ",\"model_b\":" + json_quote(plan.model_b) + b;
                }
                fusion_loaded_ = d;
            }
            log_event("model ready in %.0f ms (threads=%d small=%d max_candidates=%d%s)", ms, mo.n_threads,
                      mo.small_batch_threads, cfg.max_candidates, plan.fused ? " fused" : "");
            if (!cfg.lexicon_dir.empty()) {
                // 词典目录与文件没变：复用同一代纯文本索引，按词表查缓存或稍后在锁外重绑视图（~9 ms），不整份重读词典
                const std::string cur_sig = lexicon_signature(cfg.lexicon_dir, cfg.lexicon_user_dir);
                const bool same_base = lex_base_ && lex_base_dir_ == cfg.lexicon_dir &&
                                       lex_base_user_dir_ == cfg.lexicon_user_dir && lex_base_sig_ == cur_sig;
                if (same_base) {
                    std::shared_ptr<const ModelBinding> hit;
                    for (const auto & b : lex_bindings_) {
                        if (b->vocab().same_as(*vocab_)) { hit = b; break; }
                    }
                    if (hit) {
                        lexicon_ = LexiconSnapshot::make(lex_base_, hit);
                        lexicon_sig_ = cur_sig;
                        log_event("lexicon reused (%zu words)", lexicon_->size());
                    } else {
                        rebind_base = lex_base_;
                        rebind_vocab = vocab_;
                        rebind_sig = cur_sig;
                    }
                } else {
                    start_lexicon_load_locked(cfg, gen);
                }
            }
        }
    }
    if (rebind_base && rebind_vocab) {
        const Clock::time_point tb = Clock::now();
        auto binding = rebind_base->bind(rebind_vocab);
        const double bms = ms_between(tb, Clock::now());
        std::lock_guard<std::mutex> lk(mu_);
        if (gen == loaded_gen_ && state_ == EngineState::Ready && lex_base_ == rebind_base && vocab_ == rebind_vocab) {
            if (binding && binding->usable()) {
                lex_bindings_.push_back(binding);
                lexicon_ = LexiconSnapshot::make(rebind_base, binding);
                lexicon_sig_ = rebind_sig;
                log_event("lexicon rebound (%zu words in %.1f ms)", lexicon_->size(), bms);
            } else {
                lexicon_.reset();
                log_event("WARN: lexicon has no encodable words for current vocab");
            }
        }
    }
    notify_load();
    if (defer_gpu) {
        bool start_bg = false;
        {
            std::lock_guard<std::mutex> lk(mu_);
            start_bg = (gen == loaded_gen_ && state_ == EngineState::Ready && enabled_ && !stop_);
        }
        if (start_bg) start_gpu_warmup(cfg, plan, gpu_mo, gen, accel);
    }
}

void Engine::apply_weights(const ScoreJob & job) {
    if (fused_ && fused_->weight_a() != job.weight_a) fused_->set_weight_a(job.weight_a);
    if (typo_fused_ && typo_fused_->weight_a() != job.weight_a) typo_fused_->set_weight_a(job.weight_a);
}

std::string Engine::fusion_status_json() const {
    std::lock_guard<std::mutex> lk(mu_);
    const ModelPlan plan = model_plan(cfg_);
    char b[200];
    std::snprintf(b, sizeof b, "{\"state\":\"%s\",\"enabled\":%s,\"weight_a\":%.4f,\"planned\":\"%s\"",
                  state_name(state_), enabled_ ? "true" : "false", cfg_.weight_a, plan.fused ? "fused" : "single");
    std::string s = b;
    if (state_ == EngineState::Ready && !fusion_loaded_.empty()) s += ",\"loaded\":{" + fusion_loaded_ + "}";
    if (!fusion_error_.empty()) s += ",\"error\":" + json_quote(fusion_error_);
    return s + "}";
}

void Engine::set_load_observer(LoadObserver observer) {
    std::shared_ptr<const LoadObserver> p;
    if (observer) p = std::make_shared<const LoadObserver>(std::move(observer));
    std::lock_guard<std::mutex> lk(load_observer_mu_);
    load_observer_ = std::move(p);
}

void Engine::notify_load() {
    std::shared_ptr<const LoadObserver> p;
    {
        std::lock_guard<std::mutex> lk(load_observer_mu_);
        p = load_observer_;
    }
    if (p) (*p)(fusion_status_json());
}

// 候选生成的词典索引：模型就绪之后在单独的线程里读，打分与预解码不必等它；读不到或加载失败只影响生成。
// 读完若模型已换代或已卸载就丢弃。调用时持有 mu_。
void Engine::start_lexicon_load_locked(const EngineConfig & cfg, uint64_t gen) {
    const std::string sig = lexicon_signature(cfg.lexicon_dir, cfg.lexicon_user_dir);
    lexicon_sig_ = sig;   // 在读之前取：读的途中文件又变了的话，下一次核对会发现
    lexicon_thread_ = std::thread([this, cfg, gen, sig] {
        const Clock::time_point tl = Clock::now();
        auto lex = std::make_shared<Lexicon>();
        std::string err;
        std::vector<std::string> files = lexicon_files(cfg.lexicon_dir, cfg.lexicon_user_dir);
        bool ok = lex->load(files, kGenMinChars, kGenMaxChars, &err);
        if (ok) {
            // 中英混输用的英文词典：在词库目录旁边的 en_dicts/（与 cn_dicts 同为雾凇方案的一部分）
            const std::filesystem::path en = std::filesystem::path(cfg.lexicon_dir).parent_path() / "en_dicts";
            lex->load_english({(en / "en.dict.yaml").string(), (en / "en_ext.dict.yaml").string()});
        }
        if (!ok) {
            std::lock_guard<std::mutex> lk(mu_);
            log_event("WARN: %s", err.c_str());
            return;
        }
        std::shared_ptr<const Vocab> vocab;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (gen != loaded_gen_ || state_ != EngineState::Ready) return;
            if (cfg_.lexicon_dir != cfg.lexicon_dir || cfg_.lexicon_user_dir != cfg.lexicon_user_dir) return;
            vocab = vocab_;
        }
        if (!vocab) return;
        auto binding = lex->bind(vocab);
        double ms = ms_between(tl, Clock::now());
        std::lock_guard<std::mutex> lk(mu_);
        if (!binding || !binding->usable()) {
            log_event("WARN: lexicon has no encodable words for current vocab");
            return;
        }
        if (gen != loaded_gen_ || state_ != EngineState::Ready || vocab_ != vocab) return;
        if (cfg_.lexicon_dir != cfg.lexicon_dir || cfg_.lexicon_user_dir != cfg.lexicon_user_dir) return;
        auto snap = LexiconSnapshot::make(lex, binding);
        if (!snap) return;
        lex_base_ = std::move(lex);
        lex_bindings_.clear();
        lex_bindings_.push_back(std::move(binding));
        lex_base_sig_ = sig;
        lex_base_dir_ = cfg.lexicon_dir;
        lex_base_user_dir_ = cfg.lexicon_user_dir;
        lexicon_ = std::move(snap);
#if defined(__GLIBC__)
        malloc_trim(0);   // 解析词典时的临时内存还给系统（glibc 默认留着不还）
#endif
        log_event("lexicon ready: %zu words, %zu English in %.0f ms", lexicon_->size(), lexicon_->english_size(), ms);
    });
}

void Engine::do_unload(const char * why, bool keep_pool) {
    cancel_and_join_gpu();
    bool had = model_ != nullptr;
    drop_typo_model();
    fused_ = nullptr;
    model_.reset();
    if (!keep_pool) pool_.clear();
    lattice_word_cache_.clear();
    lattice_word_ctx_.clear();
    lattice_word_lex_key_.clear();
    {
    std::lock_guard<std::mutex> lk(mu_);
    if (!keep_pool) {
        lex_base_.reset();
        lex_bindings_.clear();
        lex_base_sig_.clear();
    }
    vocab_.reset();
    lexicon_.reset();
    hw_ = HwAccelState{};   // 模型已卸载
    cache_.clear();
    lattice_snap_cache_.clear();
    lattice_snap_ctx_.clear();
    last_prepared_.clear();
    clear_prep_track_locked();
    fail_queue_locked();
    prepare_pending_ = false;
    if (state_ == EngineState::Ready) state_ = EngineState::Idle;
    if (had) {
        stats_.unloads++;
        log_event("model unloaded (%s)", why);
    }
    // 配置变更引起的卸载：之后由下一次请求按新配置加载
    }
    if (had) notify_load();
}

// 捎带的生成任务也须一并唤醒，否则它的等待方要等满时限。
void Engine::fail_job_locked(ScoreJob & job) {
    auto fail = [](ScoreJob & j) { j.done = true; j.ok = false; j.done_cv.notify_all(); };
    fail(job);
    if (job.partner) fail(*job.partner);
}

void Engine::fail_queue_locked() {
    for (auto & job : score_queue_) fail_job_locked(*job);
    score_queue_.clear();
}

void Engine::run_score(const std::shared_ptr<ScoreJob> & job) {
    // 上文已在槽里、原生候选都只有一个 token 时，单独打分不需要解码，合成任务省不下任何计算，
    // 反而让打分结果等生成的逐层解码算完，时限紧时两边一起超时。这时拆开：先交付打分，再单独生成
    if (job->partner && model_ && model_->has_context(job->ctx) &&
        std::all_of(job->cand_tokens.begin(), job->cand_tokens.end(), [](const TokenSeq & t) { return t.size() <= 1; })) {
        auto gen = std::move(job->partner);
        {
            std::lock_guard<std::mutex> lk(mu_);
            stats_.shared_jobs--;
            stats_.split_jobs++;
        }
        run_score(job);
        gen->miss_kind = -1;   // 上文已命中，不参与归因
        run_score(gen);
        return;
    }
    apply_weights(*job);
    DecodeStats st;
    std::vector<double> scores, gscores;
    const Clock::time_point t0 = Clock::now();
    const auto & pj = job->partner;
    bool ok = model_ && (pj ? model_->score_generate(job->ctx, job->cand_tokens, pj->cand_tokens, pj->beam, &scores, &gscores, &st)
                         : job->gen ? model_->generate(job->ctx, job->cand_tokens, job->beam, &scores, &st)
                                    : model_->score(job->ctx, job->cand_tokens, &scores, &st));
    if (ok && job->gen) scores = top_k_flat(scores, job->k);
    if (ok && pj) gscores = top_k_flat(gscores, pj->k);
    double ms = ms_between(t0, Clock::now());

    std::lock_guard<std::mutex> lk(mu_);
    stats_.jobs_done++;
    stats_.compute_ms.add(ms);
    stats_.cand_tokens += (uint64_t)st.cand_tokens;
    stats_.decode_calls += (uint64_t)st.decode_calls;
    if (ok && !pj && !job->gen && st.decode_calls > 0 && st.cand_tokens > 0 && st.cand_ms > 0) {
        // 单独打分的每次解码、每个词元耗时：快的样本下调一半，慢的只上调 2%（约 35 个持续变慢的样本才翻倍）
        auto update = [](double & base, double per) {
            if (base <= 0) base = per;
            else if (per < base) base = 0.5 * (base + per);
            else base += 0.02 * (per - base);
        };
        update(decode_ms_base_, st.cand_ms / st.decode_calls);
        update(token_ms_base_, st.cand_ms / st.cand_tokens);
    }
    const bool fresh = job->wgen == weights_gen_;   // 算的期间权重没变
    if (pj) {
        if (ok && fresh) cache_.put(pj->key, gscores);
        pj->ok = ok;
        pj->scores = std::move(gscores);
        pj->done = true;
        pj->done_cv.notify_all();
    }
    if (st.ctx_hit) stats_.ctx_hit++;
    else if (st.ctx_partial) stats_.ctx_partial++;
    else stats_.ctx_full++;
    if (!st.ctx_hit && !st.ctx_partial && st.ctx_tokens >= 20) stats_.ctx_full_long++;
    if (!st.ctx_hit && st.ctx_tokens > 0 && job->miss_kind >= 0) {
        auto & m = stats_.ctx_miss[job->miss_kind];
        m.n++;
        if (st.ctx_tokens >= 20) m.long_n++;
        m.ms += st.ctx_ms;
        if (job->miss_kind == EngineStats::kMissNoPrepare || job->miss_kind == EngineStats::kMissOtherCtx) {
            miss_recent_.emplace_back(now_ms(), job->ctx);
            while (miss_recent_.size() > kPrepTrack) miss_recent_.pop_front();
        }
        // 每 10 分钟至多记一行累计值（进程内模块没有状态文件，桌面端靠日志看）。格式：次数/其中长上文
        const double t = now_ms();
        if (t - miss_logged_ms_ >= kMissLogIntervalMs) {
            miss_logged_ms_ = t;
            const auto * c = stats_.ctx_miss;
            log_event("ctx_miss no_prepare=%llu/%llu other_ctx=%llu/%llu queued=%llu/%llu replaced=%llu/%llu "
                      "evicted=%llu/%llu late=%llu hit=%llu",
                      (unsigned long long)c[0].n, (unsigned long long)c[0].long_n, (unsigned long long)c[1].n,
                      (unsigned long long)c[1].long_n, (unsigned long long)c[2].n, (unsigned long long)c[2].long_n,
                      (unsigned long long)c[3].n, (unsigned long long)c[3].long_n, (unsigned long long)c[4].n,
                      (unsigned long long)c[4].long_n, (unsigned long long)stats_.ctx_miss_late,
                      (unsigned long long)stats_.ctx_hit);
        }
    }
    if (ok) {
        if (fresh) cache_.put(job->key, scores);
        last_prepared_ = job->ctx;          // 打分时上文已在缓存里
        track_prep_locked(job->ctx, kPrepDone, now_ms(), true);
    } else if (model_) {
        stats_.decode_failures++;
        log_event("WARN: decode failed ctx_tok=%zu cands=%zu", job->ctx.size(), job->cands.size());
    }
    job->ok = ok;
    job->scores = std::move(scores);
    job->done = true;
    job->done_cv.notify_all();
    if (ms > 50 || job->abandoned)
        log_event("slow score compute=%.1f ctx=%.1f(%d tok, hit=%d) cand=%.1f(%d tok, %d decodes) abandoned=%d",
                  ms, st.ctx_ms, st.ctx_tokens, st.ctx_hit ? 1 : 0, st.cand_ms, st.cand_tokens, st.decode_calls,
                  job->abandoned ? 1 : 0);
}

void Engine::run_lattice(const std::shared_ptr<ScoreJob> & job) {
    const Clock::time_point t0 = Clock::now();
    bool ok = false;
    bool cancelled = false;
    std::vector<std::string> out_texts;
    std::vector<double> out_scores;
    DecodeStats total_st;

    if (model_ && !job->lattice.empty()) {
        apply_weights(*job);
        if (job->ctx != lattice_word_ctx_ || job->lex_key != lattice_word_lex_key_ || job->wgen != lattice_word_wgen_ ||
            lattice_word_cache_.size() > kLatticeWordCacheMax) {
            lattice_word_cache_.clear();
            lattice_word_ctx_ = job->ctx;
            lattice_word_lex_key_ = job->lex_key;
            lattice_word_wgen_ = job->wgen;
        }

        const size_t N = job->lattice.size() - 1;
        const int beam_w = std::max(1, job->beam);
        const int max_cands = std::max(1, model_->options().max_candidates);
        const int max_prefix = std::max(2, std::min(31, model_->n_ctx_train() - 12));

        struct BeamState {
            TokenSeq tokens;
            std::string text;
            double score = 0.0;
        };

        auto prune = [&](std::vector<BeamState> & vec) {
            if (vec.empty()) return;
            std::sort(vec.begin(), vec.end(),
                      [](const BeamState & a, const BeamState & b) { return a.score > b.score; });
            std::vector<BeamState> kept;
            kept.reserve((size_t)beam_w);
            for (auto & s : vec) {
                bool dup = false;
                for (const auto & k : kept) {
                    if (k.text == s.text) { dup = true; break; }
                }
                if (dup) continue;
                kept.push_back(std::move(s));
                if ((int)kept.size() >= beam_w) break;
            }
            vec.swap(kept);
        };

        // 前文超出窗口时按 kLatticeWindowStep 个字一块往后滑：起点在一块之内不变，前文池里的 KV 才能接着用
        // （模型是绝对位置编码，起点一变就要整段重算）。ime-125 抽样评测：与逐字滑动相比准确率持平
        auto make_prefix = [&](const TokenSeq & full) -> TokenSeq {
            if ((int)full.size() <= max_prefix) return full;
            const int excess = (int)full.size() - max_prefix;
            const int drop = (excess + kLatticeWindowStep - 1) / kLatticeWindowStep * kLatticeWindowStep;
            TokenSeq p;
            p.reserve((size_t)max_prefix);
            p.push_back(kBosToken);
            p.insert(p.end(), full.begin() + 1 + drop, full.end());
            return p;
        };
        // 共享 KV 存储时，每个位置所有束状态、所有边缺分的词合成一次 score_groups（前文走前文池，只解码新增的字）；
        // 否则逐组调用 score
        const bool grouped = model_->supports_groups();

        auto make_word_key = [](const TokenSeq & prefix, const TokenSeq & word) -> std::string {
            std::string key;
            key.reserve((prefix.size() + word.size() + 1) * 2);
            for (Token t : prefix) {
                key.push_back(static_cast<char>(t & 0xFF));
                key.push_back(static_cast<char>((t >> 8) & 0xFF));
            }
            key.push_back(static_cast<char>(0xFF));
            key.push_back(static_cast<char>(0xFF));
            for (Token t : word) {
                key.push_back(static_cast<char>(t & 0xFF));
                key.push_back(static_cast<char>((t >> 8) & 0xFF));
            }
            return key;
        };

        std::vector<std::vector<BeamState>> beams(N + 1);
        beams[0].push_back({job->ctx, "", 0.0});
        bool failed = false;

        for (size_t pos = 0; pos < N && !failed && !cancelled; pos++) {
            prune(beams[pos]);
            if (beams[pos].empty() || job->lattice[pos].empty()) continue;

            // 位置边界抢占检查：
            // 1）若已被等待方放弃且队列里有更新的词图任务，提前中止不浪费算力；
            // 2）若队列里有等待中的前台打分/生成任务，就地插队跑完（含故障注入、取消检查与补刷通知），不绕过 worker_main 后处理
            while (true) {
                std::shared_ptr<ScoreJob> fg_job;
                {
                    std::lock_guard<std::mutex> lk(mu_);
                    if (abort_flag_.load(std::memory_order_relaxed)) {
                        cancelled = true;
                        break;
                    }
                    bool newer_lattice = false;
                    for (auto it = score_queue_.begin(); it != score_queue_.end(); ++it) {
                        if ((*it)->is_lattice) {
                            newer_lattice = true;
                        } else if (!(*it)->abandoned && !(*it)->background && !fg_job) {
                            fg_job = std::move(*it);
                            score_queue_.erase(it);
                            stats_.queue_ms.add(ms_between(fg_job->submitted, Clock::now()));
                            fg_job->miss_kind = classify_miss_locked(fg_job->ctx, now_ms());
                            stats_.fg_preemptions++;
                            break;
                        }
                    }
                    if (!fg_job) {
                        if (job->abandoned && (newer_lattice || !score_queue_.empty())) cancelled = true;
                        break;
                    }
                }
                if (injected_stall()) {
                    std::lock_guard<std::mutex> lk(mu_);
                    fail_job_locked(*fg_job);
                } else {
                    run_score(fg_job);
                    apply_weights(*job);   // 插队任务可能是另一组权重
                }
                // 若插队期间收到熔断取消：留给外层 worker_main 统一清缓存并记 aborts，当前词图立即中止
                if (abort_flag_.load(std::memory_order_relaxed)) {
                    cancelled = true;
                    break;
                }
                // 插队任务若也已超时且结果有效、队空，照常发补刷通知
                std::shared_ptr<const LateResultObserver> late_cb;
                {
                    std::lock_guard<std::mutex> lk(mu_);
                    late_cb = late_observer_for_locked(*fg_job);
                }
                if (late_cb) (*late_cb)();
            }
            if (cancelled) break;

            // 先查缓存，收集这个位置所有（束状态 × 边）缺分的词
            struct Work {
                const BeamState * st;
                const LatticeSpan * span;
                TokenSeq prefix;
                std::vector<double> wscores;
                std::vector<size_t> miss_idx;
                std::vector<TokenSeq> miss_toks;
                std::vector<std::string> miss_keys;
            };
            std::vector<Work> work;
            for (const auto & st : beams[pos]) {
                const TokenSeq prefix = make_prefix(st.tokens);
                for (const auto & span : job->lattice[pos]) {
                    if (span.words.empty()) continue;
                    Work w{&st, &span, prefix, std::vector<double>(span.words.size(), 0.0), {}, {}, {}};
                    for (size_t i = 0; i < span.words.size(); i++) {
                        if (span.words[i].english) continue;   // 英文边不进模型
                        std::string wk = make_word_key(prefix, span.words[i].tokens);
                        auto it = lattice_word_cache_.find(wk);
                        if (it != lattice_word_cache_.end()) {
                            w.wscores[i] = it->second;
                        } else {
                            w.miss_idx.push_back(i);
                            w.miss_toks.push_back(span.words[i].tokens);
                            w.miss_keys.push_back(std::move(wk));
                        }
                    }
                    work.push_back(std::move(w));
                }
            }
            // 打分：每组至多 max_cands 个词
            struct Piece { size_t w; size_t off; std::vector<TokenSeq> toks; };
            std::vector<Piece> pieces;
            for (size_t k = 0; k < work.size(); k++)
                for (size_t off = 0; off < work[k].miss_toks.size(); off += (size_t)max_cands) {
                    const size_t cnt = std::min<size_t>((size_t)max_cands, work[k].miss_toks.size() - off);
                    pieces.push_back({k, off, std::vector<TokenSeq>(work[k].miss_toks.begin() + (long)off,
                                                                    work[k].miss_toks.begin() + (long)(off + cnt))});
                }
            auto take = [&](const Piece & pc, const std::vector<double> & sc) {
                Work & w = work[pc.w];
                for (size_t j = 0; j < pc.toks.size(); j++) {
                    w.wscores[w.miss_idx[pc.off + j]] = sc[j];
                    lattice_word_cache_[w.miss_keys[pc.off + j]] = sc[j];
                }
            };
            auto run_groups = [&](size_t a, size_t b) {
                std::vector<SuzuModel::ScoreGroup> groups;
                for (size_t k = a; k < b; k++) groups.push_back({&work[pieces[k].w].prefix, &pieces[k].toks});
                std::vector<std::vector<double>> sc;
                DecodeStats dst;
                const bool good = model_->score_groups(groups, &sc, &dst);
                total_st.cand_tokens += dst.cand_tokens + dst.ctx_tokens;
                total_st.decode_calls += dst.decode_calls;
                if (!good) return false;
                for (size_t k = a; k < b; k++) take(pieces[k], sc[k - a]);
                return true;
            };
            if (grouped) {
                if (!pieces.empty() && !run_groups(0, pieces.size())) failed = true;
            } else {
                for (size_t k = 0; k < pieces.size() && !failed; k++) {
                    std::vector<double> sc;
                    DecodeStats dst;
                    if (!model_->score(work[pieces[k].w].prefix, pieces[k].toks, &sc, &dst) || sc.size() != pieces[k].toks.size()) {
                        failed = true;
                        break;
                    }
                    total_st.cand_tokens += dst.cand_tokens;
                    total_st.decode_calls += dst.decode_calls;
                    take(pieces[k], sc);
                }
            }
            if (failed) break;
            for (const auto & w : work) {
                const BeamState & st = *w.st;
                auto & dst_beam = beams[w.span->end];
                for (size_t i = 0; i < w.span->words.size(); i++) {
                    const LatticeWord & lw = w.span->words[i];
                    BeamState nxt;
                    nxt.tokens = st.tokens;
                    if (!lw.english) {
                        nxt.tokens.insert(nxt.tokens.end(), lw.tokens.begin(), lw.tokens.end());
                    } else if (job->ctx_mode == 0) {
                        nxt.tokens.assign(1, kBosToken);
                    } else if (job->ctx_mode == 2) {
                        nxt.tokens.push_back(job->punct_token);
                    } else if (job->ctx_mode == 3) {
                        nxt.tokens.push_back(kUnkToken);
                    }
                    nxt.text = st.text + lw.text;
                    nxt.score = st.score + (lw.english ? 0.0 : w.wscores[i]) + (double)lw.prior;
                    dst_beam.push_back(std::move(nxt));
                }
            }
        }

        if (!failed && !cancelled) {
            prune(beams[N]);
            if (!beams[N].empty()) {
                ok = true;
                for (auto & s : beams[N]) {
                    out_texts.push_back(std::move(s.text));
                    out_scores.push_back(s.score);
                }
            }
        }
    }

    const double ms = ms_between(t0, Clock::now());
    {
        std::lock_guard<std::mutex> lk(mu_);
        stats_.cand_tokens += (uint64_t)total_st.cand_tokens;
        stats_.decode_calls += (uint64_t)total_st.decode_calls;
        if (ok && job->wgen == weights_gen_) {
            if (job->ctx != lattice_snap_ctx_ || job->lex_key != lattice_snap_lex_key_ ||
                lattice_snap_cache_.size() >= 64) {
                lattice_snap_cache_.clear();
                lattice_snap_ctx_ = job->ctx;
                lattice_snap_lex_key_ = job->lex_key;
            }
            lattice_snap_cache_[job->lattice_snap_key] = {out_texts, out_scores};
        }
        if (ok) {
            job->lattice_texts = std::move(out_texts);
            job->scores = std::move(out_scores);
        } else if (cancelled) {
            stats_.jobs_dropped++;
        }
        job->ok = ok;
        job->done = true;
        job->done_cv.notify_all();
    }
    // 主词图完成后立即唤醒等待方，再紧接着在同一工作线程算完捎带的纯拼音基线 p，
    // 既不拖慢同步路径，又保证异步补刷触发时 m 与 p 双双已在缓存里
    if (ok && !cancelled && job->follow_up) {
        run_lattice(job->follow_up);
    }
    if (ms > 80) {
        log_event("slow lattice compute=%.1f beam=%d tok=%d decodes=%d cancelled=%d",
                  ms, job->beam, total_st.cand_tokens, total_st.decode_calls, cancelled ? 1 : 0);
    }
}

// ---------------------------------------------------------------- 键盘误触纠错

void Engine::release_typo() {
    std::lock_guard<std::mutex> lk(mu_);
    release_typo_requested_ = true;
    typo_wanted_ = false;
    cv_.notify_all();
}

void Engine::want_typo() {
    std::lock_guard<std::mutex> lk(mu_);
    if (typo_wanted_) return;
    typo_wanted_ = true;
    cv_.notify_all();
}

void Engine::drop_typo_model() {
    typo_fused_ = nullptr;
    typo_model_.reset();
    typo_word_cache_.clear();
    typo_word_ctx_.clear();
    typo_word_lex_key_.clear();
}

bool Engine::ensure_typo_model() {
    if (typo_model_) return true;
    if (typo_load_failed_ || typo_plan_.model.empty()) return false;
    const Clock::time_point t0 = Clock::now();
    std::string err;
    auto load = [&](const std::string & path, const std::string & vocab) -> std::shared_ptr<SuzuModel> {
        ModelOptions o = typo_mo_;
        o.model_path = path;
        o.vocab_path = vocab;
        const SuzuModel * main_m = nullptr;
        for (const auto & e : pool_) {
            if (e.key.rfind(path + '\t' + vocab + '|', 0) == 0 && e.model) {
                main_m = e.model.get();
                break;
            }
        }
        std::unique_ptr<SuzuModel> m;
        if (main_m) {
            o.compact_prefix_max = std::max(2, std::min(31, main_m->n_ctx_train() - 12));
            m = main_m->clone_context(o, /*share_threadpool=*/true, &err);
        } else {
            o.repack = false;
            m = SuzuModel::load(o, &err);
        }
        return m ? std::shared_ptr<SuzuModel>(std::move(m)) : nullptr;
    };
    std::shared_ptr<SuzuModel> ma = load(typo_plan_.model, typo_plan_.vocab);
    std::shared_ptr<SuzuModel> mb = typo_plan_.fused && ma ? load(typo_plan_.model_b, typo_plan_.vocab_b) : nullptr;
    std::shared_ptr<Scorer> m;
    FusedModel * fm = nullptr;
    if (ma && (!typo_plan_.fused || mb)) {
        if (typo_plan_.fused) {
            std::unique_ptr<FusedModel> f = FusedModel::create(ma, mb, typo_sched_ != 0, &err);
            if (f) {
                f->set_weight_a(fused_ ? fused_->weight_a() : 0.5);
                fm = f.get();
                m = std::shared_ptr<Scorer>(std::move(f));
            }
        } else {
            m = ma;
        }
    }
    if (!m) {
        typo_load_failed_ = true;
        log_event("ERROR: typo context load failed: %s", err.c_str());
        return false;
    }
    TokenSeq warm = {kBosToken, kUnkToken, kUnkToken};
    std::vector<double> sc;
    m->score(warm, {{kUnkToken}, {kUnkToken, kUnkToken}}, &sc, nullptr);
    m->reset();
    m->set_abort(&abort_flag_, &heartbeat_);
    typo_model_ = std::move(m);
    typo_fused_ = fm;
    log_event("typo context ready in %.1f ms", ms_between(t0, Clock::now()));
    return true;
}

TypoResult Engine::typo_decode(const std::string & context, const std::string & input, int beam, int beam_corr,
                               int max_homophones, double budget_ms, const TypoOptions & opt, WaitPolicy policy,
                               const std::string & head) {
    sync_wait_lexicon();
    budget_ms = effective_budget(budget_ms);
    const Clock::time_point t0 = Clock::now();
    const Clock::time_point deadline =
        t0 + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double, std::milli>(budget_ms));
    TypoResult res;
    auto finish = [&](ScoreStatus s) {
        res.status = s;
        const WaitOutcome wo = (policy == WaitPolicy::AsyncRefresh && s == ScoreStatus::Timeout) ? WaitOutcome::Deferred
                                                                                                  : wait_outcome(s);
        notify_wait(wo);
        return res;
    };
    if (beam <= 0 || input.empty()) return finish(ScoreStatus::NotApplicable);
    for (char c : input)
        if (c < 'a' || c > 'z') return finish(ScoreStatus::NotApplicable);
    beam = std::min(beam, 8);
    beam_corr = std::max(1, std::min(beam_corr, 8));
    if (max_homophones <= 0) max_homophones = 7;

    std::shared_ptr<const Vocab> vocab;
    std::shared_ptr<const LexiconSnapshot> lex;
    int chars = 30;
    {
        std::lock_guard<std::mutex> lk(mu_);
        last_use_ms_ = now_ms();
        if (!enabled_) return finish(ScoreStatus::Disabled);
        if (fault_) return finish(ScoreStatus::Fault);
        if (paused_locked()) return finish(ScoreStatus::Busy);
        if (state_ != EngineState::Ready) {
            request_load_locked();
            return finish(state_ == EngineState::Loading ? ScoreStatus::Loading : ScoreStatus::NoModel);
        }
        vocab = vocab_;
        lex = lexicon_;
        chars = cfg_.context_chars;
    }
    if (!lex || !vocab) return finish(ScoreStatus::NoLexicon);
    TokenSeq ctx = vocab->encode(context);
    if (chars > 0 && (int)ctx.size() > chars) ctx.erase(ctx.begin(), ctx.end() - chars);
    ctx.insert(ctx.begin(), kBosToken);

    // 锁外构词图（不可变快照只读）
    auto tl = std::make_shared<TypoLattice>(lex->typo_lattice(input, max_homophones, 0, Keyboard(), opt));
    if (tl->lat.empty() || tl->syls.empty()) return finish(ScoreStatus::NotApplicable);

    auto job = std::make_shared<ScoreJob>();
    job->t0 = t0;
    job->is_lattice = true;
    job->is_typo = true;
    job->ctx = ctx;
    job->beam = beam;
    job->beam_corr = beam_corr;
    job->lex_key = lex->cache_key();
    job->typo_lat = std::move(tl);
    job->vocab = vocab;
    if (!head.empty()) {
        // 只收模型词表里的字：英文、数字、符号或词表外字的首位不比，调用方退回精确池分差
        TokenSeq h = vocab->encode(head);
        bool good = !h.empty() && h.size() <= 32;
        for (Token t : h) if (t <= kBosToken || vocab->is_unknown(t)) good = false;
        if (good) job->typo_head = std::move(h);
    }
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (state_ != EngineState::Ready || vocab_ != vocab || lexicon_ != lex) return finish(ScoreStatus::Loading);
        if (fault_) return finish(ScoreStatus::Fault);
        if (paused_locked()) return finish(ScoreStatus::Busy);
        job->submitted = Clock::now();
        job->weight_a = cfg_.weight_a;
        job->wgen = weights_gen_;
        push_job_locked(job);
        cv_.notify_all();
    }
    std::unique_lock<std::mutex> lk(mu_);
    wait_job(lk, job, deadline, budget_ms);
    if (!job->done) {
        job->abandoned = true;
        lk.unlock();
        return finish(ScoreStatus::Timeout);
    }
    if (!job->ok) {
        lk.unlock();
        return finish(ScoreStatus::Error);
    }
    res = std::move(job->typo_out);
    lk.unlock();
    return finish(ScoreStatus::Ok);
}

void Engine::run_typo(const std::shared_ptr<ScoreJob> & job) {
    const Clock::time_point t0 = Clock::now();
    bool ok = false;
    bool cancelled = false;
    TypoResult out;
    DecodeStats total_st;
    const TypoLattice & tl = *job->typo_lat;
    const Lattice & lat = tl.lat;

    if (model_ && !lat.empty() && ensure_typo_model()) {
        apply_weights(*job);
        auto reset_cache = [&](std::unordered_map<std::string, double> & cache, TokenSeq & cctx, std::string & ckey,
                               uint64_t & cw) {
            if (job->ctx != cctx || job->lex_key != ckey || job->wgen != cw || cache.size() > kLatticeWordCacheMax) {
                cache.clear();
                cctx = job->ctx;
                ckey = job->lex_key;
                cw = job->wgen;
            }
        };
        // 零编辑池用主模型与词图的词分缓存（与普通词图任务共用，分数口径相同），纠错词用第二套上下文与它自己的缓存
        reset_cache(lattice_word_cache_, lattice_word_ctx_, lattice_word_lex_key_, lattice_word_wgen_);
        reset_cache(typo_word_cache_, typo_word_ctx_, typo_word_lex_key_, typo_word_wgen_);
        const size_t N = lat.size() - 1;
        const int w0 = std::max(1, job->beam), w1 = std::max(1, job->beam_corr);
        const int max_cands = std::max(1, model_->options().max_candidates);
        const int max_prefix = std::max(2, std::min(31, model_->n_ctx_train() - 12));

        struct State {
            TokenSeq tokens;
            std::string text;
            double score = 0, pri = 0;
            int edits = 0;
            bool corr = false;
            float cost = 0;
        };
        // 按分数排序、去重留 width 条；by_edits 时去重键是（编辑次数, 文字），同字前缀不同预算的状态各自保留
        auto prune = [](std::vector<State> & v, int width, bool by_edits) {
            if (v.empty()) return;
            std::sort(v.begin(), v.end(), [](const State & a, const State & b) { return a.score > b.score; });
            std::vector<State> kept;
            for (auto & s : v) {
                bool dup = false;
                for (const auto & k : kept)
                    if (k.text == s.text && (!by_edits || k.edits == s.edits)) { dup = true; break; }
                if (dup) continue;
                kept.push_back(std::move(s));
                if ((int)kept.size() >= width) break;
            }
            v.swap(kept);
        };
        auto make_prefix = [&](const TokenSeq & full) -> TokenSeq {
            if ((int)full.size() <= max_prefix) return full;
            const int excess = (int)full.size() - max_prefix;
            const int drop = (excess + kLatticeWindowStep - 1) / kLatticeWindowStep * kLatticeWindowStep;
            TokenSeq p;
            p.push_back(kBosToken);
            p.insert(p.end(), full.begin() + 1 + drop, full.end());
            return p;
        };
        auto word_key = [](const TokenSeq & prefix, const TokenSeq & word) {
            std::string key;
            key.reserve((prefix.size() + word.size() + 1) * 2);
            for (Token t : prefix) { key.push_back((char)(t & 0xFF)); key.push_back((char)((t >> 8) & 0xFF)); }
            key.push_back((char)0xFF);
            key.push_back((char)0xFF);
            for (Token t : word) { key.push_back((char)(t & 0xFF)); key.push_back((char)((t >> 8) & 0xFF)); }
            return key;
        };
        struct Req { TokenSeq prefix; std::vector<TokenSeq> words; std::vector<double> sc; };
        // 与 run_lattice 相同：查缓存，缺的按 max_cands 切块，一次 score_groups（不支持时逐块 score）
        auto score_reqs = [&](Scorer & m, std::unordered_map<std::string, double> & cache, std::vector<Req> & reqs) {
            struct Miss { size_t r; std::vector<size_t> idx; std::vector<TokenSeq> toks; std::vector<std::string> keys; };
            std::vector<Miss> miss;
            for (size_t r = 0; r < reqs.size(); r++) {
                Req & q = reqs[r];
                q.sc.assign(q.words.size(), 0.0);
                Miss ms{r, {}, {}, {}};
                for (size_t i = 0; i < q.words.size(); i++) {
                    std::string k = word_key(q.prefix, q.words[i]);
                    auto it = cache.find(k);
                    if (it != cache.end()) q.sc[i] = it->second;
                    else { ms.idx.push_back(i); ms.toks.push_back(q.words[i]); ms.keys.push_back(std::move(k)); }
                }
                if (!ms.idx.empty()) miss.push_back(std::move(ms));
            }
            struct Piece { size_t m; size_t off; std::vector<TokenSeq> toks; };
            std::vector<Piece> pieces;
            for (size_t k = 0; k < miss.size(); k++)
                for (size_t off = 0; off < miss[k].toks.size(); off += (size_t)max_cands) {
                    const size_t cnt = std::min<size_t>((size_t)max_cands, miss[k].toks.size() - off);
                    pieces.push_back({k, off, std::vector<TokenSeq>(miss[k].toks.begin() + (long)off,
                                                                    miss[k].toks.begin() + (long)(off + cnt))});
                }
            if (pieces.empty()) return true;
            auto take = [&](const Piece & p, const std::vector<double> & sc) {
                const Miss & ms = miss[p.m];
                for (size_t j = 0; j < p.toks.size(); j++) {
                    reqs[ms.r].sc[ms.idx[p.off + j]] = sc[j];
                    cache[ms.keys[p.off + j]] = sc[j];
                }
            };
            if (m.supports_groups()) {
                std::vector<ScoreGroup> groups;
                for (auto & p : pieces) groups.push_back({&reqs[miss[p.m].r].prefix, &p.toks});
                std::vector<std::vector<double>> sc;
                DecodeStats dst;
                const bool good = m.score_groups(groups, &sc, &dst);
                total_st.cand_tokens += dst.cand_tokens + dst.ctx_tokens;
                total_st.decode_calls += dst.decode_calls;
                if (!good || sc.size() != pieces.size()) return false;
                for (size_t k = 0; k < pieces.size(); k++) take(pieces[k], sc[k]);
            } else {
                for (auto & p : pieces) {
                    std::vector<double> sc;
                    DecodeStats dst;
                    if (!m.score(reqs[miss[p.m].r].prefix, p.toks, &sc, &dst) || sc.size() != p.toks.size()) return false;
                    total_st.cand_tokens += dst.cand_tokens;
                    total_st.decode_calls += dst.decode_calls;
                    take(p, sc);
                }
            }
            return true;
        };

        std::vector<std::vector<State>> pools[2];
        pools[0].assign(N + 1, {});
        pools[1].assign(N + 1, {});
        pools[0][0].push_back({job->ctx, "", 0.0});
        bool failed = false;
        struct Item { const State * st; size_t j, i; bool first; size_t r, k; };
        for (size_t pos = 0; pos < N && !failed && !cancelled; pos++) {
            prune(pools[0][pos], w0, true);
            prune(pools[1][pos], w1, true);
            if (lat[pos].empty()) continue;
            {
                std::lock_guard<std::mutex> lk(mu_);
                // 空闲时继续填充词分缓存，避免长串重试反复超时。下一键打分或生成也应抢占迟到的纠错。
                if (abort_flag_.load(std::memory_order_relaxed) ||
                    (job->abandoned && (!score_queue_.empty() || release_typo_requested_))) {
                    cancelled = true;
                    break;
                }
            }
            // 第一批：零编辑池状态的精确词（与普通词图任务的批次组成相同）；第二批：其余，走纠错上下文
            std::vector<Req> r1, r2;
            std::vector<Item> items;
            for (int p = 0; p < 2; p++)
                for (const auto & st : pools[p][pos]) {
                    const TokenSeq pre = make_prefix(st.tokens);
                    for (size_t j = 0; j < lat[pos].size(); j++) {
                        const auto & sp = lat[pos][j];
                        long a = -1, b = -1;
                        for (size_t i = 0; i < sp.words.size(); i++) {
                            const WordSource & s = tl.src[pos][j][i];
                            if (s.kind == WordSource::Typo && st.edits >= 1) continue;   // 每条路径至多一处纠错
                            if (sp.words[i].english) continue;
                            const bool first = p == 0 && s.kind == WordSource::Exact;
                            std::vector<Req> & R = first ? r1 : r2;
                            long & id = first ? a : b;
                            if (id < 0) { id = (long)R.size(); R.push_back({pre, {}, {}}); }
                            items.push_back({&st, j, i, first, (size_t)id, R[(size_t)id].words.size()});
                            R[(size_t)id].words.push_back(sp.words[i].tokens);
                        }
                    }
                }
            if (!score_reqs(*model_, lattice_word_cache_, r1)) { failed = true; break; }
            if (!r2.empty() && !score_reqs(*typo_model_, typo_word_cache_, r2)) { failed = true; break; }
            for (const auto & it : items) {
                const Req & q = it.first ? r1[it.r] : r2[it.r];
                const LatticeWord & lw = lat[pos][it.j].words[it.i];
                const WordSource & s = tl.src[pos][it.j][it.i];
                State n;
                n.tokens = it.st->tokens;
                n.tokens.insert(n.tokens.end(), lw.tokens.begin(), lw.tokens.end());
                n.text = it.st->text + lw.text;
                n.score = it.st->score + q.sc[it.k] + (double)lw.prior;
                n.pri = it.st->pri + (double)lw.prior;
                n.edits = it.st->edits + (s.kind == WordSource::Typo ? 1 : 0);
                n.corr = it.st->corr || s.kind != WordSource::Exact;
                n.cost = it.st->cost + (s.kind == WordSource::Typo ? s.cost : 0.f);
                pools[n.corr ? 1 : 0][lat[pos][it.j].end].push_back(std::move(n));
            }
        }
        if (!failed && !cancelled) {
            prune(pools[0][N], w0, false);
            std::vector<State> fin;
            for (auto & s : pools[1][N]) if (s.edits > 0) fin.push_back(std::move(s));
            prune(fin, 1, false);
            for (const auto & s : pools[0][N]) {
                out.exact_texts.push_back(s.text);
                out.exact_scores.push_back(s.score);
            }
            if (!fin.empty()) {
                bool shadow = false;   // 与精确候选同文时不算纠错
                for (const auto & t : out.exact_texts) if (t == fin[0].text) shadow = true;
                if (!shadow) {
                    out.corr_text = fin[0].text;
                    out.corr_score = fin[0].score;
                    out.cost = fin[0].cost;
                    if (!pools[0][N].empty()) {
                        out.margin = (fin[0].score - fin[0].pri) - (pools[0][N][0].score - pools[0][N][0].pri);
                        out.has_margin = true;
                    }
                    // 真实首位：整段当一个词，按主模型、零编辑池同一前缀与缓存打分（逐字条件概率之和，与路径分同一口径）
                    if (!job->typo_head.empty()) {
                        std::vector<Req> hr{{make_prefix(job->ctx), {job->typo_head}, {}}};
                        if (score_reqs(*model_, lattice_word_cache_, hr) && hr[0].sc.size() == 1) {
                            out.head_margin = (fin[0].score - fin[0].pri) - hr[0].sc[0];
                            out.has_head_margin = true;
                        }
                    }
                }
            }
            ok = true;
        }
    }

    const double ms = ms_between(t0, Clock::now());
    {
        std::lock_guard<std::mutex> lk(mu_);
        stats_.cand_tokens += (uint64_t)total_st.cand_tokens;
        stats_.decode_calls += (uint64_t)total_st.decode_calls;
        if (ok) job->typo_out = std::move(out);
        else if (cancelled) stats_.jobs_dropped++;
        job->ok = ok;
        job->done = true;
        job->done_cv.notify_all();
    }
    if (ms > 80) log_event("slow typo compute=%.1f tok=%d decodes=%d cancelled=%d", ms, total_st.cand_tokens,
                           total_st.decode_calls, cancelled ? 1 : 0);
}

void Engine::run_prepare(const TokenSeq & ctx) {
    if (!model_) return;
    DecodeStats st;
    const Clock::time_point t0 = Clock::now();
    bool ok = model_->prepare(ctx, &st);
    double ms = ms_between(t0, Clock::now());
    std::lock_guard<std::mutex> lk(mu_);
    stats_.prepare_done++;
    stats_.prepare_ms.add(ms);
    if (st.ctx_hit) stats_.prep_hit++;
    else if (st.ctx_partial) stats_.prep_partial++;
    else if (ok) stats_.prep_full++;
    if (ok) last_prepared_ = ctx;
    track_prep_locked(ctx, ok ? kPrepDone : kPrepFailed, now_ms());
}

Engine & shared_engine() {
    static Engine * e = new Engine;   // 故意不析构：退出顺序由 atexit 里的 shutdown 控制
    return *e;
}

}  // namespace suzu
