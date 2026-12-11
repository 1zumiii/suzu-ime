// 模糊音研究用（不进产品）：core/tools/rescore.cpp 的副本，多收可选的模型 B 与权重，用于 Syzygy 组合打分。
// 只用模型给候选打分（tools/corpus_report.py --rescore 的辅助程序）。
// 从标准输入逐行读“上文<Tab>词|词…”，向标准输出逐行写“分|分…”（与输入同序）；上文不足 2 个字等不能打分时写 skip。
// 不写任何文件（日志也不写）。
// 用法：suzu_rescore_fused <A.gguf> <A.vocab.txt> [<B.gguf> <B.vocab.txt> <weight_a>]
// 只给 A 时与 suzu_rescore 相同；给了 B 时按 weight_a 组合（见 model/fused_model.h）
#include <chrono>
#include <cstdio>
#include <iostream>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "runtime/engine.h"

int main(int argc, char ** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "用法：%s <A.gguf> <A.vocab.txt> [<B.gguf> <B.vocab.txt> <weight_a>]\n", argv[0]);
        return 64;
    }
    std::ios::sync_with_stdio(false);
    suzu::Engine e;
    suzu::EngineConfig cfg = e.config();
    cfg.model_path = argv[1];
    cfg.vocab_path = argv[2];
    if (argc >= 6) {
        cfg.model_b_path = argv[3];
        cfg.vocab_b_path = argv[4];
        cfg.weight_a = std::stod(argv[5]);
    }
    e.set_config(cfg);

    auto t0 = std::chrono::steady_clock::now();
    for (;;) {
        auto r = e.score("他在公司当", {"经理", "经历"}, 0);
        if (r.status == suzu::ScoreStatus::Ok) break;
        if (r.status == suzu::ScoreStatus::NoModel || std::chrono::steady_clock::now() - t0 > std::chrono::seconds(60)) {
            std::fprintf(stderr, "model not ready: %s\n", suzu::score_reason(r.status));
            return 1;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t tab = line.find('\t');
        std::vector<std::string> cands;
        if (tab != std::string::npos) {
            for (size_t p = tab + 1; p <= line.size();) {
                size_t q = line.find('|', p);
                if (q == std::string::npos) q = line.size();
                if (q > p) cands.push_back(line.substr(p, q - p));
                p = q + 1;
            }
        }
        if (tab == std::string::npos || cands.size() < 2) { std::cout << "skip\n"; continue; }
        auto r = e.score(line.substr(0, tab), cands, 0);   // 0 = 等到算完
        if (r.status != suzu::ScoreStatus::Ok) { std::cout << "skip\n"; continue; }
        std::map<std::string, double> sc;
        for (size_t i = 0; i < r.cands.size(); i++) sc[r.cands[i]] = r.scores[i];
        for (size_t i = 0; i < cands.size(); i++) {
            auto it = sc.find(cands[i]);
            char buf[32];
            std::snprintf(buf, sizeof buf, "%.4f", it == sc.end() ? -1e9 : it->second);
            std::cout << (i ? "|" : "") << buf;
        }
        std::cout << '\n';
    }
    return 0;
}
