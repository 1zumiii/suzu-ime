// 前缀树单元测试：哈希查子节点与共享树缓存（无模型，秒级）
#include <cstdio>
#include <unordered_map>
#include <vector>

#include "model/prefix_tree.h"

namespace {
int g_checks = 0, g_failed = 0;
}  // namespace

#define CHECK(cond)                                                              \
    do {                                                                         \
        g_checks++;                                                              \
        if (!(cond)) {                                                           \
            g_failed++;                                                          \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                        \
    } while (0)

// 前缀树：候选多时走哈希查子节点，结构须与线性查找一致（子节点唯一、按首次出现排序、每个候选的路径还原出它的字）；
// 大词表的共享树按内容缓存，内容一变就重建
int main() {
    std::vector<suzu::TokenSeq> cands;
    uint32_t r = 12345;
    auto rnd = [&r] { r = r * 1103515245u + 12345u; return (r >> 16) & 0x7fff; };
    for (int i = 0; i < 25000; i++) {
        suzu::TokenSeq s(1 + rnd() % 3);
        for (auto & t : s) t = (suzu::Token)(rnd() % 300);
        cands.push_back(s);
    }
    for (bool big : {false, true}) {
        std::vector<suzu::TokenSeq> c(cands.begin(), cands.begin() + (big ? (long)cands.size() : 40));
        suzu::PrefixTree t(c, 12, true);
        const auto & nodes = t.nodes();
        bool ok = true;
        std::vector<int> first_seen(nodes.size(), -1);
        for (size_t i = 0; i < nodes.size(); i++) {
            std::unordered_map<suzu::Token, int> seen;
            for (int ch : nodes[i].children)
                if (!seen.emplace(nodes[ch].token, ch).second || nodes[ch].parent != (int)i) ok = false;
            for (int ci : nodes[i].ends_here) {
                suzu::TokenSeq path;
                for (int n = (int)i; n > 0; n = nodes[n].parent) path.insert(path.begin(), nodes[n].token);
                if (path != c[(size_t)ci]) ok = false;
            }
        }
        // 子节点按首次出现排序：同一父节点下，先挂的子节点由更早的候选建出
        std::vector<int> born(nodes.size(), -1);
        for (int ci = 0; ci < (int)c.size(); ci++) {
            int cur = 0;
            for (suzu::Token tk : c[(size_t)ci]) {
                for (int ch : nodes[cur].children)
                    if (nodes[ch].token == tk) { cur = ch; break; }
                if (born[cur] < 0) born[cur] = ci;
            }
        }
        for (const auto & n : nodes)
            for (size_t k = 1; k < n.children.size(); k++)
                if (born[n.children[k - 1]] > born[n.children[k]]) ok = false;
        CHECK(ok);
    }
    auto a = suzu::shared_word_tree(cands, 12);
    std::vector<suzu::TokenSeq> copy = cands;
    CHECK(suzu::shared_word_tree(copy, 12) == a);
    copy.back().push_back(7);
    auto b = suzu::shared_word_tree(copy, 12);
    CHECK(b != a);
    CHECK(b->nodes().size() >= a->nodes().size());
    CHECK(suzu::shared_word_tree(copy, 2) != b);
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
