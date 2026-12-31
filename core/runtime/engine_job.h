#pragma once
// 引擎内部：打分、生成与纠错任务的结构，以及 engine.cpp 与拆出的实现文件共用的小函数。只在 runtime/ 内部包含。

#include "runtime/engine.h"

namespace suzu {

// 回放模式（SUZU_SYNC_AI=1）下把时限放宽到 10 分钟，否则原样返回
double effective_budget(double budget_ms);

struct Engine::ScoreJob {
    uint64_t prefix_epoch = 0;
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
    std::shared_ptr<const std::vector<double>> prior;   // 生成：各词加在对数概率上的先验（联想用），空 = 不加
    std::shared_ptr<const std::vector<std::string>> texts;   // 生成：各词的文字（联想用）；空 = 由编号还原
    // 生成任务
    bool gen = false;
    int beam = 0, k = 0;
    std::shared_ptr<const Vocab> vocab;   // 生成：把词条编号还原成词
    std::shared_ptr<ScoreJob> partner;    // 打分任务捎带的生成任务：两者共用一次解码，一起完成
    std::shared_ptr<ScoreJob> follow_up;  // 混输词图捎带的纯拼音基线词图：主任务唤醒后紧接着算完再发补刷
    int miss_kind = -1;        // 工作线程开始处理时判定的归因（上文真没命中时才计数）
    int est_decodes = 0;       // 打分：候选解码次数（整棵前缀树一次；都是单字时为 0）
    int est_tokens = 0;        // 打分：送进模型的候选词元数（前缀树里有子节点的节点数）
    double est_ms = 0;         // 入队时按基线估的候选解码耗时，0 = 没有基线
    double weight_a = 1.0;     // 组合推理：提交时的权重与它的代次（工作线程按它设置组合，代次过期的结果不进缓存）
    uint64_t wgen = 0;
    SeenText seen;             // 精排用的可见文字；空 = 这次不精排
    bool background = false;   // 可放弃的后台打分（光标换词）：排在前台任务之后，不发补刷，可整批撤掉
    // 纠错任务（同时标 is_lattice：调度与抢占按词图任务处理）
    bool is_typo = false;
    std::shared_ptr<const TypoLattice> typo_lat;
    int beam_corr = 1;
    TokenSeq typo_head;   // 调用方给的首位（编码后）；空 = 不算 head_margin
    TypoResult typo_out;
};

}  // namespace suzu
