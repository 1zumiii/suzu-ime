// 统一排序的打分（原 rank_unified.lua，纯计算，不访问 Rime 与模型）。
// tools/replay.py 用同样的公式离线重算，两边须同步修改。
//
//   总分 = −alpha·ln(r)（有基础分时没有这一项，名次就是按它排的） + beta·ln(1+dw) + λ·(s − s_max) + U − 模糊音扣分
//   U    = fb·ln(1+会话词频) + pg·ln(1+词对) + cg·ln(1+纠错记忆) + mu·最近用过 + stick·沿用上一键的首选前缀
//          + qa·Rime quality（没有 quality 的候选不加）+ (ba·(1−λ) + bm·λ)·基础分 + bs·λ·打错字的代价 + (pw − bm)·λ·个人词频（取代 quality 与模糊音扣分，见 BaseScore）
// 各项含义、λ 的取法与首位门控见 rank_unified.cpp 开头。
#pragma once
#include <optional>
#include <string>
#include <vector>

#include "logic/candidate.h"

namespace suzu::logic {

struct UnifiedParams {
    double alpha = 0.05, beta = 0, dw_unknown = 3000, mu = 0.6, fb = 0, pg = 1.5, cg = 3.0, fp = 3.0;
    double lam_max = 1.0, lam_ctx_full = 4, lam_short = 0.5, top_gate = 1.5;
    double short_chars = 3, short_gate = 2.5, nc_min_chars = 6;
    double stick = 1.5;
    double ba = 0.2, bm = 0.02;     // 基础分的系数：不用模型时为 ba，模型权重 λ 为 1 时为 bm，中间按 λ 过渡
    double bs = 0.5;                 // 打错字的代价在用模型时的系数
    double pw = 0.8;                 // 基础分里个人词频的那部分，在用模型时的系数
    double bw = 0.15;                // 有现成的整词时，拼凑句的基础分比最好的整词每低 1，模型分扣这么多
    double lk = 1.0, lc = 0, lu = -14;   // 英文词的模型分 = 中文意思的模型分 + lk·常用程度 + lc；没收录意思的一律为 lu（见 latin_word.h）
    double qa = 5;                  // Rime quality 系数（ime-224 回放选定；内部参数，不进设置界面）

    // 按名字取、设参数（配置 llm_rerank/unified/<名字> 与测试用）；名字不认识时返回 false
    bool set(const std::string & name, double v);
    // 全部参数的名字与位置：配置、回放记录、排序解释都从这里取，加参数只改这一处
    struct Field { const char * name; double UnifiedParams::* at; };
    static const std::vector<Field> & fields();
};

// 一个候选的特征（过滤器整理，回放数据也记这些字段）
struct Feat {
    int r = 1;                      // 打分组内的 Rime 原名次（最近使用提升之前），1 起
    std::optional<double> dw;       // 词典权重
    std::optional<double> s;        // 模型分；无效分时为空
    bool wd = false;                // 怪词
    double fq = 0, pr = 0, ch = 0;  // 会话词频、词对、纠错记忆
    double rec = 0;                 // 最近用过（0 或 1）
    bool fz = false;                // 模糊音
    bool stk = false;               // 沿用上一键首选的前缀
    std::optional<double> q;        // Rime quality
    std::optional<BaseScore> base;  // 输入核心的基础分
    bool composed = false;          // 由几个词拼成的句子
    int id = 0;                     // 调用方用来找回候选的编号
    bool oov = false;               // 已请求打分但模型缺字，重排时保留原位
};

// 排序解释用（SUZU_RANK_EXPLAIN）：unified_score 当场写下的各项。默认构建不写
struct UnifiedTerms {
    double prior = 0, beta = 0, model = 0, fb = 0, pg = 0, cg = 0, mu = 0, fuzzy = 0, stick = 0, qa = 0;
    double base = 0, slip = 0, own = 0;   // 基础分、打错字的代价、个人词频
    bool weird = false;          // 怪词：总分 −∞，其余项未执行
    bool model_on = false;       // λ > 0，模型项参与
    bool model_missing = false;  // λ > 0 而模型分无效：总分 −∞，其后各项未执行
    bool beta_on = false;
};

// 首位门控的判定过程（SUZU_RANK_EXPLAIN）
struct GateTrace {
    bool evaluated = false;      // 调用过 unified_gate_top
    double lam = 0, gate = 0;
    std::string reason;          // lam0、gate0、empty、same_top、passed、missing_score、below、base_absent
    std::optional<double> s1, s0, diff;
    bool moved = false;
};

int unified_chars(const std::string & t);
int unified_han_count(const std::string & t);

// cand_chars < 0 表示不给（旧规则：上文不足 2 个汉字一律为 0）
double unified_lam(const UnifiedParams & p, int ctx_chars, int input_len, bool use_model, int cand_chars = -1);

// terms 不为空且编译时定义了 SUZU_RANK_EXPLAIN 时写下各项；不影响返回值
double unified_score(const Feat & f, const UnifiedParams & p, double lam, double smax, UnifiedTerms * terms = nullptr);

// 打分前整理有基础分的组（没有基础分的组原样返回）：
//   有的候选没有基础分时（生成的词对不上读音），按组内最低的算；
//   拼凑句按 bw 扣模型分。搜索会给出许多拼凑句，模型常偏爱通顺的那条，而基础分在用模型时几乎不起作用，不扣就会压过整词
std::vector<Feat> & fill_base(std::vector<Feat> & feats, const UnifiedParams & p);

// 模型缺字的候选留在原位，其余按总分降序（同分按原名次）
struct Ordered {
    std::vector<int> idx;           // feats 的下标
    std::vector<double> total;
    double smax = 0;                // 组内最高模型分（没有时为 −∞）
};
Ordered unified_order(const std::vector<Feat> & feats, const UnifiedParams & p, double lam);

double unified_gate_for(const UnifiedParams & p, int ctx_chars, int cand_chars);

// 首位门控：order 为 unified_order 的下标序列，base 为不用模型时的首位下标。需要时把 base 移回第一位，返回是否动过。
// gate < 0 表示用 p.top_gate
// trace 不为空且编译时定义了 SUZU_RANK_EXPLAIN 时写下判定过程
bool unified_gate_top(std::vector<int> & order, int base, const std::vector<Feat> & feats, const UnifiedParams & p,
                      double lam, double gate = -1, GateTrace * trace = nullptr);

}  // namespace suzu::logic
