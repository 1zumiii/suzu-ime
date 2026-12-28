// 上文里登记过的英文词：逐字母给专用编号，长度与截断口径不变，其余文字同原来的编码
#include <cstdio>
#include <fstream>
#include <string>

#include "model/vocab.h"

using namespace suzu;

static int failed = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %d: %s\n", __LINE__, #x); failed++; } } while (0)

int main(int argc, char ** argv) {
    if (argc < 2) return 2;
    const std::string path = std::string(argv[1]) + "/context_words_vocab.txt";
    { std::ofstream(path, std::ios::binary) << "[PAD]\n[UNK]\n[BOS]\n这\n个\n错\n误\n很\n多\n"; }
    Vocab v;
    std::string err;
    CHECK(v.load(path, &err));
    const TokenSeq plain = v.encode("这个bug很多");
    CHECK(v.encode_text("这个bug很多") == plain);          // 没登记时与 encode 相同

    v.set_latin_words({"app", "bug"});
    const Token n = (Token)v.size();
    CHECK((v.encode_text("这个bug很多") == TokenSeq{3, 4, n + 3, n + 4, n + 5, 7, 8}));
    CHECK(v.encode_text("Bug") == v.encode_text("bug"));   // 不计大小写
    CHECK(v.encode_text("bugs") == v.encode("bugs"));      // 整段字母相同才算
    CHECK(v.encode_text("bug").size() == 3 && v.is_latin(n) && v.is_latin(n + 5) && !v.is_latin(n + 6) && !v.is_latin(n - 1));
    CHECK(v.is_unknown(n));
    CHECK(v.encode("bug") == TokenSeq(3, kUnkToken));      // 候选与词典不受影响
    CHECK((v.encode_context("这个bug很多", 4) == TokenSeq{kBosToken, n + 4, n + 5, 7, 8}));
    std::printf(failed ? "%d failed\n" : "ok\n", failed);
    return failed ? 1 : 0;
}
