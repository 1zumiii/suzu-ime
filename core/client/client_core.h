// 客户端库的核心（不含 Lua 头文件）：守护进程连接的单例、客户端计数与上报、各 RPC 调用、宿主上文、选错修正与光标换词的内存状态。
// Lua 包装（rime_llm_client.cpp）、JNI 导出（client_jni.cpp）与 AiBackend 实现（daemon_backend.cpp）都调这里。
//
// 时间上限（输入法线程上每个调用最多等多久）：
//   score        第一阶段 budget_ms + 20 ms（默认 65 ms），第二阶段 sync_budget_ms + 20 ms（默认 90 ms）。
//                守护进程自己在 budget_ms 内应答，多出的 20 ms 只在守护进程整个卡住时才会用满。
//   prepare      50 ms；is_ready 50 ms 且结果缓存 300 ms；touch 40 ms 且 1.5 秒最多一次；其余配置类 100~150 ms。
//   连不上       立即返回（指数退避 0.5 s → 10 s 后才再试），候选保持原顺序。
//
// 线程：打分与配置类调用由输入法线程发起，状态不加锁（与原 Lua 客户端相同）；宿主上文、选错修正、光标换词的状态各有一把锁，
// 供 JNI 线程读写。
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "client/connection.h"
#include "logic/ai_backend.h"

namespace suzu::client {

constexpr int kMarginMs = 20;
constexpr int kMaxCandidates = 11;

// 单例连接（故意不析构：宿主退出时别的线程可能还在用）
Connection & conn();

// ---------------------------------------------------------------- 属性（原 Lua 模块表上的属性）
int budget_ms();
void set_budget_ms(long long v);        // 小于 1 取 1
int sync_budget_ms();
void set_sync_budget_ms(long long v);   // 小于 1 取 1
const std::string & model_path();       // 只记录：模型由守护进程的启动参数决定
void set_model_path(const std::string & v);
long long n_threads();
void set_n_threads(long long v);        // 记录并下发给守护进程（100 ms，重连后重发）
long long idle_unload_sec();
void set_idle_unload_sec(long long v);  // 同上
long long n_seq_max();
void set_n_seq_max(long long v);        // 只记录，不下发

// ---------------------------------------------------------------- RPC（时限与原 Lua 客户端一致）
// 打分（Q），含客户端计数。候选不足 2 个时 why 为 few_candidates；超过 kMaxCandidates 个的部分丢弃。
// 失败时 why 为原因（空串表示守护进程没给原因）。ranked/scores 按守护进程应答的顺序（已按分数降序）
bool score(const std::string & ctx, const std::vector<std::string> & cands, int budget, std::string * why,
           std::vector<std::string> * ranked, std::vector<double> * scores);

// 光标前的可见文字：之后的 prepare、score 与 score_gen 带上它，供守护进程里带记忆的精排用；空串表示不带。
// 守护进程没有精排时不会发出去
bool has_memo();
void set_seen(const std::string & text, long long now_sec);
void forget_memo();   // 清空守护进程里的记忆；当时连不上就随下一次带可见文字的请求补清

// 非阻塞异步打分（造词工坊多解组内消歧用）：命中本地缓存立刻返回 Ready，未命中则去重投递后台线程并立刻返回 Pending（0ms 等待）。
logic::AsyncScoreOutcome formula_score_async(const std::string & ctx, const std::vector<std::string> & cands,
                                             const std::string & scope, bool submit);

// 生成（W，守护进程版本 3 起）
bool generate(const std::string & ctx, const std::string & input, long long k, int budget, std::string * why,
              std::vector<std::string> * words, std::vector<double> * scores, std::vector<int> * ranks);

// 单处邻键纠错（Y，版本 5 起；带首位的第 9 段版本 6 起）
logic::TypoOutcome typo(const std::string & ctx, const std::string & input, int beam, int beam_corr,
                        int max_h, int budget, int keep, const std::string & head = {});

// 词图神经束搜索（L）。max_abbrev 大于 0 时才随请求发送
bool lattice(const std::string & ctx, const std::string & input, long long beam, long long max_h, int budget,
             long long max_abbrev, std::string * why, std::vector<std::string> * texts, std::vector<double> * scores);

// 中英混输（M）的选项：数字已按 "%.9g" 格式化成字符串，没有给的为空串
struct MixedParams {
    std::string dict_letter, unk_letter, edge, cap_pinyin, case_variant, ctx_mode;
    bool lower = false, lower_ambiguous = false;
    std::string lower_extra;
};
std::string format_number(double v);   // "%.9g"

struct MixedReply {
    std::vector<std::string> texts;
    std::vector<double> scores;
    bool has_plain = false;
    double plain = 0;
    bool latin_scored = false;
};
// 失败时 why 为 down、unsupported（旧守护进程应答 ERR）或守护进程给的原因
bool mixed(const std::string & ctx, const std::string & input, long long beam, long long max_h, int budget,
           const MixedParams & p, std::string * why, MixedReply * out);

// 打分与生成合并请求的结果（score_gen）
struct ScoreGenResult {
    bool score_tried = false, score_ok = false;
    std::string why;                   // 打分没成功的原因
    std::vector<std::string> cands;    // 打分成功时：参与打分的候选与分数
    std::vector<double> scores;
    bool gen_tried = false, gen_ok = false;
    std::string gen_why;
    std::vector<std::string> words;    // 生成成功时：按模型分降序
    std::vector<double> gen_scores;
    std::vector<int> ranks;
    int matched = 0;
};
// 守护进程版本 4 起发一个 U 请求；旧守护进程改发 Q 与 W。共用第一阶段时限 budget_ms()
void score_gen(const std::string & ctx, const std::vector<std::string> & cands, const std::string & input, long long k,
               bool gen_first, ScoreGenResult * out);

bool prepare(const std::string & ctx);   // P，50 ms
bool is_ready();                         // I，50 ms，结果缓存 300 ms
void invalidate_ready();                 // is_ready 缓存失效
void touch();                            // T，40 ms，1.5 秒最多一次；顺带每 5 秒上报一次客户端计数
bool screen_off(bool off);               // Z，100 ms；返回 rpc 是否成功
std::optional<std::string> status();     // G，150 ms；失败为 nullopt
bool set_enabled(bool on);               // 记下并下发（150 ms，重连后重发）；返回当前是否连着
bool set_lexicon(const std::string & name);   // 同上（300 ms）
bool connected();

// ---------------------------------------------------------------- 宿主上文
// 改版 Trime 读输入框里光标前的文字，经 JNI 写进来；只在内存里。空串表示没有（密码框、无痕模式）
void set_app_context(const std::string & utf8);
std::string app_context();

// ---------------------------------------------------------------- 选错修正（SuzuFix）
// 登记所选词与同页候选（最多 8 个）；word 为空指针表示清空。一次只留一条；候选为空时词也清掉
void fix_note(const std::string * word, const std::vector<std::string> & cands, bool aichg);
// 所选词与登记的相同时取出 [类别 "1"/"0", 候选…] 并清空，否则返回 false
bool fix_take(const std::string & word, std::vector<std::string> * out);
// 修正建议的打分：走单独的连接，各候选的分数与输入同序；不打分时返回 nullopt
std::optional<std::vector<double>> fix_score(const std::string & ctx, const std::vector<std::string> & cands, int budget);

// ---------------------------------------------------------------- 联想（SuzuPredict）
// 上屏后按上文推荐的前 k 个词（走选错修正那条单独的连接）。成功时返回 [词, 分数, 词, 分数…]，按分数降序；
// 不推荐（上文不足、守护进程不在或版本太旧、超时、AI 关）时返回 nullopt
std::optional<std::vector<std::pair<std::string, double>>> predict(const std::string & ctx, int k, int budget);

// ---------------------------------------------------------------- 光标换词的词库查询（SuzuFix → 输入法线程）
struct LookupTask {
    long long id = 0;
    std::string text;
    int cur = 0;
};
long long lookup_request(const std::string & text, long long cursor);   // Trime 侧放入请求，返回编号；之前没取走的请求作废
// 等输入法线程写回。返回 true 并填 res（[起点, 终点, 原词, 同音词…]，没找到时为空）；超时或编号过时返回 false
bool lookup_wait(long long id, int timeout_ms, std::vector<std::string> * res);
std::optional<LookupTask> lookup_take();   // 输入法线程取走待处理的请求
// 写回：found 为假表示没找到；其余为起点、终点（字数，从 0 起，不含终点）与词表（最多 32 个）。编号不符的结果丢弃
void lookup_put(long long id, bool found, long long start, long long end, const std::vector<std::string> & words);

// ---------------------------------------------------------------- 看门狗
// 连续几次打分请求等到了时限还没有应答。应用自己的推理服务没有监督进程，由 Kotlin 侧读它，超过阈值就杀掉推理进程
uint32_t timeout_streak(const std::string & token);

// 保证 client_jni.cpp 的目标文件被静态库的链接带进最终的共享库（JNI 入口只被虚拟机按名字查找，没有任何引用）
void jni_link_anchor();

}  // namespace suzu::client
