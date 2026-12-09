// 推理核心（runtime/Engine）的端到端测试：真实模型，直接调用 Engine，不经任何宿主。
// 用法：suzu_engine_test <场景> <suzu.gguf> <suzu.vocab.txt> <临时目录>
//   场景：student | gen | ctx_miss | idle | race | loading | reinit | toggles | fusion | exit_wait | exit_window
// 每个场景单独一个进程（exit_* 检查的是带着工作线程退出）。输出 PASS/FAIL 行，全部通过时退出码为 0。
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <regex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#else
#include <unistd.h>
#endif

#include "runtime/engine.h"
#include "model/vocab.h"
#include "runtime/log.h"

namespace fs = std::filesystem;
using suzu::Engine;
using suzu::ScoreStatus;

namespace {

int g_fails = 0;
void check(const std::string & name, bool cond, const std::string & extra = "") {
    std::printf("%s %s%s\n", cond ? "PASS" : "FAIL", name.c_str(), extra.empty() ? "" : ("  [" + extra + "]").c_str());
    std::fflush(stdout);
    if (!cond) g_fails++;
}
int finish() {
    std::printf("%s\n", g_fails == 0 ? "ALL OK" : (std::to_string(g_fails) + " FAILED").c_str());
    std::fflush(stdout);
    return g_fails == 0 ? 0 : 1;
}

double now_ms() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}
void sleep_ms(double ms) { std::this_thread::sleep_for(std::chrono::microseconds((long long)(ms * 1000))); }

std::string join(const std::vector<std::string> & v, const char * sep) {
    std::string s;
    for (size_t i = 0; i < v.size(); i++) s += (i ? sep : "") + v[i];
    return s;
}

std::string read_file(const fs::path & p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}
void write_file(const fs::path & p, const std::string & s) {
    std::ofstream f(p, std::ios::binary);
    f << s;
}

// 状态 JSON 里某个整数字段（第一次出现）
std::optional<long long> status_int(const std::string & st, const std::string & pattern) {
    std::smatch m;
    if (std::regex_search(st, m, std::regex(pattern + "(\\d+)"))) return std::stoll(m[1].str());
    return std::nullopt;
}

// 本进程的内存（MB）与线程数：卸载模型后应还回内存，反复配置与重新初始化不泄漏线程
std::optional<long> self_mem_mb() {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&pmc, sizeof(pmc))) return std::nullopt;
    return (long)(pmc.PrivateUsage / (1024 * 1024));
#elif defined(__APPLE__)
    // footprint 的单位随大小变化（KB、MB、GB），卸载模型后常常只有几百 KB，统一换算成 MB
    std::string cmd = "footprint -p " + std::to_string(getpid()) +
                      " 2>/dev/null | awk '/Footprint:/ {v=$(NF-5); u=$(NF-4); if (u==\"KB\") v/=1024; else if (u==\"GB\") v*=1024; print int(v+0.5)}'";
    FILE * f = popen(cmd.c_str(), "r");
    if (!f) return std::nullopt;
    long v = -1;
    if (std::fscanf(f, "%ld", &v) != 1) v = -1;
    pclose(f);
    if (v < 0) return std::nullopt;
    return v;
#else
    std::ifstream f("/proc/self/status");
    std::string line;
    while (std::getline(f, line))
        if (line.rfind("VmRSS:", 0) == 0) return std::stol(line.substr(6)) / 1024;
    return std::nullopt;
#endif
}

int self_threads() {
#if defined(_WIN32)
    DWORD pid = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return -1;
    THREADENTRY32 te{};
    te.dwSize = sizeof(te);
    int n = 0;
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te))
        if (te.th32OwnerProcessID == pid) n++;
    CloseHandle(snap);
    return n;
#elif defined(__APPLE__)
    std::string cmd = "ps -M -p " + std::to_string(getpid()) + " | tail -n +2 | wc -l";
    FILE * f = popen(cmd.c_str(), "r");
    if (!f) return -1;
    int v = -1;
    if (std::fscanf(f, "%d", &v) != 1) v = -1;
    pclose(f);
    return v;
#else
    int n = 0;
    std::error_code ec;
    for (auto it = fs::directory_iterator("/proc/self/task", ec); !ec && it != fs::directory_iterator(); it.increment(ec)) n++;
    return n;
#endif
}

// 调用方：与桌面端宿主相同的两档时限（第一阶段与现场解码另一段上文），以及按分数排好的结果
struct Caller {
    Engine & e;
    double budget_ms = 40;
    double sync_budget_ms = 70;
    std::map<std::string, double> last_scores;

    struct Ranked {
        bool ok = false;
        std::string why;
        std::vector<std::string> order;
    };
    Ranked rank(const suzu::ScoreResult & r) {
        Ranked out;
        if (r.status != ScoreStatus::Ok) { out.why = suzu::score_reason(r.status); return out; }
        std::vector<int> idx(r.cands.size());
        std::iota(idx.begin(), idx.end(), 0);
        std::stable_sort(idx.begin(), idx.end(), [&](int a, int b) { return r.scores[a] > r.scores[b]; });
        last_scores.clear();
        for (size_t i = 0; i < r.cands.size(); i++) last_scores[r.cands[i]] = r.scores[i];
        out.ok = true;
        for (int i : idx) out.order.push_back(r.cands[i]);
        return out;
    }
    Ranked score(const std::string & ctx, const std::vector<std::string> & cands, bool allow_sync = true) {
        return rank(e.score(ctx, cands, allow_sync ? sync_budget_ms : budget_ms));
    }
    suzu::GenResult generate(const std::string & ctx, const std::string & in, int k, bool allow_sync = true) {
        return e.generate(ctx, in, k, allow_sync ? sync_budget_ms : budget_ms);
    }
    std::string status() const { return "{" + e.status_fields() + "}"; }
    std::optional<int> word_freq(const std::string & w) const {
        int v = e.word_weight(w);
        if (v < 0) return std::nullopt;
        return v;
    }
    template <class F> void config(F f) {
        suzu::EngineConfig c = e.config();
        f(c);
        e.set_config(c);
    }
};

const std::vector<std::string> kCands = {"经理", "经历", "精力"};

void setup(Caller & c, const std::string & model, const std::string & vocab, int threads = 2) {
    c.config([&](suzu::EngineConfig & cfg) {
        cfg.model_path = model;
        cfg.vocab_path = vocab;
        cfg.n_threads = threads;
    });
}

bool wait_ready(Caller & c, double limit_s = 60) {
    double t0 = now_ms();
    for (;;) {
        auto r = c.score("他在公司当", kCands, false);
        if (r.ok) return true;
        if (r.why == "no_model") { std::printf("FAIL: model failed to load (see rime_llm_log.txt)\n"); std::exit(1); }
        sleep_ms(50);
        if (now_ms() - t0 > limit_s * 1000) return false;
    }
}

// ---------------------------------------------------------------- 学生模型：排序合理性、平均耗时、词表外字
int run_student(Caller & c) {
    struct Case { const char * ctx; std::vector<std::string> cands; const char * want; };
    const std::vector<Case> cases = {
        {"他在公司当", {"经理", "经历", "精力"}, "经理"},
        {"他生病后住进了", {"医院", "议员", "意愿"}, "医院"},
        {"国会里的一位", {"医院", "议员", "意愿"}, "议员"},
        {"这是一起严重的", {"时间", "事件", "实践"}, "事件"},
        {"理论必须联系", {"时间", "事件", "实践"}, "实践"},
        {"老师给了我很多", {"知道", "指导", "之道"}, "指导"},
        {"他对这个方案提出了", {"意义", "异议", "一一"}, "异议"},
        {"数学课上老师讲了", {"公式", "共识", "公示"}, "公式"},
    };
    c.config([](suzu::EngineConfig & cfg) { cfg.n_threads = 4; });
    check("model loads", wait_ready(c));
    int hit = 0;
    for (const auto & k : cases) {
        auto r = c.score(k.ctx, k.cands);
        bool ok = r.ok && r.order[0] == k.want;
        hit += ok;
        std::printf("%s | %s -> %s (expect %s) %s\n", k.ctx, join(k.cands, "/").c_str(),
                    r.ok ? join(r.order, ">").c_str() : "nil", k.want, ok ? "OK" : "MISS");
    }
    std::printf("top-1: %d/%zu\n", hit, cases.size());
    check("top-1 at least 7 of 8", hit >= 7, std::to_string(hit));

    const int N = 600;
    double t0 = now_ms();
    for (int i = 1; i <= N; i++) {
        const auto & k = cases[i % cases.size()];
        c.score(std::string(k.ctx) + (i % 7 == 0 ? "的" : ""), k.cands);
    }
    std::printf("%d scores in %.0f ms (%.2f ms each)\n", N, now_ms() - t0, (now_ms() - t0) / N);

    // 词表外的字（<unk>）：模型分不可信，须排到末尾；否则单个生僻字的得分会高于任何真实的词
    const std::vector<std::string> oov = {"上游", "𦜳", "三个月", "𬳵"};
    c.score("遗留项目", oov);
    auto r = c.score("遗留项目", oov);
    auto is_oov = [](const std::string & w) { return w == "𦜳" || w == "𬳵"; };
    check("OOV candidates are ranked last", r.ok && r.order.size() == 4 && is_oov(r.order[2]) && is_oov(r.order[3]),
          r.ok ? join(r.order, ">") : r.why);
    check("OOV candidate has an invalid score (<= -1e9)", c.last_scores.count("𦜳") && c.last_scores["𦜳"] <= -1e9);
    return finish();
}

// ---------------------------------------------------------------- 候选生成：切分、适用范围、词频名次、词表外字、换词典
int run_gen(Caller & c, const fs::path & tmp) {
    fs::create_directories(tmp / "cn_dicts");
    // 格式同雾凇 cn_dicts：YAML 头以 ... 结束，之后每行 词<Tab>拼音<Tab>词频；ext 词典里放一个多音的重复词
    write_file(tmp / "cn_dicts/base.dict.yaml",
               "---\nname: base\n...\n# 注释行\n"
               "经理\tjing li\t100\n精力\tjing li\t90\n经历\tjing li\t80\n教练\tjiao lian\t50\n家里\tjia li\t40\n局里\tju li\t10\n"
               "看电影\tkan dian ying\t70\n快递员\tkuai di yuan\t60\n肯定要\tken ding yao\t20\n"
               "𰻞面\tbiang mian\t500\n"   // 含词表外字：不收
               "怎么\tzen me\t300\n这么\tzhe me\t200\n知名\tzhi ming\t30\n");
    write_file(tmp / "cn_dicts/ext.dict.yaml", "---\nname: ext\n...\n经理\tjing li\t5\n");
    c.sync_budget_ms = 0;
    const std::string CTX = "他在公司当";
    auto words_of = [](const suzu::GenResult & r) { return r.words; };

    // 1) 没有词典：no_lexicon；打分照常
    double t0 = now_ms();
    while (!c.e.is_ready()) {
        c.e.prepare(CTX);
        sleep_ms(50);
        if (now_ms() - t0 > 60000) { std::printf("FAIL: model never ready\n"); return 1; }
    }
    auto r = c.generate(CTX, "jl", 5);
    check("没有配置词典：no_lexicon", r.status == ScoreStatus::NoLexicon, suzu::score_reason(r.status));

    // 2) 配置词典（会重载模型；词典在模型就绪后的后台线程里加载）
    c.config([&](suzu::EngineConfig & cfg) { cfg.gen_beam = 50; });
    c.e.set_lexicon_dir((tmp / "cn_dicts").string());
    t0 = now_ms();
    do {
        c.e.prepare(CTX);
        sleep_ms(50);
        r = c.generate(CTX, "jl", 10);
    } while (r.status != ScoreStatus::Ok && now_ms() - t0 < 60000);
    check("配置词典后可以生成（束宽 50）", r.status == ScoreStatus::Ok, suzu::score_reason(r.status));
    auto words = words_of(r);
    check("简拼 jl：只返回首字母匹配的两字词", words.size() == 6 && join(words, "|").find("看电影") == std::string::npos, join(words, "|"));
    std::map<std::string, int> rank_of;
    for (size_t i = 0; i < r.words.size(); i++) rank_of[r.words[i]] = r.ranks[i];
    check("词频名次：经理 1、精力 2、经历 3、教练 4、家里 5、局里 6（多音重复词只算一次）",
          rank_of["经理"] == 1 && rank_of["精力"] == 2 && rank_of["经历"] == 3 && rank_of["教练"] == 4 && rank_of["家里"] == 5 &&
              rank_of["局里"] == 6);
    bool desc = true;
    for (size_t i = 1; i < r.scores.size(); i++) if (r.scores[i] > r.scores[i - 1]) desc = false;
    check("结果按模型分降序", desc);

    // 3) 束宽足够大时与逐个打分一致
    auto consistent = [&](const suzu::GenResult & g) {
        auto sr = c.score(CTX, g.words);
        if (!sr.ok) return false;
        for (size_t i = 0; i < g.words.size(); i++) {
            auto it = c.last_scores.find(g.words[i]);
            if (it == c.last_scores.end() || std::fabs(it->second - g.scores[i]) > 1e-3 || sr.order[i] != g.words[i]) return false;
        }
        return true;
    };
    check("与 score 的分数和顺序一致", consistent(r));

    // 4) 适用范围与切分
    r = c.generate(CTX, "jingli", 5);
    check("全拼 jingli：not_applicable", r.status == ScoreStatus::NotApplicable, suzu::score_reason(r.status));
    r = c.generate(CTX, "jing'li", 5);
    check("带隔音符的全拼：not_applicable", r.status == ScoreStatus::NotApplicable, suzu::score_reason(r.status));
    r = c.generate(CTX, "jingl", 5);
    check("混合输入 jingl：只返回首字读 jing 的词", r.status == ScoreStatus::Ok && r.words.size() == 3 &&
                                                        join(r.words, "").find("教练") == std::string::npos, join(r.words, "|"));
    r = c.generate(CTX, "j'l", 5);
    check("带隔音符的简拼 j'l（k = 5）", r.status == ScoreStatus::Ok && r.words.size() == 5);
    r = c.generate("我们一起去", "kdy", 5);
    check("三字简拼 kdy：看电影、快递员、肯定要", r.status == ScoreStatus::Ok && r.words.size() == 3, join(r.words, "|"));
    r = c.generate("我们一起去", "kandy", 5);
    check("三字混合输入 kandy：只有看电影", r.status == ScoreStatus::Ok && r.words.size() == 1 && r.words[0] == "看电影");
    r = c.generate(CTX, "zm", 5);
    check("z 同时匹配 z 与 zh：怎么、这么、知名", r.status == ScoreStatus::Ok && r.words.size() == 3, join(r.words, "|"));
    r = c.generate(CTX, "bm", 5);
    check("含词表外字的词不收：bm 无可生成的词", r.status != ScoreStatus::Ok || r.words.empty());
    r = c.generate(CTX, "jlkdy", 5);
    check("超过 3 个字：not_applicable", r.status == ScoreStatus::NotApplicable, suzu::score_reason(r.status));
    r = c.generate("我", "jl", 5);
    check("上文不足 2 个字：no_context", r.status == ScoreStatus::NoContext, suzu::score_reason(r.status));
    auto s = c.score("我", {"经理", "经历"});
    check("打分：上文不足 2 个字、短词：no_context", !s.ok && s.why == "no_context", s.why);
    s = c.score("", {"我想知道这个问题", "我想知道这各问题"});
    check("打分：没有上文、6 字以上的整句：照样打分（ime-116）", s.ok && s.order.size() == 2, s.why);
    check("状态里有生成的计数", c.status().find("\"gen\":{\"requests\":") != std::string::npos);

    // 词频查询：多音重复词取最大权重；单字、不在词典里的词返回空
    check("word_freq 取最大权重", c.word_freq("经理") == 100);
    check("word_freq 三字词", c.word_freq("看电影") == 70);
    check("word_freq 单字与未收录词为空", !c.word_freq("我") && !c.word_freq("不存在"));

    // extra.dict.yaml（本项目自己的补充词条）和 base、ext 一样被读，权重按重复词取最大
    write_file(tmp / "cn_dicts/extra.dict.yaml", "---\nname: extra\n...\n家里\tjia li\t999\n");
    c.e.set_lexicon_dir((tmp / "cn_dicts2").string());
    sleep_ms(100);
    c.e.set_lexicon_dir((tmp / "cn_dicts").string());
    t0 = now_ms();
    while (c.word_freq("家里") != 999 && now_ms() - t0 < 60000) sleep_ms(50);
    check("extra.dict.yaml 被读入（家里的权重取最大 999）", c.word_freq("家里") == 999);
    fs::remove(tmp / "cn_dicts/extra.dict.yaml");

    // 换词典目录：只重读词典索引，模型不重载（换的期间生成不可用，读完后用新词典）
    fs::create_directories(tmp / "cn_dicts2");
    write_file(tmp / "cn_dicts2/base.dict.yaml", "---\nname: base\n...\n经理\tjing li\t100\n精力\tjing li\t90\n");
    auto loads_before = status_int(c.status(), "\"loads\":");
    c.e.set_lexicon_dir((tmp / "cn_dicts2").string());
    t0 = now_ms();
    do {
        sleep_ms(50);
        r = c.generate(CTX, "jl", 10);
    } while (!(r.status == ScoreStatus::Ok && r.words.size() == 2) && now_ms() - t0 < 60000);
    check("换词典目录后 jl 只剩新词典里的两个词", r.status == ScoreStatus::Ok && r.words.size() == 2, std::to_string(r.words.size()));
    // 同一个（上文, 输入）在换词典之前生成过：结果必须按新词典重算，不能把缓存里旧词典的分数套到新词上
    check("换词典目录后生成的分数与逐个打分一致（没有沿用旧词典的缓存）", consistent(r));
    check("换词典目录没有重载模型", status_int(c.status(), "\"loads\":") == loads_before);
    check("换词典后 word_freq 跟着换", !c.word_freq("教练") && c.word_freq("经理") == 100);
    c.e.set_lexicon_dir((tmp / "cn_dicts").string());
    t0 = now_ms();
    do {
        sleep_ms(50);
        r = c.generate(CTX, "jl", 10);
    } while (!(r.status == ScoreStatus::Ok && r.words.size() == 6) && now_ms() - t0 < 60000);
    check("换回原目录后恢复 6 个词", r.status == ScoreStatus::Ok && r.words.size() == 6);

    // 5) score_gen：第一阶段的打分与生成合成一次请求，结果与分别调用相同
    c.budget_ms = 2000;
    const std::vector<std::string> C2 = {"经理", "经历", "精力", "家里"};
    auto sr = c.score(CTX, C2, false);
    auto s_sep = c.last_scores;
    auto gr = c.generate(CTX, "jl", 10, false);
    auto score_gen = [&](const std::string & ctx, const std::vector<std::string> & cands, const std::string & in,
                         suzu::ScoreGenMode mode = suzu::ScoreGenMode::Both) {
        return c.e.score_gen(ctx, cands, in, 10, mode, c.budget_ms);
    };
    auto sg_ok = [](const suzu::ScoreGenResult & q) { return q.score_tried && q.score.status == ScoreStatus::Ok; };
    auto gen_ok = [](const suzu::ScoreGenResult & q) { return q.gen_tried && q.gen.status == ScoreStatus::Ok; };
    auto why = [](bool tried, ScoreStatus st) { return std::string(tried ? suzu::score_reason(st) : "not_tried"); };
    auto q = score_gen(CTX, C2, "jl");
    bool g_same = gen_ok(q) && gr.status == ScoreStatus::Ok && q.gen.words.size() == gr.words.size() && q.gen.matched == gr.matched;
    if (g_same)
        for (size_t i = 0; i < gr.words.size(); i++)
            if (q.gen.words[i] != gr.words[i] || q.gen.ranks[i] != gr.ranks[i] || std::fabs(q.gen.scores[i] - gr.scores[i]) > 1e-9) g_same = false;
    auto q_rank = sg_ok(q) ? c.rank(q.score) : Caller::Ranked{};
    check("score_gen both：排序与 score 相同", q_rank.ok && sr.ok && q_rank.order == sr.order);
    check("score_gen both：生成结果与 generate 相同（词、分数、名次、匹配数）", g_same);
    check("score_gen 的打分与单独打分相同", q_rank.ok && c.last_scores == s_sep);
    q = score_gen(CTX, C2, "jingli");
    check("score_gen both，全拼：打分照常，生成 not_applicable",
          sg_ok(q) && !gen_ok(q) && why(q.gen_tried, q.gen.status) == "not_applicable", why(q.gen_tried, q.gen.status));
    q = score_gen(CTX, C2, "jingli", suzu::ScoreGenMode::GenFirst);
    check("score_gen gen_first，生成不适用：不打分",
          !sg_ok(q) && why(q.score_tried, q.score.status) == "not_tried" && why(q.gen_tried, q.gen.status) == "not_applicable");
    q = score_gen(CTX, C2, "jl", suzu::ScoreGenMode::GenFirst);
    check("score_gen gen_first，能生成：打分与生成都有", sg_ok(q) && gen_ok(q) && c.rank(q.score).order == sr.order);
    q = score_gen(CTX, {"经理"}, "jl");
    check("score_gen both，候选不足：不生成",
          !sg_ok(q) && why(q.score_tried, q.score.status) == "few_candidates" && why(q.gen_tried, q.gen.status) == "not_tried");
    q = score_gen("短", C2, "jl");
    check("score_gen both，上文不足：no_context，不生成",
          !sg_ok(q) && why(q.score_tried, q.score.status) == "no_context" && why(q.gen_tried, q.gen.status) == "not_tried");
    // 超时：打分任务照样算完进缓存（排在它后面的生成任务被撤掉，工作线程不会因此丢掉打分任务）
    const std::string CTX3 = "昨天下午我们在会议室里讨论了很久，最后决定由他来当";
    auto hits0 = status_int(c.status(), "\"cache_hits\":");
    c.budget_ms = 0.01;
    q = score_gen(CTX3, C2, "jl");
    c.budget_ms = 2000;
    check("score_gen 超时：打分返回 timeout", !sg_ok(q) && why(q.score_tried, q.score.status) == "timeout");
    sleep_ms(500);
    auto r3 = c.score(CTX3, C2, false);
    check("score_gen 超时后，同样的打分直接命中缓存", r3.ok && hits0 && status_int(c.status(), "\"cache_hits\":") == *hits0 + 1);
    check("状态里记录 score_gen 次数", status_int(c.status(), "\"score_gen\":") == 7);
    // 共用一次解码：打分与生成都没命中缓存时合成一个任务（状态里的 shared 加一）；关掉 share_decode 后各排一个
    auto shared = [&] { return status_int(c.status(), "\"shared\":").value_or(-1); };
    long long sh0 = shared();
    q = score_gen("上个月我们部门新来了一位", C2, "jl");
    check("score_gen 两边都要算：合成一个任务", sg_ok(q) && gen_ok(q) && !q.gen.words.empty() && shared() == sh0 + 1,
          std::to_string(shared() - sh0));
    check("合成任务的打分覆盖全部候选", sg_ok(q) && q.score.cands.size() == C2.size());
    c.config([](suzu::EngineConfig & cfg) { cfg.share_decode = false; });
    q = score_gen("上个月我们部门新来了两位", C2, "jl");
    c.config([](suzu::EngineConfig & cfg) { cfg.share_decode = true; });
    check("share_decode 关闭：不合成任务，结果照常", sg_ok(q) && gen_ok(q) && shared() == sh0 + 1);
    // 上文已预解码、原生候选都是单字：打分不需要解码，合成任务在工作线程里拆开，先交付打分。
    // 时限只有 2 ms 时打分照样返回（合成计算时要等生成的逐层解码，会一起超时）
    auto split = [&] { return status_int(c.status(), "\"split\":").value_or(-1); };
    const std::vector<std::string> SINGLE = {"经", "精", "家", "局"};
    const std::vector<std::string> HOT = {"我们明天早上八点在", "这件事情最后还是由", "他说下个月要去北京", "周末我打算在家里",
                                          "老师让我们每天都要", "这家店的菜做得非常", "她刚才在电话里说要", "我们公司新来的那个",
                                          "下雨天路上很滑所以", "这次考试的成绩比上"};
    long long sp0 = split();
    int ok_n = 0;
    for (const auto & h : HOT) {
        c.e.prepare(h);
        sleep_ms(300);
        c.budget_ms = 2;
        q = score_gen(h, SINGLE, "jl");
        c.budget_ms = 2000;
        if (sg_ok(q)) ok_n++;
    }
    check("热上文、单字候选、2 ms：打分全部返回", ok_n == (int)HOT.size(), std::to_string(ok_n) + "/" + std::to_string(HOT.size()));
    check("热上文、单字候选：合成任务被拆开", split() - sp0 == (long long)HOT.size(), std::to_string(split() - sp0));
    return finish();
}

// ---------------------------------------------------------------- 上文未命中归因（状态里的 ctx_miss）
int run_ctx_miss(Caller & c) {
    c.budget_ms = 0;
    c.sync_budget_ms = 0;   // 0 = 等到算完
    double t0 = now_ms();
    while (!c.e.is_ready()) {
        c.e.prepare("他在公司当");
        sleep_ms(50);
        if (now_ms() - t0 > 60000) { std::printf("FAIL: model never ready\n"); return 1; }
    }
    c.score("他在公司当", kCands);

    const std::vector<std::string> KINDS = {"no_prepare", "other_ctx", "queued", "replaced", "evicted", "late"};
    using Snap = std::map<std::string, long long>;
    auto snap = [&] {
        Snap s;
        std::string st = c.status();
        for (const auto & k : KINDS)
            s[k] = status_int(st, k == "late" ? "\"late\":" : "\"" + k + "\":\\{\"n\":").value_or(-1);
        return s;
    };
    // want：应当各加几；ignore：这一步里顺带算的忙任务会计入的类别，不检查
    auto expect = [&](const std::string & name, const Snap & before, Snap want, std::vector<std::string> ignore = {}) {
        Snap after = snap();
        std::vector<std::string> bad;
        for (const auto & k : KINDS) {
            if (std::find(ignore.begin(), ignore.end(), k) != ignore.end()) continue;
            long long d = after[k] - before.at(k);
            if (d != want[k]) bad.push_back(k + "+" + std::to_string(d));
        }
        check(name, bad.empty(), join(bad, " "));
    };
    // 让工作线程忙一阵：长上文整段解码，1 ms 就返回，任务在后台继续算
    auto busy = [&](const std::string & ctx) {
        c.budget_ms = 1;
        c.score(ctx, kCands, false);
        c.budget_ms = 0;
    };
    const std::string LONG1 = "昨天下午我们在图书馆的二楼讨论了很久关于明年春天出去旅行的具体安排";
    const std::string LONG2 = "早上起来发现外面下了很大的雪于是决定今天在家里好好整理一下房间和书架";

    auto s = snap();
    c.e.prepare("今天天气很好我们去公园"); sleep_ms(300);
    c.score("今天天气很好我们去公园", kCands);
    expect("预解码命中：不计数", s, {});

    s = snap();
    c.e.prepare("明天要去医院复查"); sleep_ms(300);
    c.score("晚上回家路上买了", kCands);
    expect("准备的是另一段上文：other_ctx", s, {{"other_ctx", 1}});

    s = snap();
    c.e.prepare("晚上回家路上买了");
    expect("同一段上文的预解码来晚了：late", s, {{"late", 1}});

    sleep_ms(3200);
    s = snap();
    c.score("周末和朋友一起看了", kCands);
    expect("近期没有预解码：no_prepare", s, {{"no_prepare", 1}});

    s = snap();
    busy(LONG1);
    c.e.prepare("老师让我们下周交");
    c.score("老师让我们下周交", kCands);
    expect("预解码还在排队：queued", s, {{"queued", 1}}, {"no_prepare", "other_ctx"});
    sleep_ms(300);

    s = snap();
    busy(LONG2);
    c.e.prepare("妈妈打电话问我什么时候");
    c.e.prepare("公司楼下新开了一家");
    c.score("妈妈打电话问我什么时候", kCands);
    expect("预解码被顶掉：replaced", s, {{"replaced", 1}}, {"no_prepare", "other_ctx"});
    sleep_ms(300);

    s = snap();
    c.e.prepare("这本书我已经看了"); sleep_ms(300);
    c.e.prepare("下个月房租要涨"); sleep_ms(300);
    c.e.prepare("孩子放学回来说"); sleep_ms(300);
    c.score("这本书我已经看了", kCands);
    expect("准备过但槽位被改写：evicted", s, {{"evicted", 1}});

    // 预解码 A 已是 3 秒以前的事：打分 A 命中后，紧接着打分 B 仍是 no_prepare
    c.e.prepare("我昨天在超市买了"); sleep_ms(3500);
    s = snap();
    c.score("我昨天在超市买了", kCands);
    c.score("他们下午开会讨论", kCands);
    expect("旧预解码之后打分命中，再打另一段：no_prepare", s, {{"no_prepare", 1}});

    check("状态里有 ctx_miss 字段",
          std::regex_search(c.status(), std::regex("\"ctx_miss\":\\{\"no_prepare\":\\{\"n\":\\d+,\"long\":\\d+,\"ms\":\\d+\\}")));
    return finish();
}

// ---------------------------------------------------------------- 空闲自动卸载
int run_idle(Caller & c) {
    auto score_it = [&] { return c.score("他在公司当", kCands, false); };
    check("default idle_unload_sec is 0 (off)", c.e.config().idle_unload_sec == 0);
    c.config([](suzu::EngineConfig & cfg) { cfg.idle_unload_sec = 1; });
    check("model loads", wait_ready(c));
    auto loaded_mb = self_mem_mb();

    // 连续使用：每 0.3 秒打一次分，持续 3 秒（> 1 秒空闲时限），不应被卸载
    for (int i = 0; i < 10; i++) { score_it(); sleep_ms(300); }
    check("continuous use (every 0.3 s for 3 s, limit 1 s): NOT unloaded", c.e.is_ready());

    // 空闲：2.5 秒不用 → 应被卸载并还回内存
    sleep_ms(2500);
    check("idle > limit: unloaded", !c.e.is_ready());
    auto idle_mb = self_mem_mb();
    // 权重是文件映射（干净页）加约 20 MB 的 KV 与计算缓冲区：卸载后应明显还回
    check("memory returned after idle unload", loaded_mb && idle_mb && *idle_mb < *loaded_mb - 5,
          std::to_string(loaded_mb.value_or(-1)) + " MB -> " + std::to_string(idle_mb.value_or(-1)) + " MB");

    check("transparently reloads on next use", wait_ready(c));
    auto ranked = score_it();
    check("result correct after reload", ranked.ok && ranked.order[0] == "经理", ranked.ok ? join(ranked.order, ">") : ranked.why);

    c.config([](suzu::EngineConfig & cfg) { cfg.idle_unload_sec = 0; });
    sleep_ms(2500);
    check("idle_unload_sec = 0: never unloads", c.e.is_ready());
    return finish();
}

// ---------------------------------------------------------------- 卸载、加载、重新初始化、退出与输入交错
// 模型只由工作线程创建、使用、释放：这些时刻调用都在时限内返回、不崩溃，之后能自动恢复
int run_race(Caller & c) {
    // 卸载的那一刻用户正在打字：空闲时限 1 秒，在卸载前后的 3 秒里不停地打分与预解码
    c.config([](suzu::EngineConfig & cfg) { cfg.idle_unload_sec = 1; });
    check("model loads", wait_ready(c));
    c.score("他在公司当", kCands, false);
    sleep_ms(900);
    double worst = 0;
    int n = 0;
    bool saw_unloaded = false;
    std::vector<std::string> reasons;
    double t_end = now_ms() + 3000;
    while (now_ms() < t_end) {
        double a = now_ms();
        std::string ctx = "他在公司当";
        for (int i = 0; i < n % 3; i++) ctx += "的";
        auto r = c.score(ctx, kCands, false);
        c.e.prepare("他在公司当");
        worst = std::max(worst, now_ms() - a);
        if (!r.ok && std::find(reasons.begin(), reasons.end(), r.why) == reasons.end()) reasons.push_back(r.why);
        if (!c.e.is_ready()) saw_unloaded = true;
        n++;
        if (n % 50 == 0) sleep_ms(1200);   // 偶尔停一下，让空闲卸载真的发生
    }
    char w[32];
    std::snprintf(w, sizeof w, "%.1f ms", worst);
    check("calls across the unload moment: no crash", n > 50, std::to_string(n));
    check("every call returned within the time limit (<60 ms)", worst < 60, w);
    check("model was unloaded at some point", saw_unloaded);
    check("skips during unload/reload carry a reason", !reasons.empty(), join(reasons, ","));
    c.config([](suzu::EngineConfig & cfg) { cfg.idle_unload_sec = 0; });
    check("transparently reloads afterwards", wait_ready(c));
    auto ranked = c.score("他在公司当", kCands);
    check("result correct after the race", ranked.ok && ranked.order[0] == "经理", ranked.ok ? join(ranked.order, ">") : ranked.why);
    return finish();
}

int run_loading(Caller & c, const fs::path & tmp) {
    // 模型正在加载时反复收到输入：不重复加载、不丢最新上下文
    int calls = 0;
    double worst = 0;
    for (int i = 0; i < 300; i++) {
        double a = now_ms();
        c.e.prepare("他在公司当");
        c.score("他在公司当", kCands, false);
        worst = std::max(worst, now_ms() - a);
        calls++;
    }
    c.e.prepare("他长期缺乏锻炼，没有");
    char w[32];
    std::snprintf(w, sizeof w, "%.1f ms", worst);
    check("many calls while loading", calls > 20, std::to_string(calls));
    check("calls while loading return fast (<10 ms)", worst < 10, w);
    check("model becomes ready", wait_ready(c));
    std::string log = read_file(tmp / "rime_llm_log.txt");
    size_t loads = 0;
    for (size_t p = log.find("loading model:"); p != std::string::npos; p = log.find("loading model:", p + 1)) loads++;
    check("model created exactly once", loads == 1, std::to_string(loads));
    check("prepare(latest) is accepted once loaded", c.e.prepare("他长期缺乏锻炼，没有"));
    sleep_ms(300);
    auto r = c.score("他长期缺乏锻炼，没有", {"经理", "经历", "精力", "敬礼", "警力"}, false);
    check("scoring with the latest context works (prepared)", r.ok && r.order[0] == "精力", r.ok ? join(r.order, ">") : r.why);
    return finish();
}

int run_reinit(std::unique_ptr<Engine> & e, const std::string & model, const std::string & vocab) {
    // 引擎销毁后重新创建：工作线程不泄漏，空闲卸载仍然有效
    {
        Caller c{*e};
        setup(c, model, vocab);
        c.config([](suzu::EngineConfig & cfg) { cfg.idle_unload_sec = 1; });
        check("model loads", wait_ready(c));
    }
    int th1 = self_threads();
    e.reset();
    int th_after = self_threads();
    check("engine teardown stops the worker and its thread pool", th_after < th1, std::to_string(th1) + " -> " + std::to_string(th_after));
    e = std::make_unique<Engine>();
    Caller c{*e};
    setup(c, model, vocab);
    c.config([](suzu::EngineConfig & cfg) { cfg.idle_unload_sec = 1; });
    check("re-created engine can load", wait_ready(c));
    int th2 = self_threads();
    check("no thread leak across re-init", th2 <= th1, std::to_string(th1) + " -> " + std::to_string(th2));
    sleep_ms(2000);
    check("idle unload still works after re-init", !c.e.is_ready());
    check("works again afterwards", wait_ready(c));
    return finish();
}

int run_toggles(Caller & c) {
    // 配置反复切换：线程数不变，最后一次设置生效
    c.config([](suzu::EngineConfig & cfg) { cfg.idle_unload_sec = 3; });
    check("model loads", wait_ready(c));
    int th0 = self_threads();
    for (int i = 1; i <= 200; i++) c.config([&](suzu::EngineConfig & cfg) { cfg.idle_unload_sec = (i % 4 == 0) ? 0 : (i % 7 + 1); });
    c.config([](suzu::EngineConfig & cfg) { cfg.idle_unload_sec = 1; });
    sleep_ms(500);
    int th1 = self_threads();
    check("200 config changes: thread count unchanged", th1 <= th0, std::to_string(th0) + " -> " + std::to_string(th1));
    sleep_ms(1800);
    check("last setting (1 s) still takes effect", !c.e.is_ready());
    return finish();
}

}  // namespace


// ---------------------------------------------------------------- 组合推理（Pleroma）：两个模型按权重组合
// 第二个模型由环境变量 SUZU_TEST_MODEL_B / SUZU_TEST_VOCAB_B 给出，没有时跳过（退出码 77）。
// 可选 SUZU_TEST_LEXICON：词典目录，给了就再测组合下的候选生成与整句词图
int run_fusion(Caller & c, const std::string & model, const std::string & vocab, const fs::path & tmp) {
    const char * mb = std::getenv("SUZU_TEST_MODEL_B");
    const char * vb = std::getenv("SUZU_TEST_VOCAB_B");
    if (!mb || !vb) {
        std::printf("SKIP: 未设置 SUZU_TEST_MODEL_B / SUZU_TEST_VOCAB_B\n");
        return 77;
    }
    const std::string ctx = "他在公司当";
    std::vector<std::string> C = {"经理", "经历", "精力", "敬礼"};
    // 一个只有模型 A 认识的字：组合时含它的候选必须记为无效分
    {
        suzu::Vocab va, vbv;
        std::string err;
        if (va.load(vocab, &err) && vbv.load(vb, &err)) {
            for (size_t i = 3; i < va.size(); i++) {
                const std::string & p = va.piece((suzu::Token)i);
                if (p.size() == 3 && (unsigned char)p[0] >= 0xE4 && vbv.find(p) < 0) { C.push_back("经" + p); break; }
            }
        }
    }
    auto scores = [&](double budget = 0) {
        std::map<std::string, double> m;
        auto r = c.e.score(ctx, C, budget);
        if (r.status != ScoreStatus::Ok) return m;
        for (size_t i = 0; i < r.cands.size(); i++) m[r.cands[i]] = r.scores[i];
        return m;
    };
    auto set = [&](double w, int sched, const std::string & mbp, const std::string & vbp) {
        c.config([&](suzu::EngineConfig & cfg) {
            cfg.model_b_path = mbp;
            cfg.vocab_b_path = vbp;
            cfg.weight_a = w;
            cfg.fusion_schedule = sched;
        });
    };
    auto loads = [&] { return status_int(c.status(), "\"loads\":").value_or(-1); };
    auto close = [&](const std::map<std::string, double> & f, const std::map<std::string, double> & a,
                     const std::map<std::string, double> & b, double w, double tol, std::string * why) {
        if (f.size() != a.size() || f.size() != b.size() || f.empty()) { *why = "size"; return false; }
        for (auto & kv : f) {
            const double x = a.at(kv.first), y = b.at(kv.first);
            if (x <= -1e9 || y <= -1e9) continue;   // 单个模型的无效分不参与比较
            if (std::fabs(kv.second - (w * x + (1 - w) * y)) > tol) {
                *why = kv.first + " " + std::to_string(kv.second) + " vs " + std::to_string(w * x + (1 - w) * y);
                return false;
            }
        }
        return true;
    };

    check("模型 A 加载", wait_ready(c));
    const auto sa = scores();
    set(0.0, 1, mb, vb);
    check("权重 0：只加载模型 B", wait_ready(c) && c.e.fusion_status_json().find("\"mode\":\"single\"") != std::string::npos &&
                                       c.e.fusion_status_json().find(mb) != std::string::npos, c.e.fusion_status_json());
    const auto sb = scores();
    set(0.4, 1, mb, vb);
    check("组合加载", wait_ready(c) && c.e.fusion_status_json().find("\"mode\":\"fused\"") != std::string::npos,
          c.e.fusion_status_json());
    const int threads_fused = self_threads();
    const auto mem_fused = self_mem_mb();
    std::string why;
    auto f04 = scores();
    check("组合分数 = 0.4·A + 0.6·B", close(f04, sa, sb, 0.4, 2e-3, &why), why);
    if (C.size() > 4)
        check("只有一个模型认识的字：组合时记为无效分", f04.count(C.back()) && f04[C.back()] <= -1e9,
              C.back() + " " + std::to_string(f04[C.back()]));
    check("状态里有组合权重", c.status().find("\"fusion_weight_a\":0.4000") != std::string::npos);

    const long long l0 = loads();
    set(0.7, 1, mb, vb);
    auto f07 = scores();
    check("只改权重：不重新加载，分数按新权重", loads() == l0 && close(f07, sa, sb, 0.7, 2e-3, &why), why);

    // 打分超时（任务在后台算完进缓存）期间改权重：旧权重的结果不能进缓存
    c.e.score("这是一段新的上文用来测超时", C, 0.01);
    set(0.2, 1, mb, vb);
    sleep_ms(300);
    {
        auto r1 = c.e.score("这是一段新的上文用来测超时", C, 0);
        set(1.0, 1, mb, vb);
        wait_ready(c);
        std::map<std::string, double> a2, b2, f2;
        auto ra = c.e.score("这是一段新的上文用来测超时", C, 0);
        set(0.0, 1, mb, vb);
        wait_ready(c);
        auto rb = c.e.score("这是一段新的上文用来测超时", C, 0);
        for (size_t i = 0; i < C.size(); i++) {
            if (r1.status == ScoreStatus::Ok) f2[r1.cands[i]] = r1.scores[i];
            if (ra.status == ScoreStatus::Ok) a2[ra.cands[i]] = ra.scores[i];
            if (rb.status == ScoreStatus::Ok) b2[rb.cands[i]] = rb.scores[i];
        }
        check("超时期间改了权重：之后拿到的是新权重的结果", r1.status == ScoreStatus::Ok && close(f2, a2, b2, 0.2, 2e-3, &why),
              why);
    }

    set(1.0, 1, mb, vb);
    check("权重 1：回到模型 A", wait_ready(c) && c.e.fusion_status_json().find("\"mode\":\"single\"") != std::string::npos);
    auto s1 = scores();
    bool same = s1.size() == sa.size();
    for (auto & kv : sa) same = same && s1.count(kv.first) && s1[kv.first] == kv.second;
    check("权重 1 的分数与单独的模型 A 逐位相同", same);

    set(0.4, 0, mb, vb);
    wait_ready(c);
    auto fs0 = scores();
    set(0.4, 1, mb, vb);
    wait_ready(c);
    auto fs1 = scores();
    check("依次与同时算的组合分数相同", fs0 == fs1);

    // 模型 B 读不到：加载失败、说明原因，不崩溃；改回来后恢复
    set(0.4, 1, (tmp / "no_such_model.gguf").string(), vb);
    double t0 = now_ms();
    ScoreStatus st = ScoreStatus::Loading;
    while (now_ms() - t0 < 10000) {
        st = c.e.score(ctx, C, 0).status;
        if (st != ScoreStatus::Loading) break;
        sleep_ms(20);
    }
    check("模型 B 读不到：no_model，状态写明是模型 B", st == ScoreStatus::NoModel &&
                                                         c.e.fusion_status_json().find("model B") != std::string::npos,
          c.e.fusion_status_json());
    set(0.4, 1, mb, vb);
    // 同一配置失败后 30 秒内不重试，这里配置变了，立即重试
    check("改回能读的模型 B 后恢复", wait_ready(c) && scores() == fs1);

    // 反复改权重、跨过 0 与 1、换调度：线程与内存不增长
    for (int i = 0; i < 60; i++) {
        const double w = (i % 10 == 9) ? 1.0 : (i % 10 == 4) ? 0.0 : 0.2 + 0.05 * (i % 8);
        set(w, (i / 20) % 2, mb, vb);
        c.e.score(ctx + std::to_string(i), C, 40);
    }
    set(0.4, 1, mb, vb);
    wait_ready(c);
    scores();
    sleep_ms(200);
    const int threads_after = self_threads();
    const auto mem_after = self_mem_mb();
    check("反复切换后线程数不增长", threads_after <= threads_fused, std::to_string(threads_fused) + " → " + std::to_string(threads_after));
    check("反复切换后内存不明显增长（< 30 MB）", mem_fused && mem_after && *mem_after < *mem_fused + 30,
          std::to_string(mem_fused.value_or(-1)) + " → " + std::to_string(mem_after.value_or(-1)) + " MB");

    if (const char * lex = std::getenv("SUZU_TEST_LEXICON"); lex && fs::exists(lex)) {
        fs::create_directories(tmp / "lexuser");
        c.config([&](suzu::EngineConfig & cfg) {
            cfg.lexicon_dir = lex;
            cfg.lexicon_user_dir = (tmp / "lexuser").string();
            cfg.gen_beam = 20;
        });
        wait_ready(c);
        suzu::GenResult g;
        double tl = now_ms();
        do { g = c.e.generate(ctx, "jl", 6, 0); if (g.status == ScoreStatus::NoLexicon) sleep_ms(50); }
        while (g.status == ScoreStatus::NoLexicon && now_ms() - tl < 30000);
        check("组合：简拼生成可用", g.status == ScoreStatus::Ok && !g.words.empty(), suzu::score_reason(g.status));
        bool gen_ok = g.status == ScoreStatus::Ok;
        if (gen_ok) {
            auto r = c.e.score(ctx, g.words, 0);
            for (size_t i = 0; i < g.words.size() && r.status == ScoreStatus::Ok; i++)
                gen_ok = gen_ok && std::fabs(r.scores[i] - g.scores[i]) < 2e-3;
            gen_ok = gen_ok && r.status == ScoreStatus::Ok;
        }
        check("组合：生成的分数与逐个打分一致（都是加权和）", gen_ok);
        auto lat = c.e.lattice_decode("今天天气不错", "womenyiqiquchifan", 2, 7, 0);
        check("组合：整句词图可用", lat.status == ScoreStatus::Ok && !lat.texts.empty(),
              lat.texts.empty() ? suzu::score_reason(lat.status) : lat.texts[0]);
        // 换同架构的另一组合（词表不变）：词典索引沿用，不重读
        const std::string log0 = read_file(tmp / "rime_llm_log.txt");
        set(0.4, 0, mb, vb);
        wait_ready(c);
        sleep_ms(300);
        const std::string log1 = read_file(tmp / "rime_llm_log.txt");
        check("换调度（词表不变）：词典索引沿用", log1.size() > log0.size() &&
                                                    log1.substr(log0.size()).find("lexicon reused") != std::string::npos);
    }
    return finish();
}

int main(int argc, char ** argv) {
    if (argc < 5) {
        std::fprintf(stderr, "用法：%s <student|gen|ctx_miss|idle|race|loading|reinit|toggles|exit_wait|exit_window> <suzu.gguf> <suzu.vocab.txt> <临时目录>\n", argv[0]);
        return 64;
    }
    const std::string kase = argv[1], model = argv[2], vocab = argv[3];
    const fs::path tmp = argv[4];
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp);
    suzu::log_set_dir(tmp.string());

    auto e = std::make_unique<Engine>();
    if (kase == "reinit") return run_reinit(e, model, vocab);
    Caller c{*e};
    setup(c, model, vocab);
    if (kase == "student") return run_student(c);
    if (kase == "gen") return run_gen(c, tmp);
    if (kase == "ctx_miss") return run_ctx_miss(c);
    if (kase == "idle") return run_idle(c);
    if (kase == "race") return run_race(c);
    if (kase == "loading") return run_loading(c, tmp);
    if (kase == "toggles") return run_toggles(c);
    if (kase == "fusion") return run_fusion(c, model, vocab, tmp);
    if (kase == "exit_wait") {
        // 工作线程空闲等待时退出
        c.config([](suzu::EngineConfig & cfg) { cfg.idle_unload_sec = 600; });
        check("model loads", wait_ready(c));
        int rc = finish();
        std::exit(rc);
    }
    if (kase == "exit_window") {
        // 工作线程正在算（超时被放弃的任务还在跑）时退出
        check("model loads", wait_ready(c));
        c.budget_ms = 0.01;
        for (int i = 1; i <= 20; i++) c.score("退出时还在算的上文第" + std::to_string(i) + "次", {"经理", "经历", "精力", "敬礼"}, false);
        int rc = finish();
        std::exit(rc);
    }
    std::fprintf(stderr, "未知场景 %s\n", kase.c_str());
    return 64;
}
