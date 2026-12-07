// 留出集逐题打分：输出与 tests/parity/data/ 里的基准同格式（编号 \t 0 \t 词:分|词:分…，按分数降序）。
// 用于核对核心改动前后逐题一致，也用来生成新基准。
// 用法：suzu_parity_cases <suzu.gguf> <suzu.vocab.txt> <cases.tsv> <输出> [线程数]
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <numeric>
#include <string>
#include <thread>
#include <vector>

#include "runtime/engine.h"

int main(int argc, char ** argv) {
    if (argc < 5) {
        std::fprintf(stderr, "用法：%s <suzu.gguf> <suzu.vocab.txt> <cases.tsv> <输出> [线程数]\n", argv[0]);
        return 64;
    }
    suzu::Engine e;
    suzu::EngineConfig cfg = e.config();
    cfg.model_path = argv[1];
    cfg.vocab_path = argv[2];
    cfg.n_threads = argc > 5 ? std::max(1, std::atoi(argv[5])) : 4;
    e.set_config(cfg);

    const std::vector<std::string> probe = {"经理", "经历", "精力"};
    auto t0 = std::chrono::steady_clock::now();
    for (;;) {
        auto r = e.score("他在公司当", probe, 0);
        if (r.status == suzu::ScoreStatus::Ok) break;
        if (r.status == suzu::ScoreStatus::NoModel || std::chrono::steady_clock::now() - t0 > std::chrono::seconds(60)) {
            std::printf("not ready: %s\n", suzu::score_reason(r.status));
            return 1;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }

    std::ifstream in(argv[3], std::ios::binary);
    std::ofstream out(argv[4], std::ios::binary);
    if (!in || !out) { std::fprintf(stderr, "打不开输入或输出文件\n"); return 2; }
    int n = 0, skipped = 0;
    std::string line;
    while (std::getline(in, line)) {
        // 编号 \t 候选组编号 \t 上文 \t 候选1|候选2|…
        size_t a = line.find('\t'), b = a == std::string::npos ? a : line.find('\t', a + 1),
               c = b == std::string::npos ? b : line.find('\t', b + 1);
        if (c == std::string::npos) { skipped++; continue; }
        std::string id = line.substr(0, a), ci = line.substr(a + 1, b - a - 1), ctx = line.substr(b + 1, c - b - 1);
        std::vector<std::string> cands;
        for (size_t p = c + 1; p <= line.size();) {
            size_t q = line.find('|', p);
            if (q == std::string::npos) q = line.size();
            if (q > p) cands.push_back(line.substr(p, q - p));
            p = q + 1;
        }
        auto r = e.score(ctx, cands, 0);   // 0 = 等到算完
        if (r.status != suzu::ScoreStatus::Ok) { skipped++; continue; }
        std::vector<int> idx(r.cands.size());
        std::iota(idx.begin(), idx.end(), 0);
        std::stable_sort(idx.begin(), idx.end(), [&](int x, int y) { return r.scores[x] > r.scores[y]; });
        out << id << '\t' << ci << '\t';
        for (size_t i = 0; i < idx.size(); i++) {
            char sc[32];
            std::snprintf(sc, sizeof sc, "%.3f", r.scores[idx[i]]);
            out << (i ? "|" : "") << r.cands[idx[i]] << ':' << sc;
        }
        out << '\n';
        n++;
    }
    std::printf("scored %d, skipped %d\n", n, skipped);
    return 0;
}
