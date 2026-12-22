// AI 重排保留置顶候选：pin_cand_filter 提到最前的词不被模型分挪走
#include "test_util.h"

#include <map>
#include <memory>

#include "fakes.h"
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
    CHECK_EQ(texts(run({phrase("小翼", true), phrase("小姨"), phrase("效益"), low("校医"), phrase("小艺")})).substr(0, 24), std::string("小翼,小姨,效益,"));

    // 全部是置顶词
    auto all = run({phrase("小翼", true), phrase("效益", true)});
    CHECK_EQ(texts(all), std::string("小翼,效益"));
}

Cand mapped(const std::string & text, const std::string & type) {
    Cand c = phrase(text);
    c.type = type;
    return c;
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
