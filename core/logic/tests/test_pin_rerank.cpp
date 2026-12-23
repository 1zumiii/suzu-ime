// AI 重排保留置顶候选：pin_cand_filter 提到最前的词不被模型分挪走
#include "test_util.h"

#include <map>
#include <memory>

#include "fakes.h"
#include "logic/place_mapped.h"
#include "logic/rerank_filter.h"
#include "logic/shared.h"

using namespace suzu::logic;

namespace {

Cand phrase(const std::string & text, bool pinned = false) {
    Cand c;
    c.text = text;
    c.start = 0;
    c.end = 6;
    c.type = "phrase";
    c.pinned = pinned;
    return c;
}

std::vector<Cand> run(const std::vector<Cand> & native, std::optional<int> expected_pin = std::nullopt) {
    t::FakeHost host;
    host.ud = "/nonexistent/suzu-pin-rerank";
    host.cfg.v["translator/dictionary"] = "suzu";
    host.cfg.v["llm_rerank/badge"] = "◇";
    host.sid = "pin_rerank";
    host.in = "xiaoyi";
    host.opts["ai_rerank"] = true;
    t::FakeBackend ai;
    ai.fixnote = expected_pin.has_value();  // 让过滤器保留回放字段
    // 人名“小翼”模型分远低于“校医”
    const std::map<std::string, double> scores = {{"小翼", -12}, {"校医", -2}, {"小姨", -3}, {"效益", -5}};
    ai.score_of = [&](const std::string & s) -> std::optional<double> {
        auto it = scores.find(s);
        if (it == scores.end()) return std::nullopt;
        return it->second;
    };
    shared().filter_cache.reset();
    shared().cand_cap.reset();
    auto st = std::make_unique<SessionState>();
    st->history = {"昨天就让他们把"};
    std::vector<Cand> cands = native;
    for (size_t i = 0; i < cands.size(); i++) cands[i].src = static_cast<int>(i);
    RerankFilter filter(host, *st, &ai);
    size_t k = 0;
    auto out = filter.begin([&]() -> std::optional<Cand> {
        if (k >= cands.size()) return std::nullopt;
        return cands[k++];
    });
    if (expected_pin) {
        const auto & info = st->select_info;
        const auto * pin = info && info->rp ? info->rp->get("pinned") : nullptr;
        CHECK(pin && pin->encode() == std::to_string(*expected_pin));
    }
    return out;
}

std::string texts(const std::vector<Cand> & v) {
    std::string s;
    for (auto & c : v) s += (s.empty() ? "" : ",") + c.text;
    return s;
}

}  // namespace

TCASE("pin_rerank") {
    // 对照：没有置顶时，模型把“校医”换到首位
    auto plain = run({phrase("小翼"), phrase("校医"), phrase("小姨"), phrase("效益")});
    CHECK(!plain.empty() && plain[0].text == "校医");

    // 置顶“小翼”：固定在首位，不挂模型标记，其后照常按模型重排
    auto pinned = run({phrase("小翼", true), phrase("校医"), phrase("小姨"), phrase("效益")}, 1);
    CHECK_EQ(texts(pinned), std::string("小翼,校医,小姨,效益"));
    CHECK(!pinned.empty() && pinned[0].comment.find("◇") == std::string::npos);
    CHECK(pinned.size() > 1 && pinned[1].comment.find("◇") == std::string::npos);

    // 多个置顶词保持置顶顺序；其余候选照常重排（校医比效益高 3 分，过了短词门控）
    auto two = run({phrase("小翼", true), phrase("小姨", true), phrase("效益"), phrase("校医")});
    CHECK_EQ(texts(two), std::string("小翼,小姨,校医,效益"));

    // 降频：模型给分最高也不早于第 4 位；候选不够时排在最后；置顶的词仍在它前面
    auto low = [](const std::string & text) { Cand c = phrase(text); c.not_before = 3; return c; };
    CHECK_EQ(texts(run({phrase("小翼"), phrase("小姨"), phrase("效益"), low("校医")})), std::string("小姨,效益,小翼,校医"));
    CHECK_EQ(texts(run({phrase("小翼"), low("校医"), phrase("小姨")})), std::string("小姨,小翼,校医"));
    CHECK_EQ(texts(run({phrase("小翼", true), phrase("小姨"), phrase("效益"), low("校医"), phrase("小艺")})).substr(0, 21), std::string("小翼,小姨,效益,"));

    // 全部是置顶词
    auto all = run({phrase("小翼", true), phrase("效益", true)});
    CHECK_EQ(texts(all), std::string("小翼,效益"));
}

Cand mapped(const std::string & text, const std::string & type) {
    Cand c = phrase(text);
    c.type = type;
    return c;
}

TCASE("放回英文词与中英连写时不越过置顶") {
    const auto based = [](const std::string & text, const std::string & type) { Cand c = mapped(text, type); c.base = BaseScore{-10, 0}; return c; };
    const std::vector<Cand> cap = {phrase("小翼", true), phrase("小姨", true), phrase("效益")};
    const auto place = [&](std::vector<MappedCand> m) { return texts(place_mapped(cap, m)); };
    CHECK_EQ(place({{based("小Yi", "sentence"), ""}}), std::string("小翼,小姨,小Yi,效益"));
    CHECK_EQ(place({{based("小Yi", "sentence"), ""}, {based("晓Yi", "sentence"), ""}}), std::string("小翼,小姨,小Yi,晓Yi,效益"));
    CHECK_EQ(place({{based("T恤", "table"), ""}}), std::string("小翼,小姨,T恤,效益"));
    CHECK_EQ(place({{based("小Yi", "sentence"), "小翼"}}), std::string("小翼,小姨,小Yi,效益"));   // 锚点本身是置顶词
    CHECK_EQ(place({{mapped("📈", "emoji_custom"), "小翼"}}), std::string("小翼,📈,小姨,效益"));    // 用户写明跟着这个词的照旧
    // 走完整的重排
    auto out = run({phrase("小翼", true), based("小Yi", "sentence"), phrase("效益"), phrase("校医")});
    CHECK_EQ(texts(out), std::string("小翼,小Yi,校医,效益"));
}

TCASE("不占首位的候选跟在首选后") {
    const auto tool = [](const std::string & text) { Cand c = mapped(text, ""); c.quality = 100; c.after_first = true; return c; };
    // 星期原本排在最前且 quality 很大：不参与打分，几条依次跟在首选后
    auto week = run({tool("星期三"), tool("周三"), phrase("小姨"), phrase("效益"), phrase("校医")});
    CHECK(week.size() == 5 && !week[0].after_first && week[1].text == "星期三" && week[2].text == "周三");
    // 置顶词都在它前面；没有别的候选时它就是首位
    CHECK_EQ(texts(run({phrase("小翼", true), phrase("小姨", true), tool("星期三"), phrase("效益")})), std::string("小翼,小姨,星期三,效益"));
    CHECK_EQ(texts(run({tool("星期三"), tool("周三")})), std::string("星期三,周三"));
}

TCASE("两个字母的英文让出首位") {
    CHECK(yields_first(2, false, "OCSP") && yields_first(2, true, "阿Q"));
    CHECK(!yields_first(2, true, "ok") && !yields_first(2, true, "安全") && !yields_first(2, false, "安全"));
    CHECK(!yields_first(3, false, "OCSP") && !yields_first(6, true, "打call"));
}

TCASE("mapped_rerank") {
    // 候选映射 xiaoyi→小翼（拼音键）：重排后仍紧跟首选，词表里原有的“小翼”不再重复出现
    auto head = run({phrase("小姨"), mapped("小翼", "emoji_custom_head"), phrase("效益"), phrase("校医"), phrase("小翼")}, 0);
    CHECK(head.size() > 1 && head[0].text != "小翼" && head[1].text == "小翼");
    int n = 0;
    for (auto & c : head) n += c.text == "小翼";
    CHECK_EQ(n, 1);

    // 词键（效益→📈）：跟着“效益”走，不管它被排到哪
    auto word = run({phrase("小翼"), phrase("效益"), mapped("📈", "emoji_custom"), phrase("校医"), phrase("小姨")});
    size_t at = 0;
    for (size_t i = 0; i < word.size(); i++) if (word[i].text == "效益") at = i;
    CHECK(at + 1 < word.size() && word[at + 1].text == "📈");

    // 映射的词已经被排到首位：不再插第二份
    auto top = run({phrase("校医"), mapped("校医", "emoji_custom_head"), phrase("小姨")});
    n = 0;
    for (auto & c : top) n += c.text == "校医";
    CHECK_EQ(n, 1);
}

namespace {

Cand sentence(const std::string & text) {
    Cand c = phrase(text);
    c.type = "sentence";
    return c;
}

std::vector<Cand> run_sentences(const char * keep) {
    t::FakeHost host;
    host.ud = "/nonexistent/suzu-sentence-keep";
    host.cfg.v["translator/dictionary"] = "suzu";
    if (keep) host.cfg.v["llm_rerank/sentence_keep"] = keep;
    host.sid = "sentence_keep";
    host.in = "xiaoyi";
    shared().filter_cache.reset();
    shared().cand_cap.reset();
    RerankFilter::reset_configs();
    auto st = std::make_unique<SessionState>();
    std::vector<Cand> cands = {sentence("小意"), phrase("校医"), sentence("小依"), sentence("晓意"), phrase("效益")};
    for (size_t i = 0; i < cands.size(); i++) cands[i].src = static_cast<int>(i);
    RerankFilter filter(host, *st, nullptr);
    size_t k = 0;
    auto out = filter.begin([&]() -> std::optional<Cand> {
        if (k >= cands.size()) return std::nullopt;
        return cands[k++];
    });
    return out;
}

size_t count_type(const std::vector<Cand> & v, const char * type) {
    size_t n = 0;
    for (const auto & c : v) n += c.type == type;
    return n;
}

}  // namespace

TCASE("整句候选上限：不分字数只留前几条，0 为不限，词语不受影响") {
    auto one = run_sentences("1");
    CHECK_EQ(count_type(one, "sentence"), static_cast<size_t>(1));
    CHECK_EQ(count_type(one, "phrase"), static_cast<size_t>(2));
    auto two = run_sentences("2");
    CHECK_EQ(count_type(two, "sentence"), static_cast<size_t>(2));
    auto all = run_sentences("0");
    CHECK_EQ(count_type(all, "sentence"), static_cast<size_t>(3));
    CHECK_EQ(count_type(run_sentences(nullptr), "sentence"), static_cast<size_t>(2));
}

namespace {

// 不依赖 Rime 的核心给的候选都有基础分；模型的混输结果为 best
std::string latin_top(const std::string & input, const std::vector<std::string> & native, const std::string & best) {
    t::FakeHost host;
    host.ud = "/nonexistent/suzu-latin";
    host.cfg.v["translator/dictionary"] = "suzu";
    host.cfg.v["llm_rerank/mixed_mode"] = "2";
    host.sid = "latin_rerank";
    host.in = input;
    host.opts["ai_rerank"] = true;
    t::FakeBackend ai;
    ai.score_of = [](const std::string &) -> std::optional<double> { return -40; };
    MixedOutcome m;
    m.ok = true;
    m.paths = {{best, -8}};
    m.plain = -30;                            // 混输比纯中文高出很多，旧规则会直接放首位
    ai.mix = m;
    shared().filter_cache.reset();
    shared().cand_cap.reset();
    auto st = std::make_unique<SessionState>();
    st->history = {"昨天就让他们把"};
    RerankFilter filter(host, *st, &ai);
    size_t k = 0;
    const auto out = filter.begin([&]() -> std::optional<Cand> {
        if (k >= native.size()) return std::nullopt;
        Cand c = phrase(native[k]);
        c.end = input.size();
        c.src = static_cast<int>(k++);
        c.type = "sentence";
        c.base = BaseScore{-10.0 - static_cast<double>(k), 0};
        return c;
    });
    std::string s;
    for (size_t i = 0; i < out.size() && i < 2; i++) s += (i ? "," : "") + out[i].text;
    return s;
}

}  // namespace

TCASE("latin_rerank") {
    // 哪一段是英文听词图的，两边的汉字听模型的
    CHECK_EQ(latin_top("woyongReader", {"我用 Reader", "我拥 Reader"}, "我涌Reader"), std::string("我涌 Reader,我用 Reader"));
    CHECK_EQ(latin_top("woyongReader", {"我用 Reader", "我用 Read 而"}, "我用Read而"), std::string("我用 Reader,我用 Read 而"));
    CHECK_EQ(latin_top("woyongreader", {"我用 reader", "我拥热啊的二"}, "我涌reader"), std::string("我涌 reader,我用 reader"));
    // 词图没有把英文排在最前：照旧由模型的分差决定
    CHECK_EQ(latin_top("woyongreader", {"我用热", "我拥热"}, "我用reader").substr(0, 13), std::string("我用 reader"));
}
