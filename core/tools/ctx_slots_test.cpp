// 上文缓存（两个槽）的回归测试：直接调用 SuzuModel，检查每一步实际解码的上文字数，
// 并核对缓存路径给出的分数与清空缓存后从头计算的分数一致。
// 用法：suzu_ctx_test <suzu.gguf> <suzu.vocab.txt> [--repack | --no-repack]
//   默认跟随构建的 SUZU_REPACK（与正式构建的引擎一致）。
// 输出：每项一行 ok 或 FAIL，全部通过时退出码为 0。
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "llama.h"
#include "model/suzu_model.h"

#ifndef SUZU_REPACK_DEFAULT
#define SUZU_REPACK_DEFAULT 0
#endif

using namespace suzu;

namespace {

int g_fail = 0;
// 分数容差。开重排时缓存路径与从头计算逐位一致。不开重排时，llama.cpp 解码 1 个字和一次解码多个字
// 走不同的矩阵乘内核，分数有约 0.02 的差（退格后只重算末位时出现），与缓存逻辑无关
double g_tol = 1e-4;

void check(bool cond, const std::string & what) {
    printf("%s  %s\n", cond ? "ok  " : "FAIL", what.c_str());
    if (!cond) g_fail++;
}

// 句首符 + 编号从 first 起的 n 个字（常用字区间，内容无关紧要）
TokenSeq seq(int first, int n) {
    TokenSeq t{kBosToken};
    for (int i = 0; i < n; i++) t.push_back(first + i);
    return t;
}

TokenSeq plus(TokenSeq t, std::initializer_list<Token> more) {
    t.insert(t.end(), more);
    return t;
}

const std::vector<TokenSeq> kCands = {{20, 30}, {21, 31}, {22}, {23, 33}};

// 用一个从未缓存过任何上文的模型算出参考分数
std::vector<double> reference(SuzuModel & m, const TokenSeq & ctx) {
    m.reset();
    std::vector<double> out;
    m.score(ctx, kCands, &out, nullptr);
    m.reset();
    return out;
}

bool same(const std::vector<double> & a, const std::vector<double> & b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
        if (std::fabs(a[i] - b[i]) > g_tol) return false;
    return true;
}

// 打分并返回本次实际解码的上文字数
int score_tokens(SuzuModel & m, const TokenSeq & ctx, std::vector<double> * out) {
    DecodeStats st;
    out->clear();
    if (!m.score(ctx, kCands, out, &st)) return -1;
    return st.ctx_tokens;
}

int prepare_tokens(SuzuModel & m, const TokenSeq & ctx) {
    DecodeStats st;
    if (!m.prepare(ctx, &st)) return -1;
    return st.ctx_tokens;
}

}  // namespace

int main(int argc, char ** argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: suzu_ctx_test <suzu.gguf> <suzu.vocab.txt> [--repack | --no-repack]\n");
        return 64;
    }
    llama_log_set([](ggml_log_level lvl, const char * text, void *) {
        if (lvl == GGML_LOG_LEVEL_ERROR) fputs(text, stderr);
    }, nullptr);
    ModelOptions opt;
    opt.model_path = argv[1];
    opt.vocab_path = argv[2];
    opt.repack = SUZU_REPACK_DEFAULT != 0;
    if (argc > 3 && std::strcmp(argv[3], "--repack") == 0) opt.repack = true;
    if (argc > 3 && std::strcmp(argv[3], "--no-repack") == 0) opt.repack = false;
    if (!opt.repack) g_tol = 0.05;
    opt.n_threads = 2;
    std::string err;
    auto m = SuzuModel::load(opt, &err);
    if (!m) {
        printf("FAIL  load: %s\n", err.c_str());
        return 1;
    }

    // 1. 两段只共享句首符的上文交替出现（Astra 方案中的 A→B→A）：两段都应留在缓存里
    {
        TokenSeq a = seq(10, 30), b = seq(100, 8);
        auto ref_a = reference(*m, a);
        std::vector<double> sc;
        check(prepare_tokens(*m, a) == 31, "A->B->A: prepare A decodes 31 tokens");
        check(prepare_tokens(*m, b) == 8, "A->B->A: prepare B decodes its 8 tokens (BOS reused)");
        check(m->has_context(a) && m->has_context(b), "A->B->A: both A and B cached");
        check(score_tokens(*m, a, &sc) == 0, "A->B->A: score A decodes 0 context tokens");
        check(same(sc, ref_a), "A->B->A: scores of A match a fresh model");
        check(score_tokens(*m, b, &sc) == 0, "A->B->A: score B decodes 0 context tokens");
        m->reset();
    }

    // 2. 逐次上屏：每段上文是上一段加一个词，只解码新增的字
    {
        TokenSeq c = seq(10, 6);
        prepare_tokens(*m, c);
        bool inc = true;
        for (int i = 0; i < 6; i++) {
            c = plus(c, {(Token)(200 + 2 * i), (Token)(201 + 2 * i)});
            inc = inc && prepare_tokens(*m, c) == 2;
        }
        check(inc, "commit chain: each new word decodes only its 2 tokens");
        std::vector<double> sc;
        check(score_tokens(*m, c, &sc) == 0 && same(sc, reference(*m, c)), "commit chain: final scores match a fresh model");
        m->reset();
    }

    // 3. 第一阶段与第二阶段的上文交替（后者是前者加一个词）：两段都留在缓存里
    {
        TokenSeq s1 = seq(10, 20), s2 = plus(s1, {300, 301});
        prepare_tokens(*m, s1);
        check(prepare_tokens(*m, s2) == 2, "stage1/stage2: stage2 decodes only the 2 extra tokens");
        std::vector<double> sc;
        bool hits = true;
        for (int i = 0; i < 3; i++) {
            hits = hits && score_tokens(*m, s1, &sc) == 0;
            hits = hits && score_tokens(*m, s2, &sc) == 0;
        }
        check(hits, "stage1/stage2: alternating scores decode 0 context tokens");
        check(same(sc, reference(*m, s2)), "stage1/stage2: stage2 scores match a fresh model");
        m->reset();
    }

    // 4. 退格：新上文是旧上文的前缀，只重算末位
    {
        TokenSeq c = seq(10, 12);
        TokenSeq shorter(c.begin(), c.end() - 3);
        prepare_tokens(*m, c);
        std::vector<double> sc;
        check(score_tokens(*m, shorter, &sc) == 1, "backspace: shorter context re-decodes only its last token");
        check(same(sc, reference(*m, shorter)), "backspace: scores match a fresh model");
        m->reset();
    }

    // 5. 窗口滑动后的上文与旧上文只共享句首符：整段解码，但不覆盖最近使用的那段
    {
        TokenSeq x = seq(10, 30), y = seq(11, 30), z = seq(12, 30);
        prepare_tokens(*m, x);
        prepare_tokens(*m, y);
        check(m->has_context(x) && m->has_context(y), "slide: two slid contexts both cached");
        std::vector<double> sc;
        score_tokens(*m, y, &sc);              // y 最近使用
        check(prepare_tokens(*m, z) == 30, "slide: third context decodes in full except BOS");
        check(m->has_context(y) && m->has_context(z) && !m->has_context(x), "slide: least recently used context is evicted");
        check(score_tokens(*m, z, &sc) == 0 && same(sc, reference(*m, z)), "slide: scores match a fresh model");
    }

    // 6. plan_context：主模型保持原容量，纠错紧凑上下文按参数推导到 512 格 / batch 256，超限时自动扩容
    {
        ModelOptions main_opt;
        main_opt.max_candidates = 16;
        main_opt.gen_beam = 10;
        main_opt.context_slots = 2;
        main_opt.candidate_max_chars = 32;
        const auto main_l = SuzuModel::plan_context(main_opt, 1024);
        check(main_l.n_ctx == 3328 && main_l.n_batch == 1024 && main_l.pool == 16,
              "plan_context: main model keeps 3328 ctx / 1024 batch");

        ModelOptions g2_opt = main_opt;
        g2_opt.gen_beam = 0;
        g2_opt.context_slots = 1;
        g2_opt.prefix_pool = 8;
        g2_opt.compact_prefix_max = 31;
        const auto g2_l = SuzuModel::plan_context(g2_opt, 1024);
        check(g2_l.n_ctx == 512 && g2_l.n_batch == 256 && g2_l.pool == 8 && g2_l.seq_max == 137,
              "plan_context: compact G2 derives 512 ctx / 256 batch");

        ModelOptions g2_mc20 = g2_opt;
        g2_mc20.max_candidates = 20;
        const auto g2_mc20_l = SuzuModel::plan_context(g2_mc20, 1024);
        check(g2_mc20_l.n_ctx == 512 && g2_mc20_l.n_batch == 256,
              "plan_context: compact G2 with max_candidates=20 fits 512 ctx / 256 batch");

        ModelOptions g2_big = g2_opt;
        g2_big.prefix_pool = 16;
        const auto g2_big_l = SuzuModel::plan_context(g2_big, 1024);
        check(g2_big_l.n_ctx >= 768, "plan_context: larger pool expands n_ctx automatically");

        ModelOptions non_uni = g2_opt;
        non_uni.kv_unified = false;
        const auto non_uni_l = SuzuModel::plan_context(non_uni, 256);
        check(non_uni_l.pool == 0 && non_uni_l.n_ctx == non_uni_l.seq_max * (256 + 32),
              "plan_context: non-unified KV keeps full per-seq allocation");
    }

    // 7. clone_context（共享权重与线程池）+ 512 格满池轮换 + 超长词单组自动拆分
    {
        ModelOptions g2_opt = m->options();
        g2_opt.gen_beam = 0;
        g2_opt.context_slots = 1;
        g2_opt.prefix_pool = 8;
        g2_opt.compact_prefix_max = 31;
        g2_opt.candidate_max_chars = 32;
        std::string clone_err;
        auto g2 = m->clone_context(g2_opt, true, &clone_err);
        check(g2 != nullptr, "clone_context: compact G2 created");
        if (g2) {
            bool full_ok = true;
            for (int run = 0; run < 12 && full_ok; run++) {
                std::vector<TokenSeq> ps(4, TokenSeq(31, 2));
                for (int j = 0; j < 4; j++)
                    for (int k = 1; k <= 30; k++)
                        ps[j][k] = (Token)(10 + ((run * 131 + j * 37 + k * 7) % 4500));
                const bool two_char = (run % 2 == 0);
                const int ng = two_char ? 8 : 2;
                std::vector<std::vector<TokenSeq>> ws((size_t)ng);
                std::vector<ScoreGroup> groups;
                for (int j = 0; j < ng; j++) {
                    const int cnt = two_char ? 16 : (j == 0 ? 16 : 2);
                    for (int k = 0; k < cnt; k++) {
                        TokenSeq w(two_char ? 2 : 8);
                        for (size_t t = 0; t < w.size(); t++)
                            w[t] = (Token)(500 + ((run * 97 + j * 41 + k * 13 + (int)t * 3) % 4000));
                        ws[(size_t)j].push_back(std::move(w));
                    }
                    groups.push_back({&ps[(size_t)(j % 4)], &ws[(size_t)j]});
                }
                std::vector<std::vector<double>> sc;
                DecodeStats st;
                full_ok = g2->score_groups(groups, &sc, &st) && sc.size() == groups.size();
            }
            check(full_ok, "clone_context: 512-cell full-pool rotation succeeds");

            // 16 个 11 字无公共前缀词（decode_count=160 > free_seqs 128）：自动拆分不失败
            TokenSeq p = seq(200, 30);
            std::vector<TokenSeq> long_ws;
            for (int k = 0; k < 16; k++) {
                TokenSeq w(11);
                for (int t = 0; t < 11; t++) w[(size_t)t] = (Token)(1000 + k * 20 + t);
                long_ws.push_back(std::move(w));
            }
            std::vector<ScoreGroup> groups{{&p, &long_ws}};
            std::vector<std::vector<double>> sc;
            DecodeStats st;
            bool split_ok = g2->score_groups(groups, &sc, &st) && sc.size() == 1 && sc[0].size() == 16;
            if (split_ok)
                for (double v : sc[0]) if (!(v > -1e9)) split_ok = false;
            check(split_ok, "score_groups: oversized single group splits automatically");
            auto ref = reference(*g2, p);
            m.reset();
            std::vector<double> after;
            check(score_tokens(*g2, p, &after) == (int)p.size() && after.size() == kCands.size() &&
                  same(after, ref), "clone_context: weights remain valid after parent destruction");
        }
    }

    printf(g_fail ? "%d FAILED\n" : "ALL OK\n", g_fail);
    return g_fail ? 1 : 0;
}
