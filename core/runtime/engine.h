// 调度层：一个独占模型的工作线程，外加带时限的请求接口。
//
// 线程模型
//   - 模型（SuzuModel）只在工作线程上创建、使用和释放，别的线程从不碰它，因此没有模型锁，也没有忙等。
//   - 调用方（输入法线程、守护进程的连接线程）只做三件事：查结果缓存、提交任务、在时限内等待。
//     Engine 的锁只保护队列与状态，持锁时间是微秒级，工作线程计算时不持锁。
//   - 每个调用都有明确的上限：prepare / is_ready / touch / status 立即返回；score 最多等 budget_ms。
//     超时的打分任务继续算完，结果进缓存，下一次同样的请求直接命中。
//
// 任务优先级：配置变更（卸载/重载）> 加载 > 打分（先来先算；等待方已放弃且后面还有新请求的直接丢弃）> 预解码（只留最新一个）。
// 模型的生命周期：按需加载（第一次 prepare / score 时）；可选的空闲卸载由工作线程自己计时完成。
#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "lexicon/lexicon.h"
#include "lexicon/lexicon_typo.h"
#include "model/fused_model.h"
#include "model/gpu_backend.h"
#include "model/suzu_model.h"
#include "runtime/clock.h"
#include "runtime/result_cache.h"
#include "runtime/stats.h"

namespace suzu {

enum class ScoreStatus {
    Ok,
    NoModel,         // 未配置模型、文件缺失或加载失败
    Loading,         // 正在加载（或刚触发加载）
    Disabled,        // 手动关闭
    NoContext,       // 上文不足 2 个字
    FewCandidates,   // 候选不足 2 个
    Timeout,         // 时限内没算完
    Error,           // 推理出错
    NoLexicon,       // 生成：没有词典索引（未配置、读不到或加载失败）
    NotApplicable,   // 生成：输入不适用（全拼、切分不出、字数超出范围）
    Busy,            // 机器忙：熔断器暂时停发模型请求，模型仍在内存里
    Fault,           // 推理任务疑似卡死：熔断器关上了闸门
};

// 返回给 Lua 的原因码（Ok 为空串）
const char * score_reason(ScoreStatus s);

struct ScoreResult {
    ScoreStatus status = ScoreStatus::Error;
    std::vector<std::string> cands;    // 实际参与打分的候选（超过上限的被截掉）
    std::vector<double> scores;        // 与 cands 对齐
    bool cache_hit = false;
    // 超时且按近期每次解码、每个词元的耗时估计，这次本来就算不完（长句）：属于超预算，不说明机器忙。
    // 任务照常在后台算完进缓存并发补刷，熔断器按 Deferred 计
    bool over_budget = false;
};

// 候选生成的结果：按模型分降序的前 k 个词
struct GenResult {
    ScoreStatus status = ScoreStatus::Error;
    std::vector<std::string> words;
    std::vector<double> scores;        // 与 words 对齐
    std::vector<int> ranks;            // 词频名次（在这次输入匹配到的全部词里，从 1 起）
    int matched = 0;                   // 匹配到的词数
    bool cache_hit = false;
};

// 整句词图神经束搜索结果：按路径对数概率降序的前 beam 条整句候选
struct LatticeResult {
    ScoreStatus status = ScoreStatus::Error;
    std::vector<std::string> texts;
    std::vector<double> scores;        // 与 texts 对齐
    bool cache_hit = false;
};

// 中英混输词图搜索：混合词图的前 beam 条整句，以及把整个输入当拼音时最好的整句分数（比较置信度用）
struct MixedResult {
    ScoreStatus status = ScoreStatus::Error;
    std::vector<std::string> texts;
    std::vector<double> scores;
    bool has_plain = false;
    double plain = 0.0;
    bool latin_scored = false;   // 首选里的英文按中文替身打过分，可与纯中文的分数直接比
};

// 键盘误触纠错：纠错词图上的分池束搜索（零编辑池与纠错池各自剪枝），零编辑池用主模型上下文，
// 纠错词用另一套模型上下文（同一份权重，KV 与词分缓存独立），零编辑路径的分数因此不受纠错计算影响。
// 是否让纠错候选顶替精确首选由调用方按 margin / cost 判定
struct TypoResult {
    ScoreStatus status = ScoreStatus::Error;
    std::vector<std::string> exact_texts;   // 零编辑池终点，按分数降序
    std::vector<double> exact_scores;
    std::string corr_text;                  // 纠错池最好的一条（恰好一次纠错）；空 = 没有
    double corr_score = 0;
    float cost = 0;                         // 它消费的纠错音节边的原始代价
    double margin = 0;                      // 模型分差：纠错候选减精确首选（都去掉先验），两者都有时才有意义
    bool has_margin = false;
    double head_margin = 0;                 // 纠错候选减调用方给的首位（首位整段按主模型在同一上文下打分）
    bool has_head_margin = false;
};

// 第一阶段合并请求：打分与生成一次提交，共用一个时限
enum class ScoreGenMode {
    Both,       // 打分与生成一起排队（打分在前）；打分当场失败时不生成
    GenFirst,   // 先生成，生成成功才打分（编码不合打分规则时的试探）
};

struct ScoreGenResult {
    ScoreResult score;
    GenResult gen;
    bool score_tried = false;          // false：没有打分（GenFirst 且生成没成功）
    bool gen_tried = false;            // false：没有生成（Both 且打分当场失败）
};

struct CpuTopology {
    int logical_cores = 0;
    int perf_cores = 0;                // 大核/性能核数（无法区分异构时等于 logical_cores）
};

struct DefaultThreadPlan {
    int n_threads = 4;                 // 中大批量默认线程数（线程池上限）
    int small_batch_threads = 4;       // 小批量（<= 4 tokens）默认线程数
};

// 探测当前设备 CPU 拓扑（macOS 读 perflevel0/physicalcpu，Android/Linux 优先 cpu_capacity、回退 cpuinfo_max_freq）
CpuTopology detect_cpu_topology();
// 从每核指标（算力或最高频）统计大核数，供探测实现与单元测试复用
int count_perf_cores_from_metrics(const std::vector<int> & metrics, double ratio_threshold);
// 按拓扑与平台生成默认线程方案：桌面取 clamp(P, 2, 6)，移动取 clamp(P - 1, 2, 6) 给 UI 留一颗大核
DefaultThreadPlan default_thread_plan(const CpuTopology & topo, bool is_mobile);
DefaultThreadPlan default_thread_plan();
// 平台默认推理线程数（兼容旧接口）
int default_inference_threads();

// 模型实际训练过的位置数。DiffLM V2 预训练只到 128 位，GGUF 里的 context_length（1024）不代表训练长度，
// 模型那一层的 n_ctx_train 检查拦不住。句首符 + 上文 + 候选（最后一个字只预测，不送进模型）不能超过它
constexpr int kTrainedPositions = 128;
constexpr int kCandidateMaxChars = 32;   // 评分深度：候选最多打分的字数（ime-113：12 改 32，长句 Top-1 提高约 9 个百分点）
constexpr int kContextCharsMax = kTrainedPositions - kCandidateMaxChars;   // 96

// 实际使用的上文窗口：配置超过上限或不设上限（<= 0）时按上限算
inline int effective_context_chars(int want) { return want > 0 && want < kContextCharsMax ? want : kContextCharsMax; }

struct EngineConfig {
    bool identify_model = false;
    std::string model_path;
    std::string vocab_path;
    int n_threads = default_thread_plan().n_threads;
    int small_batch_threads = default_thread_plan().small_batch_threads;
    // 上文窗口（词元数，约等于字数）。96：v5 上文窗口实验（2026-12-20）PG100+Nous
    // 全集 +0.92 点、线索只在 30 字外的题 +15 点，上文 ≤30 字的题分数逐位不变；DiffLM V2 预训练只到 128 位，
    // 128 字上文会崩，96 + 候选 32 字正好用满。超过 kContextCharsMax 的按上限算
    int context_chars = kContextCharsMax;
    int max_candidates = 16;
    bool repack = false;
    int poll = 0;                      // 常驻线程池做完一批后自旋等待的程度（0~100）
    int idle_unload_sec = 0;           // 0 = 不自动卸载
    std::string lexicon_dir;           // 候选生成的词典目录（雾凇的 cn_dicts）；空 = 不生成
    std::string lexicon_user_dir;      // 用户目录：附加词库与用户导入词库在这里；空 = 取 lexicon_dir 的上一级（安卓）
    int gen_beam = 0;                  // 候选生成每层最多展开的节点数；0 = 不生成
    bool share_decode = true;          // score_gen 的打分与生成共用一次解码（false 用于对照测量；不影响加载）

    // 组合推理（Pleroma）：再选一个模型 B，与上面的模型 A 按权重组合打分（见 model/fused_model.h）。
    // B 的路径为空时与原来的单模型完全相同。weight_a 是 A 的权重（0~1，B 为 1 − weight_a）：
    // 为 1 时只加载 A、为 0 时只加载 B，都走单模型路径；两者之间时同时加载并按权重融合。
    // 权重在 (0, 1) 之间变化时即时生效，不重新加载；跨过 0 或 1 时换成另一组模型（已在内存里的实例会复用）
    std::string model_b_path;
    std::string vocab_b_path;
    double weight_a = 1.0;
    // 两个模型怎么算：0 依次（各用全部线程），1 同时（线程对半分，总线程数不变），2 同时（各用全部线程）。
    // M1 Pro 实测（ime Pleroma 探针）：1 比 0 的 P50 低约 18%、P99 与 CPU 时间也更低；2 线程超订，延迟高一个数量级
    int fusion_schedule = 1;
    // 硬件加速（ime-188，设置项 suzu_ai/hw_accel）：有可用独显时把模型放到 GPU 上；加载后实测不比 CPU 快就退回 CPU
    bool hw_accel = false;
};

// 硬件加速这次加载的结果（状态 JSON 的 hw_accel 字段）
struct HwAccelState {
    bool requested = false;   // 设置打开了
    bool active = false;      // 模型实际在 GPU 上
    std::string device;       // 选中的显卡
    std::string reason;       // 没启用的原因：warming_up、gpu_probe 的 reason、gpu_load_failed、slower_than_cpu
    double warmup_ms = 0, gpu_ms = 0, cpu_ms = 0;
};
// GPU 单次解码要低于 CPU 的这个比例才启用（留余量，避免两边差不多时白白占用显卡）
constexpr double kHwAccelMinGain = 0.9;

// 实际要加载哪些模型（权重为 0 的不算）
struct ModelPlan {
    bool fused = false;
    std::string model, vocab;          // 单模型，或组合里的 A
    std::string model_b, vocab_b;      // 组合里的 B
};
ModelPlan model_plan(const EngineConfig & cfg);

enum class EngineState { Idle, Loading, Ready, Failed, Disabled };
const char * state_name(EngineState s);

// 词图请求的等待策略：由调用方显式指定，不凭预算大小猜测
enum class WaitPolicy {
    Sync,          // 同步等待：超时计入熔断器（真实执行超时）
    AsyncRefresh,  // 显式异步补刷：超时按 Deferred 上报（不计软暂停，但保留卡死检测）
};

// 一次带时限的请求（score、generate、score_gen 各算一次）对调用方意味着什么，供 AI 熔断计数
enum class WaitOutcome {
    Ok,        // 拿到了结果（含命中缓存）
    Timeout,   // 等到时限仍没算完：调用方白等了一个完整的时限
    Deferred,  // 显式异步延后，或预计本来就超预算的打分超时：先返回由后台续算补刷，不计软超时但仍检查卡死
    Other,     // 没等：关闭、加载中、无模型、上文或候选不足、输入不适用、出错
};
using WaitObserver = std::function<void(WaitOutcome)>;
// 超时任务算完的通知：调用方已超时返回（abandoned）的打分、生成或词图任务在后台算完，且队列里没有更新的请求。
// 结果已进缓存，调用方按同样的输入再请求一次就能直接拿到
using LateResultObserver = std::function<void()>;

class Engine {
public:
    Engine();
    ~Engine();
    Engine(const Engine &) = delete;
    Engine & operator=(const Engine &) = delete;

    // ---- 配置（线程安全）。影响加载的项（路径、线程数、重排、候选上限、上文字数）变化后，已加载的模型在工作线程上卸载，下次按需重载。
    EngineConfig config() const;
    void set_config(const EngineConfig & cfg);
    void set_enabled(bool on);         // 关 = 立即卸载并拒绝推理
    // 只换候选生成的词典，不重载模型；换的期间生成不可用（no_lexicon）。
    // 目录没变时比较词典文件的清单、大小与修改时间：变了（例如启用或关闭了附加词库）就重读，旧索引用到新索引读完为止；没变什么都不做
    void set_lexicon_dir(const std::string & dir, const std::string & user_dir = "");
    // 文件可能变了（例如用户词库刚切换）：按当前目录重新核对一次签名，变了就重读
    void refresh_lexicon();
    bool enabled() const;

    // ---- 请求
    // 预解码：不阻塞。返回 true 表示已排上（模型就绪且上文合格）；模型未加载时触发加载并返回 false。
    bool prepare(const std::string & context);
    // 打分：最多等待 budget_ms（<= 0 表示一直等到算完，只用于测试与工具）。
    ScoreResult score(const std::string & context, const std::vector<std::string> & cands, double budget_ms);
    // 非阻塞异步打分（造词工坊多解组内消歧用）：命中缓存立刻返回 Ok；未命中则去重入队并立刻返回 Timeout（0ms 等待），
    // 不计入熔断统计，后台算完进缓存后触发 late_result_observer 通知补刷。
    ScoreResult score_async(const std::string & context, const std::vector<std::string> & cands, bool submit = true);
    // 候选生成：按输入串（拼音、简拼或两者混合）在词典里匹配，由模型按上文挑出前 k 个。时限与缓存同 score。
    // 全拼输入（能完整切成纯音节）不生成，返回 NotApplicable。
    GenResult generate(const std::string & context, const std::string & input, int k, double budget_ms);
    // 联想：上屏后按上文推荐接下来的 k 个词（单字与 2～3 字词，候选池见 LexiconSnapshot::predict_pool）。
    // 排序分 = 对数概率 + 0.5·ln(词频) + 字数。作为可放弃的后台任务排在前台任务之后，不计入熔断统计，超时后算完也不发补刷通知
    GenResult predict(const std::string & context, int k, double budget_ms);
    // 打分加生成：一次提交，总共最多等 budget_ms。结果与分别调用 score、generate 相同（缓存也共用）
    ScoreGenResult score_gen(const std::string & context, const std::vector<std::string> & cands, const std::string & input,
                             int k, ScoreGenMode mode, double budget_ms);
    // 整句词图神经束搜索：在词图上用 PG200 逐词打分并按束宽保留前 beam 条完整整句候选（允许无上文）。
    // max_abbrev：含简拼的词边每条保留的词数（见 Lexicon::build_lattice），<= 0 时与 max_homophones 相同
    // 中英混输：输入含大写字母时在词图上加英文边（见 Lexicon::build_mixed_lattice），英文边不进模型。
    // 再把整个输入转小写按纯拼音搜一次，给出 plain 分数。两次共用 budget_ms
    MixedResult mixed_decode(const std::string & context, const std::string & input, int beam, int max_homophones,
                             double budget_ms, const MixedOptions & opt, WaitPolicy policy = WaitPolicy::Sync);
    LatticeResult lattice_decode(const std::string & context, const std::string & input, int beam,
                                 int max_homophones, double budget_ms, int max_abbrev = 0,
                                 WaitPolicy policy = WaitPolicy::Sync);
    // 键盘误触纠错（见 TypoResult）。输入须是小写字母串；没有可用的纠错音节边时返回 NotApplicable
    // head：用户眼下看到的首位（覆盖整段输入）。给了且能编码时，另算纠错候选相对它的分差 head_margin
    TypoResult typo_decode(const std::string & context, const std::string & input, int beam, int beam_corr,
                           int max_homophones, double budget_ms, const TypoOptions & opt,
                           WaitPolicy policy = WaitPolicy::Sync, const std::string & head = {});
    void release_typo();   // 仅释放独立纠错上下文，下一次纠错按需重建
    // 纠错开着：工作线程空闲时提前建好并预热纠错上下文，免得第一次纠错那一键付出创建与冷启动的代价。可反复调用
    void want_typo();
    // 词的词典权重（词频先验）；词典未就绪或词不在索引里返回 -1。
    int word_weight(const std::string & word) const;
    // 同音词（见 Lexicon::homophones）；词典或词表未就绪时返回空
    std::vector<std::string> homophones(const std::string & word, size_t max) const;
    // 与 score 相同，但不回调等待观察者：后台功能（如光标换词）的请求不计入熔断统计。
    // 作为可放弃的后台任务排在前台打分之后，超时后算完也不发补刷通知
    ScoreResult score_quiet(const std::string & context, const std::vector<std::string> & cands, double budget_ms);
    // 撤掉还在排队的后台打分（score_quiet），等待方立即以 Error 返回；已经在算的一批算完才释放
    void drop_background_jobs();
    void touch();                      // 刷新“最近使用”时间（空闲卸载用）
    bool is_ready() const;
    EngineState state() const;

    // 状态：JSON 字段列表（不含外层花括号），只含数字与状态名
    std::string status_fields() const;
    EngineStats stats() const;
    ModelIdentity model_identity() const;

    // 停止工作线程并释放模型（可再次使用：下一个请求会重新启动工作线程）。
    // 进程共用的实例（shared_engine）先请求取消正在算的任务，最多等 2 秒：工作线程仍不退出就放弃等待，
    // 让进程能够退出（这个实例故意不析构，不会被已放手的线程访问到已释放的内存）
    void shutdown();

    // 每次 score / generate / score_gen / lattice_decode 返回前在调用线程上回调一次（不持引擎的锁），空函数表示不观察。
    // 回调里不要再调用本引擎的请求接口
    void set_wait_observer(WaitObserver observer);
    // 超时任务在后台算完后在工作线程上回调（不持引擎的锁），空函数表示不观察。回调里不要再调用本引擎的请求接口
    void set_late_result_observer(LateResultObserver observer);

    // ---- AI 熔断用的闸门。两者都不卸载模型，也不碰工作线程上的模型资源
    // 暂停 ms 毫秒：期间请求立即以 Busy 返回，预解码不排队，已放弃的排队任务丢掉。<= 0 取消暂停
    void pause_for(double ms);
    // 故障闸门：开着时请求立即以 Fault 返回；打开时若有任务在算，请求取消它（由解码回调执行，算完当前节点即停）。
    // 被取消的任务以失败结束，工作线程随后清空模型的上文缓存
    void set_fault(bool on);
    // 工作线程正在算的任务多久没有进展了（毫秒）：从任务开始或上次观察到解码心跳算起，没有任务时为 0。
    // 心跳只在调用本函数时采样，所以结果只会偏小，不会把有进展的任务算成卡住
    double stall_ms();
    bool job_running() const;
    size_t queue_length() const;       // 排队中的打分与生成任务数（诊断用）

    // 测试用的故障注入：每个任务开始前停顿 stall_ms 毫秒。abortable 为 true 时停顿期间响应取消；
    // progress 为 true 时停顿期间照常产生心跳（慢但在推进），否则没有心跳（卡住）
    struct FaultInjection {
        double stall_ms = 0;
        bool abortable = true;
        bool progress = false;
    };
    void set_fault_injection(const FaultInjection & f);

    // 组合推理的状态（JSON 对象）：模式、各模型路径与加载结果、权重、调度方式、最近一次失败的原因。
    // 加载完成、失败或卸载时回调观察者（在工作线程上，锁外），供前端写状态文件
    std::string fusion_status_json() const;
    using LoadObserver = std::function<void(const std::string & status_json)>;
    void set_load_observer(LoadObserver observer);

private:
    struct ScoreJob;

    void ensure_worker_locked();
    void request_load_locked();
    void worker_main();
    void do_load(const EngineConfig & cfg);
    void do_unload(const char * why, bool keep_pool);
    struct PendingGpuSwap;
    void start_gpu_warmup(const EngineConfig & cfg, const ModelPlan & plan, const ModelOptions & gpu_mo, uint64_t gen,
                          const HwAccelState & base_accel);
    void cancel_and_join_gpu();
    void apply_pending_gpu(std::unique_ptr<PendingGpuSwap> swap);
    void start_lexicon_load_locked(const EngineConfig & cfg, uint64_t gen);
    void run_score(const std::shared_ptr<ScoreJob> & job);
    void run_lattice(const std::shared_ptr<ScoreJob> & job);
    void run_typo(const std::shared_ptr<ScoreJob> & job);
    bool ensure_typo_model();          // 工作线程：按需创建纠错用的第二套模型上下文
    void drop_typo_model();
    LatticeResult lattice_decode_impl(const std::string & context, const std::string & input, int beam,
                                      int max_homophones, double budget_ms, int max_abbrev,
                                      const MixedOptions * mixed = nullptr,
                                      bool * has_plain_out = nullptr, double * plain_out = nullptr);
    std::shared_ptr<ScoreJob> begin_score(const std::string & context, const std::vector<std::string> & cands,
                                          Clock::time_point t0, ScoreResult * res, bool enqueue = true,
                                          bool background = false, bool async = false);
    void finish_score(const std::shared_ptr<ScoreJob> & job, Clock::time_point deadline, double budget_ms, ScoreResult * res);
    std::shared_ptr<ScoreJob> begin_generate(const std::string & context, const std::string & input, int k,
                                             Clock::time_point t0, GenResult * res, bool enqueue = true);
    void finish_generate(const std::shared_ptr<ScoreJob> & job, Clock::time_point deadline, double budget_ms, GenResult * res);
    void wait_job(std::unique_lock<std::mutex> & lk, const std::shared_ptr<ScoreJob> & job, Clock::time_point deadline,
                  double budget_ms);
    static void mark_oov(const ScoreJob & job, std::vector<double> * sc);
    static void fill_generated(const ScoreJob & job, const std::vector<double> & flat, GenResult * res);
    void run_prepare(const TokenSeq & ctx);
    // 上文未命中的归因（只记计数，不留文字）。prep_recent_ 记最近几段上文各自的准备状态，
    // 打分或生成任务开始时据此判定：真算到上文时属于哪一类（见 EngineStats::MissKind）
    enum PrepState { kPrepPending, kPrepReplaced, kPrepDone, kPrepFailed };
    struct PrepRec {
        TokenSeq ctx;
        double t_ms = 0;       // 最近一次请求（或完成）的时刻
        PrepState state = kPrepPending;
        bool by_job = false;   // 由打分或生成任务算出，不是预解码请求
    };
    void track_prep_locked(const TokenSeq & ctx, PrepState state, double t_ms, bool by_job = false);
    int classify_miss_locked(const TokenSeq & ctx, double t_ms) const;
    void clear_prep_track_locked();
    static void fail_job_locked(ScoreJob & job);
    void fail_queue_locked();
    std::shared_ptr<const LateResultObserver> late_observer_for_locked(const ScoreJob & job);
    void notify_wait(WaitOutcome outcome);
    bool paused_locked() const;
    // SUZU_SYNC_AI（快速回放）：词典索引还在后台读时等它读完，让生成、词图与词频的结果不随时序变化
    void sync_wait_lexicon() const;
    void drop_abandoned_locked();
    void push_job_locked(const std::shared_ptr<ScoreJob> & job);
    bool injected_stall();             // 工作线程上，锁外调用：返回 true 表示停顿期间被取消
    ScoreGenResult score_gen_impl(const std::string & context, const std::vector<std::string> & cands,
                                  const std::string & input, int k, ScoreGenMode mode, double budget_ms);

    mutable std::mutex mu_;
    std::condition_variable cv_;       // 唤醒工作线程
    std::thread worker_;
    std::thread lexicon_thread_;       // 读词典索引（只由工作线程启动；下一次加载前与 shutdown 时回收）
    std::thread gpu_thread_;           // 后台加载与预热 GPU 模型（CPU 先顶班期间运行；由工作线程启动与回收）
    std::atomic<bool> gpu_cancel_{false};
    std::unique_ptr<PendingGpuSwap> pending_gpu_;   // 受 mu_ 保护：后台 GPU 准备好后交给工作线程热切
    bool worker_running_ = false;
    bool stop_ = false;

    EngineConfig cfg_;
    ModelIdentity identity_;
    uint64_t cfg_gen_ = 0;             // 影响加载的配置每变一次加一
    uint64_t loaded_gen_ = 0;          // 当前模型对应的配置代次
    bool enabled_ = true;
    EngineState state_ = EngineState::Idle;
    bool load_requested_ = false;
    bool unload_requested_ = false;
    bool release_typo_requested_ = false;
    bool typo_wanted_ = false;          // 纠错在用：模型就绪后空闲时预建纠错上下文；release_typo 清掉
    // 预热期：模型刚就绪，到第一次按时拿到结果或做完 kWarmJobs 个任务为止。期间的超时多半是冷启动
    // （首次分配、GPU 管线按需编译），按 Deferred 上报，不计入机器忙；卡死检测照常
    std::atomic<bool> warm_{false};
    int warm_jobs_ = 0;                 // 预热期内做完的任务，锁内读写
    std::atomic<uint64_t> warm_timeouts_{0};
    bool relex_requested_ = false;     // 模型不动，只按当前 lexicon_dir 重读词典索引
    double failed_at_ms_ = 0;
    uint64_t failed_gen_ = 0;

    std::shared_ptr<const Vocab> vocab_;           // 调用方用它分词；模型就绪时发布，卸载时撤回
    std::shared_ptr<const LexiconSnapshot> lexicon_;   // 当前生效的“文本索引 + 模型视图”不可变快照
    // 联想候选池：随快照建一次（键为快照的 cache_key），各词的排序先验与编码一并存着
    struct PredictPool {
        std::string key;
        std::vector<TokenSeq> tokens;
        std::vector<std::string> texts;
        std::vector<double> prior;
    };
    std::shared_ptr<const PredictPool> predict_pool_;
    std::string lexicon_sig_;                      // 最近一次开始读词典时各文件的清单、大小与修改时间（见 set_lexicon_dir）
    std::shared_ptr<Scorer> model_;                // 只在工作线程上访问：单个模型，或两个模型的组合
    FusedModel * fused_ = nullptr;          // model_ 是组合时指向它（同样只在工作线程上访问）
    // 已加载的模型实例（只在工作线程上访问）：换组合时，仍被选中的模型直接复用，不重新读文件
    struct PoolEntry {
        std::string key;
        std::shared_ptr<SuzuModel> model;
    };
    std::vector<PoolEntry> pool_;
    void apply_weights(const ScoreJob & job);   // 工作线程：按任务提交时的权重设置组合
    void notify_load();
    // 组合权重：每变一次加一。缓存与任务都带着它，旧权重算出的结果不进缓存
    uint64_t weights_gen_ = 0;
    std::string fusion_error_;             // 最近一次加载失败的原因（只含路径与数字）
    std::string fusion_loaded_;            // 已加载的组合描述（JSON 片段）
    HwAccelState hw_;                      // 最近一次加载的硬件加速结果
    // 词表解耦（ime-172 D2）：纯文本词典索引与按 Vocab::same_as 缓存的模型视图。
    // 换模型但词典文件未变时直接在同一代文本索引上重绑/复用视图，不再整份重读词典；换代时清空视图缓存。
    std::shared_ptr<const Lexicon> lex_base_;
    std::vector<std::shared_ptr<const ModelBinding>> lex_bindings_;
    std::string lex_base_sig_, lex_base_dir_, lex_base_user_dir_;
    std::mutex load_observer_mu_;
    std::shared_ptr<const LoadObserver> load_observer_;

    std::deque<std::shared_ptr<ScoreJob>> score_queue_;
    std::shared_ptr<ScoreJob> running_async_;
    bool prepare_pending_ = false;
    TokenSeq prepare_ctx_;
    TokenSeq last_prepared_;
    std::deque<PrepRec> prep_recent_;                      // 最多 kPrepTrack 条，最新的在后
    std::deque<std::pair<double, TokenSeq>> miss_recent_;  // 判为 no_prepare / other_ctx 的上文，用来数“预解码来晚了”
    double miss_logged_ms_ = 0;                            // 上次把归因计数写进日志的时刻

    ResultCache cache_;

    // 词图神经束搜索的逐词分数缓存（只在工作线程上访问，无锁）
    TokenSeq lattice_word_ctx_;
    std::string lattice_word_lex_key_;
    // 超过上限时在下一次请求开始前整体清空。每条约 150 字节，长句每键会新增数千条，上限太小会让长句每键都从头算
    static constexpr size_t kLatticeWordCacheMax = 65536;
    std::unordered_map<std::string, double> lattice_word_cache_;
    uint64_t lattice_word_wgen_ = 0;

    // 纠错用的第二套模型上下文与它的词分缓存（只在工作线程上访问）。权重文件与主模型相同（mmap 共享页），
    // 只多占 KV 与计算缓冲。主模型加载时记下选项，第一次纠错请求时创建，卸载或换模型时释放
    std::shared_ptr<Scorer> typo_model_;
    FusedModel * typo_fused_ = nullptr;
    ModelOptions typo_mo_;
    ModelPlan typo_plan_;
    StandIns english_;                 // 双视角用的英文词中文意思（见 fused_model.h）；只在工作线程上用
    int typo_sched_ = 1;
    bool typo_load_failed_ = false;
    TokenSeq typo_word_ctx_;
    std::string typo_word_lex_key_;
    uint64_t typo_word_wgen_ = 0;
    std::unordered_map<std::string, double> typo_word_cache_;

    // 词图神经束搜索的完整结果快照缓存（受 mu_ 保护；退格或重输同一编码时秒回）
    struct LatticeSnapshot {
        std::vector<std::string> texts;
        std::vector<double> scores;
    };
    TokenSeq lattice_snap_ctx_;
    std::string lattice_snap_lex_key_;
    std::unordered_map<std::string, LatticeSnapshot> lattice_snap_cache_;
    EngineStats stats_;
    double last_use_ms_ = 0;
    // 打分时每次候选解码、每个候选词元的基线耗时（毫秒），0 = 还没有样本。遇到更快的样本较快下调、
    // 更慢的只缓慢上调，所以 CPU 被占满时基线不会跟着涨，持续的慢仍能判成机器忙
    double decode_ms_base_ = 0;
    double token_ms_base_ = 0;

    std::mutex observer_mu_;
    std::shared_ptr<const WaitObserver> observer_;
    std::shared_ptr<const LateResultObserver> late_observer_;

    double pause_until_ms_ = 0;
    bool fault_ = false;
    double running_since_ms_ = 0;      // 正在算的任务的开始时刻，0 = 空闲
    uint64_t beat_sample_ = 0;         // stall_ms 上次采样的心跳值与时刻
    double beat_sample_ms_ = 0;
    std::atomic<bool> abort_flag_{false};
    std::atomic<uint64_t> heartbeat_{0};
    bool worker_exited_ = true;
    bool worker_abandoned_ = false;    // shutdown 等不到卡住的线程退出，已放手
    std::condition_variable exit_cv_;
    std::mutex inject_mu_;
    FaultInjection inject_;
};

// 进程内共用的实例（Lua 模块与守护进程都用它；宿主里可能有多个 Lua 状态，但只该有一份模型）
Engine & shared_engine();

}  // namespace suzu
