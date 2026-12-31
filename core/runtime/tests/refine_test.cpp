// 精排阶段与记忆跟踪的单测，不需要模型。
#include <cmath>
#include <cstdio>
#include <random>

#include "runtime/refine_stage.h"
#include "runtime/tests/fake_refiner.h"

using namespace suzu;
using refine_test::FakeLog;
using refine_test::FakeRefiner;

static int g_fail = 0;
static void check(bool ok, const char * what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) g_fail++;
}

struct Rig {
    std::shared_ptr<FakeLog> log = std::make_shared<FakeLog>();
    FakeRefiner r{log};
    MemoTrack t{r};
    void see(const std::string & s, int64_t now = 100) {
        t.sync(utf8_to_u32(s), now);
        t.read(1000);
    }
};

static void test_track() {
    {
        Rig x;
        x.see("今天天气"); x.see("今天天气不错"); x.see("今天天气不错");
        check(x.r.memory() == "|今天天气不错" && x.log->ever == "|今天天气不错", "续写只读新增的字，看到同样的文字不重读");
        x.see("今天天气不");
        check(x.r.memory() == "|今天天气不", "退格退回一个字");
        x.see("今天天气很好");
        check(x.r.memory() == "|今天天气很好", "改字先退回再读");
        x.see("我知道了");
        check(x.r.memory() == "|今天天气很好|我知道了", "换了一段：另起一段，前面的保留");
        x.see("我知道的事");
        check(x.r.memory() == "|今天天气很好|我知道的事", "新一段里退格不影响前一段");
        x.see("好");
        check(x.r.memory() == "|今天天气很好|我知道的事|好", "很短的新一段不与旧文字误对");
    }
    {
        Rig x;
        std::string head;
        for (int i = 0; i < 60; i++) head += i % 2 ? "山" : "水";
        x.see("开头几个字" + head);
        x.see("开头几个字");
        check(x.r.memory() == "|开头几个字" && x.log->clears > 0, "一次删掉很多字：回到段首重读，不留旧内容");
        x.see("另外一件事情");
        x.see("另外一件事情" + head);
        x.see("另外一个想法");
        check(x.r.memory() == "|开头几个字|另外一个想法" && x.log->loads == 1, "整段改写：恢复到这一段之前");
    }
    {
        // 上文窗口只有 20 字，一直往后滑：记忆里仍是连续的全文
        Rig x;
        std::mt19937 g(317);
        std::u32string all;
        const auto to8 = [](const std::u32string & s) { std::string o; for (char32_t c : s) { o += (char)(0xE0 | (c >> 12)); o += (char)(0x80 | ((c >> 6) & 63)); o += (char)(0x80 | (c & 63)); } return o; };
        for (int i = 0; i < 600; i++) {
            for (unsigned k = g() % 3 + 1; k; k--) all += (char32_t)(0x4E00 + g() % 3000);
            x.see(to8(all.size() > 20 ? all.substr(all.size() - 20) : all));
        }
        check(x.r.memory() == "|" + to8(all), "窗口滑动：每个字只读一次，不漏不重");
        // 随机打字与退格：记忆的结尾始终等于眼前的文字，读入量与总长无关
        Rig y;
        std::u32string cur;
        bool same = true;
        for (int i = 0; i < 3000; i++) {
            if (g() % 4 == 0 && cur.size() > 6) cur.resize(cur.size() - g() % 5 - 1);
            else cur += (char32_t)(0x4E00 + g() % 3000);
            if (cur.size() > 300) cur.clear(), cur += U"换行以后";
            y.see(to8(cur));
            const std::string m = y.r.memory(), c = "|" + to8(cur);
            same = same && m.size() >= c.size() && m.compare(m.size() - c.size(), c.size(), c) == 0;
        }
        check(same, "随机打字与退格 3000 步：记忆的结尾始终等于眼前的文字");
        check(y.t.counts().read < 9000, "读入量没有随长度增长");
    }
    {
        Rig x;
        x.see("旧的内容", 100); x.see("新的内容", 100 + MemoTrack::kKeepSec);
        check(x.r.memory() == "|旧的内容|新的内容", "停顿 10 分钟以内保留");
        x.see("更新的内容", 101 + 2 * MemoTrack::kKeepSec);
        check(x.r.memory() == "|更新的内容", "停顿超过 10 分钟清空");
        x.see("时钟往回拨", 5);
        check(x.r.memory() == "|时钟往回拨", "系统时间大幅倒退时清空");
        x.t.forget();
        check(x.r.memory().empty(), "主动清空");
    }
    check(utf8_to_u32("\xE4\xBD").empty() && utf8_to_u32("a好😀").size() == 3, "UTF-8 解码与坏字节");
}

// 分小段读、中途换字换段，读完后的记忆与每次都读完的相同
static void test_chunks() {
    const auto to8 = [](const std::u32string & s) { std::string o; for (char32_t c : s) { o += (char)(0xE0 | (c >> 12)); o += (char)(0x80 | ((c >> 6) & 63)); o += (char)(0x80 | (c & 63)); } return o; };
    std::mt19937 g(94);
    bool same = true, tail = true;
    for (int round = 0; round < 300; round++) {
        Rig whole, part;
        std::u32string cur;
        for (int i = 0; i < 25; i++) {
            const unsigned k = g() % 10;
            if (k == 0) cur.clear();
            if (k < 3 && cur.size() > 5) cur.resize(cur.size() - g() % 4 - 1);
            else for (unsigned n = k == 0 ? 60 : g() % 3 + 1; n; n--) cur += (char32_t)(0x4E00 + g() % 3000);
            whole.see(to8(cur));
            part.t.sync(cur, 100);
            for (unsigned n = g() % 4; n; n--) part.t.read(8);
        }
        while (part.t.pending()) part.t.read(8);
        same = same && whole.r.memory() == part.r.memory();
        const std::string m = part.r.memory(), c = "|" + to8(cur);
        tail = tail && m.size() >= c.size() && m.compare(m.size() - c.size(), c.size(), c) == 0;
    }
    check(tail, "分小段读：读完后记忆的结尾是眼前的文字");
    check(same, "分小段读：与一次读完的记忆相同");

    Rig x;
    x.see("前一段的内容");
    x.t.sync(utf8_to_u32("中间这段还没有读"), 100);
    x.t.sync(utf8_to_u32("第三段文字"), 100);
    x.t.sync(utf8_to_u32("第三段改"), 100);
    std::vector<int> rest;
    check(x.t.take_rest(&rest) && rest.size() == 5 && x.r.memory() == "|前一段的内容|中间这段还没有读", "连换两段都没读：前面的先补读，只留当前段");

    auto log = std::make_shared<FakeLog>();
    RefineStage stage(std::make_unique<FakeRefiner>(log), RefineOptions());
    const SeenText seen{"这是突然切换过来的一大段文字而且马上就要接着打字", 100, 1};
    log->bonus = {{"经理", -9}, {"经历", -1}};
    std::vector<double> s = {-1, -1.5};
    check(stage.refine(seen, {"经理", "经历"}, {0, 0}, &s) == RefineStage::Outcome::Warming && s[0] == -1 && s[1] == -1.5 &&
              log->memory.empty(), "新文字很多：这一次不等，分数不动");
    int steps = 1;
    while (stage.step()) steps++;
    check(steps == 4 && log->memory.size() == 25, "空闲时分小段读完");
    check(stage.refine(seen, {"经理", "经历"}, {0, 0}, &s) == RefineStage::Outcome::Done && s[1] > s[0], "读完后参与重排");
}

static void test_stage() {
    const RefineOptions o;
    const auto Done = RefineStage::Outcome::Done, Skipped = RefineStage::Outcome::Skipped;
    check(refine_pick({-1, -3.6, -4}, {1, 1, 1}, o).empty(), "领先超过 2.5：跳过");
    check(refine_pick({-1, -3.4, -4}, {1, 1, 1}, o).size() == 3, "领先不到 2.5：比较");
    check(refine_pick({-1, -1.1, -1.2}, {0, 1, 1}, o) == std::vector<size_t>({1, 2}), "不认识的候选不参与");
    check(refine_pick(std::vector<double>(12, -1.0), std::vector<char>(12, 1), o).size() == 8, "只比前 8 名");
    std::vector<double> s = {-1, -2, -9};
    refine_merge({0, 1}, {-9, -2}, 0.4, &s);
    check(std::fabs(s[1] + 1) < 1e-12 && std::fabs(s[0] + 3.2) < 1e-12 && s[2] == -9, "合并后最高分不变，其余相对分差保留");

    auto log = std::make_shared<FakeLog>();
    RefineStage stage(std::make_unique<FakeRefiner>(log), o);
    const SeenText seen{"他在公司当", 100, 1};
    log->bonus = {{"经理", -9}, {"经历", -1}};
    s = {-1, -1.5};
    check(stage.refine(seen, {"经理", "经历"}, {0, 0}, &s) == Done && s[1] > s[0], "重排改变首位");
    s = {-5, -1e12, -1e12, -15};
    check(stage.refine(seen, {"经理", "经历", "龘", "精力"}, {0, 1, 1, 0}, &s) == Done &&
          s[1] > s[0] && s[2] == -1e12 && s[3] == -15, "领先超过门槛也补缺字，精排不认识的仍无分");
    s = {-1e12, -1e12};
    check(stage.refine(seen, {"经理", "经历"}, {1, 1}, &s) == Done && s[0] == -9 && s[1] == -1, "全部缺字时直接用精排分");
    s = {-1, -1.5};
    check(stage.refine({}, {"经理", "经历"}, {0, 0}, &s) == Skipped && s[0] == -1 && s[1] == -1.5, "没有可见文字：分数不动");
    log->fail = true;
    s = {-1, -1.5};
    check(stage.refine(seen, {"经理", "经历"}, {0, 0}, &s) == Skipped && s[0] == -1 && s[1] == -1.5 && log->memory.empty(),
          "精排失败：保留组合的分数，记忆清空");
    check(stage.refine(seen, {"经理", "经历"}, {0, 0}, &s) == Done && log->memory.size() == 6, "失败之后能从头恢复");
}

int main() {
    test_track();
    test_chunks();
    test_stage();
    std::printf(g_fail ? "%d FAILED\n" : "ALL OK\n", g_fail);
    return g_fail ? 1 : 0;
}
