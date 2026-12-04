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

#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "lexicon/lexicon.h"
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
};

// 返回给 Lua 的原因码（Ok 为空串）
const char * score_reason(ScoreStatus s);

struct ScoreResult {
    ScoreStatus status = ScoreStatus::Error;
    std::vector<std::string> cands;    // 实际参与打分的候选（超过上限的被截掉）
    std::vector<double> scores;        // 与 cands 对齐
    bool cache_hit = false;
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

struct EngineConfig {
    bool identify_model = false;
    std::string model_path;
    std::string vocab_path;
    int n_threads = 4;
    int context_chars = 30;
    int max_candidates = 16;
    bool repack = false;
    int poll = 0;                      // 常驻线程池做完一批后自旋等待的程度（0~100）
    int idle_unload_sec = 0;           // 0 = 不自动卸载
    std::string lexicon_dir;           // 候选生成的词典目录（雾凇的 cn_dicts）；空 = 不生成
    int gen_beam = 0;                  // 候选生成每层最多展开的节点数；0 = 不生成
    bool share_decode = true;          // score_gen 的打分与生成共用一次解码（false 用于对照测量；不影响加载）
};

enum class EngineState { Idle, Loading, Ready, Failed, Disabled };
const char * state_name(EngineState s);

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
    void set_lexicon_dir(const std::string & dir);
    bool enabled() const;

    // ---- 请求
    // 预解码：不阻塞。返回 true 表示已排上（模型就绪且上文合格）；模型未加载时触发加载并返回 false。
    bool prepare(const std::string & context);
    // 打分：最多等待 budget_ms（<= 0 表示一直等到算完，只用于测试与工具）。
    ScoreResult score(const std::string & context, const std::vector<std::string> & cands, double budget_ms);
    // 候选生成：按输入串（拼音、简拼或两者混合）在词典里匹配，由模型按上文挑出前 k 个。时限与缓存同 score。
    // 全拼输入（能完整切成纯音节）不生成，返回 NotApplicable。
    GenResult generate(const std::string & context, const std::string & input, int k, double budget_ms);
    // 打分加生成：一次提交，总共最多等 budget_ms。结果与分别调用 score、generate 相同（缓存也共用）
    ScoreGenResult score_gen(const std::string & context, const std::vector<std::string> & cands, const std::string & input,
                             int k, ScoreGenMode mode, double budget_ms);
    // 整句词图神经束搜索：在词图上用 PG200 逐词打分并按束宽保留前 beam 条完整整句候选（允许无上文）。
    LatticeResult lattice_decode(const std::string & context, const std::string & input, int beam,
                                 int max_homophones, double budget_ms);
    // 词的词典权重（词频先验）；词典未就绪或词不在索引里返回 -1。
    int word_weight(const std::string & word) const;
    void touch();                      // 刷新“最近使用”时间（空闲卸载用）
    bool is_ready() const;
    EngineState state() const;

    // 状态：JSON 字段列表（不含外层花括号），只含数字与状态名
    std::string status_fields() const;
    EngineStats stats() const;
    ModelIdentity model_identity() const;

    // 停止工作线程并释放模型（可再次使用：下一个请求会重新启动工作线程）
    void shutdown();

private:
    struct ScoreJob;

    void ensure_worker_locked();
    void request_load_locked();
    void worker_main();
    void do_load(const EngineConfig & cfg);
    void do_unload(const char * why);
    void start_lexicon_load_locked(const EngineConfig & cfg, uint64_t gen);
    void run_score(const std::shared_ptr<ScoreJob> & job);
    void run_lattice(const std::shared_ptr<ScoreJob> & job);
    std::shared_ptr<ScoreJob> begin_score(const std::string & context, const std::vector<std::string> & cands,
                                          Clock::time_point t0, ScoreResult * res, bool enqueue = true);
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
    void fail_queue_locked();

    mutable std::mutex mu_;
    std::condition_variable cv_;       // 唤醒工作线程
    std::thread worker_;
    std::thread lexicon_thread_;       // 读词典索引（只由工作线程启动；下一次加载前与 shutdown 时回收）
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
    bool relex_requested_ = false;     // 模型不动，只按当前 lexicon_dir 重读词典索引
    double failed_at_ms_ = 0;
    uint64_t failed_gen_ = 0;

    std::shared_ptr<const Vocab> vocab_;   // 调用方用它分词；模型就绪时发布，卸载时撤回
    std::shared_ptr<const Lexicon> lexicon_;   // 候选生成的词典索引；与模型一同加载与卸载
    std::string lexicon_sig_;              // 最近一次开始读词典时各文件的清单、大小与修改时间（见 set_lexicon_dir）
    uint64_t lexicon_gen_ = 0;             // 每发布一份新的词典索引加一；生成结果的缓存键带上它，换词典后旧结果不会被取到
    std::unique_ptr<SuzuModel> model_;     // 只在工作线程上访问

    std::deque<std::shared_ptr<ScoreJob>> score_queue_;
    bool prepare_pending_ = false;
    TokenSeq prepare_ctx_;
    TokenSeq last_prepared_;
    std::deque<PrepRec> prep_recent_;                      // 最多 kPrepTrack 条，最新的在后
    std::deque<std::pair<double, TokenSeq>> miss_recent_;  // 判为 no_prepare / other_ctx 的上文，用来数“预解码来晚了”
    double miss_logged_ms_ = 0;                            // 上次把归因计数写进日志的时刻

    ResultCache cache_;

    // 词图神经束搜索的逐词分数缓存（只在工作线程上访问，无锁）
    TokenSeq lattice_word_ctx_;
    uint64_t lattice_word_lex_gen_ = 0;
    // 超过上限时在下一次请求开始前整体清空。每条约 150 字节，长句每键会新增数千条，上限太小会让长句每键都从头算
    static constexpr size_t kLatticeWordCacheMax = 65536;
    std::unordered_map<std::string, double> lattice_word_cache_;

    // 词图神经束搜索的完整结果快照缓存（受 mu_ 保护；退格或重输同一编码时秒回）
    struct LatticeSnapshot {
        std::vector<std::string> texts;
        std::vector<double> scores;
    };
    TokenSeq lattice_snap_ctx_;
    uint64_t lattice_snap_lex_gen_ = 0;
    std::unordered_map<std::string, LatticeSnapshot> lattice_snap_cache_;
    EngineStats stats_;
    double last_use_ms_ = 0;
};

// 进程内共用的实例（Lua 模块与守护进程都用它；宿主里可能有多个 Lua 状态，但只该有一份模型）
Engine & shared_engine();

}  // namespace suzu
