// 组字之外的编辑对上文的影响：光标与选区已知时按退格截断会话历史，无法推算时作废，不复活旧历史
#include "test_util.h"

#include "fakes.h"
#include "logic/clock.h"
#include "logic/context_text.h"
#include "logic/rerank_filter.h"
#include "logic/rerank_processor.h"

using namespace suzu::logic;

namespace {
const KeyInfo kBack{"BackSpace", false, false, false, 0xff08};
const KeyInfo kDel{"Delete", false, false, false, 0xffff};

struct Rig {
    t::FakeBackend ai;
    t::FakeHost host;
    SessionState st;
    RerankProcessor p{host, st, &ai};
    AppContext a{host, st, &ai};
    explicit Rig(const char * name, bool app_ctx = false) {
        host.ud = t::fresh_dir(name).string();
        host.opts["ai_rerank"] = true;
        RerankProcessor::reset_globals();
        shared().pairs.reset_all();
        host.on_option = [this](const std::string & n) {
            p.on_option(n);
            if (st.app_ctx) a.on_option(n);
        };
        p.init();
        if (app_ctx) a.init();
    }
    // 选词上屏：Rime 记上屏记录，再通知处理器
    void commit(const std::string & w) {
        host.history.push_back({w, "phrase"});
        p.on_commit();
    }
    // 空闲时按键。处理器拒绝的键由 Rime 记进上屏记录，退格会清空记录（librime 的 CommitHistory）
    KeyResult key(const KeyInfo & k) {
        host.in = "";
        const KeyResult r = p.process_key(k);
        if (r == KeyResult::Rejected && k.repr == "BackSpace") host.history.clear();
        return r;
    }
    void type(const std::string & code) {
        host.in = code;
        p.process_key({code.substr(0, 1), false, false, false, static_cast<int>(code[0])});
    }
    std::string ctx() { return session_context(host, st, &ai); }
};
}  // namespace

TCASE("drop_last_char") {
    CHECK_EQ(drop_last_char("今天").value_or("?"), std::string("今"));
    CHECK_EQ(drop_last_char("a").value_or("?"), std::string(""));
    CHECK_EQ(drop_last_char("").value_or("?"), std::string(""));
    CHECK(!drop_last_char("好\xE2\x9D\xA4\xEF\xB8\x8F"));   // ❤️：带变体选择符
    CHECK(!drop_last_char("\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBB"));   // 👍🏻：肤色修饰
    CHECK(!drop_last_char("e\xCC\x81"));   // e + 组合尖音符
    CHECK(!drop_last_char("\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x92\xBB"));   // 👨‍💻：零宽连接符
    CHECK(!drop_last_char("\xFF"));
    CHECK(edit_key_kind("BackSpace") == EditKey::Backspace);
    CHECK(edit_key_kind("Lock+BackSpace") == EditKey::Backspace);
    CHECK(edit_key_kind("Delete") == EditKey::Delete);
    CHECK(edit_key_kind("Control+BackSpace") == EditKey::Other);
    CHECK(edit_key_kind("Alt+BackSpace") == EditKey::Other);
    CHECK(edit_key_kind("Shift+Delete") == EditKey::Other);
    CHECK(edit_key_kind("Left") == EditKey::Other);
    CHECK(edit_key_kind("a") == EditKey::None);
}

TCASE("backspace_consecutive") {
    Rig r("bs_consec");
    r.commit("今天");
    r.commit("天气");
    CHECK(r.key(kBack) == KeyResult::Rejected);
    CHECK_EQ(r.ctx(), std::string("今天天"));
    CHECK(r.st.hist_trust == CtxTrust::Estimated);
    CHECK(r.ai.prepared.back() == "今天天");
    CHECK(r.key(kBack) == KeyResult::Rejected);
    CHECK(r.key(kBack) == KeyResult::Rejected);
    CHECK_EQ(r.ctx(), std::string("今"));
    // 删光本会话的文字后继续退格：删的是宿主原有文字，会话历史保持为空，不会冒出旧词
    CHECK(r.key(kBack) == KeyResult::Rejected);
    CHECK(r.key(kBack) == KeyResult::Rejected);
    CHECK_EQ(r.ctx(), std::string(""));
    CHECK(r.st.hist_trust == CtxTrust::Empty);
    r.type("h");
    CHECK_EQ(r.ctx(), std::string(""));
}

TCASE("backspace_then_retype") {
    Rig r("bs_retype");
    r.commit("今天");
    r.commit("天器");
    r.key(kBack);
    CHECK_EQ(r.ctx(), std::string("今天天"));
    r.type("q");          // Rime 的上屏记录已被退格清空，残留文字仍在
    CHECK_EQ(r.ctx(), std::string("今天天"));
    r.commit("气");
    r.type("h");
    CHECK_EQ(r.ctx(), std::string("今天天气"));
    CHECK(r.st.hist_trust == CtxTrust::Estimated);
    // 再退格：残留文字与新上屏一起截断，不重复拼接
    r.key(kBack);
    CHECK_EQ(r.ctx(), std::string("今天天"));
    r.type("qi");
    r.commit("气");
    r.commit("很好");
    r.type("a");
    CHECK_EQ(r.ctx(), std::string("今天天气很好"));
    CHECK(r.st.history.size() == 3u && r.st.hist_carried == 1u);
}

TCASE("commit_then_immediate_input") {
    Rig r("bs_commit_input");
    r.commit("你好");
    r.type("w");
    CHECK_EQ(r.ctx(), std::string("你好"));
    CHECK(r.st.hist_trust == CtxTrust::Valid);
    // 上屏后立刻退格：先并入刚上屏的词再截断
    r.commit("世界");
    CHECK(r.key(kBack) == KeyResult::Rejected);
    CHECK_EQ(r.ctx(), std::string("你好世"));
}

TCASE("selection_and_unknown_edits") {
    // 选区非空或光标被移走（前端报告为无法推算的编辑）：作废，之后的退格也不推算，旧词不复活
    Rig r("bs_selection");
    r.commit("今天");
    r.commit("天气");
    r.p.host_edit(EditKey::Other);
    CHECK_EQ(r.ctx(), std::string(""));
    CHECK(r.st.hist_trust == CtxTrust::Dirty);
    CHECK(!r.st.caret_known);
    r.key(kBack);
    r.type("h");
    CHECK_EQ(r.ctx(), std::string(""));
    r.commit("很好");
    r.type("w");
    CHECK_EQ(r.ctx(), std::string("很好"));
    CHECK(r.st.hist_trust == CtxTrust::Valid);

    // 带修饰键的删除、导航、回车都无法推算
    for (const char * k : {"Control+BackSpace", "Alt+BackSpace", "Super+BackSpace", "Shift+Delete", "Left", "Return"}) {
        r.commit("好的");
        r.type("a");
        CHECK(!r.ctx().empty());
        CHECK(r.key({k, false, false, false, 0}) == KeyResult::Rejected);
        CHECK_EQ(r.ctx(), std::string(""));
    }

    // 普通 Delete：光标已知、选区收拢时删的是光标后的字，光标前不变
    r.commit("明天");
    r.type("a");
    CHECK(r.key(kDel) == KeyResult::Rejected);
    CHECK_EQ(r.ctx(), std::string("明天"));
    // 光标未知时 Delete 作废
    r.p.host_edit(EditKey::Other);
    r.commit("后天");
    r.type("a");
    r.host.opts["ai_ctx_reset"] = true;
    r.p.on_option("ai_ctx_reset");
    CHECK(r.key(kDel) == KeyResult::Rejected);
    CHECK_EQ(r.ctx(), std::string(""));
}

TCASE("focus_switch") {
    Rig r("bs_focus", true);
    r.commit("今天");
    r.type("a");
    CHECK_EQ(r.ctx(), std::string("今天"));
    r.ai.fg = true;   // 切到别的应用
    r.host.in = "b";
    r.a.process_key({"b", false, false, false, 'b'});
    CHECK_EQ(r.ctx(), std::string(""));
    CHECK(!r.st.caret_known);
    r.key(kBack);
    CHECK_EQ(r.ctx(), std::string(""));
}

TCASE("stale_snapshot") {
    // 退格时先作废宿主快照，再推算会话历史、预热；预热不能拿编辑前的快照
    Rig r("bs_stale", true);
    r.ai.reset_clears = true;
    r.commit("今天");
    r.commit("天气");
    r.ai.host_ctx = "昨天的旧上文内容";
    CHECK_EQ(r.ctx(), std::string("昨天的旧上文内容"));
    r.ai.prepared.clear();
    r.key(kBack);
    CHECK(r.ai.resets >= 1);
    CHECK_EQ(r.ctx(), std::string("今天天"));
    CHECK(!r.ai.prepared.empty());
    for (const auto & c : r.ai.prepared) CHECK(c != "昨天的旧上文内容");
    // 快照与会话历史都作废时上文为空，不回退到旧内容
    r.p.host_edit(EditKey::Other);
    CHECK_EQ(r.ctx(), std::string(""));
}

TCASE("no_host_estimate_limit") {
    // 读不到宿主（终端等）：只靠会话历史推算，连续推算有上限
    Rig r("bs_nohost");
    r.commit("一二三四五六七八九十一二三四五六七八九十");
    for (int i = 0; i < 16; i++) r.key(kBack);
    CHECK_EQ(r.ctx(), std::string("一二三四"));
    r.key(kBack);
    CHECK_EQ(r.ctx(), std::string(""));
    CHECK(r.st.hist_trust == CtxTrust::Dirty);
    // 新上屏后重新计数
    r.commit("你好");
    r.key(kBack);
    CHECK_EQ(r.ctx(), std::string("你"));
    // 组合表情无法确定一次删多少：作废
    r.commit("\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBB");
    r.key(kBack);
    CHECK_EQ(r.ctx(), std::string(""));
    CHECK(r.st.hist_trust == CtxTrust::Dirty);
}

TCASE("host_edit_without_rime_clear") {
    // Windows：空闲退格不经过 Rime，由前端报告；Rime 的上屏记录不清空，之后只接新上屏
    Rig r("bs_hostedit");
    r.commit("今天");
    r.commit("天气");
    r.p.host_edit(EditKey::Backspace);
    CHECK_EQ(r.ctx(), std::string("今天天"));
    r.commit("晴");
    r.type("a");
    CHECK_EQ(r.ctx(), std::string("今天天晴"));
    r.host.in = "";
    // 连按退格由前端合成一条：截两个字，只预热一次
    const size_t prep = r.ai.prepared.size();
    r.p.host_edit(EditKey::Backspace, 2);
    CHECK_EQ(r.ctx(), std::string("今天"));
    CHECK(r.ai.prepared.size() == prep + 1);
    // 组字时报告的编辑无法推算
    r.host.in = "ni";
    r.p.host_edit(EditKey::Backspace);
    r.host.in = "";
    CHECK_EQ(r.ctx(), std::string(""));
}

TCASE("rime_log_cleared_unexpectedly") {
    // 有未截断的上屏词时 Rime 记录被清空：说明有没看到的编辑，整份作废
    Rig r("bs_cleared");
    r.commit("今天");
    r.type("a");
    r.host.history.clear();
    r.type("b");
    CHECK_EQ(r.ctx(), std::string(""));
    CHECK(r.st.hist_trust == CtxTrust::Dirty);
}

TCASE("pairs_prev_after_truncation") {
    // 截断后的残留文字不是一个完整的词，词对的前一个词作废；下一次上屏重新建立
    Rig r("bs_pairs");
    r.commit("明天");
    shared().pairs.record("明天", now_sec());
    CHECK(shared().pairs.prev().value_or("") == "明天");
    r.key(kBack);
    CHECK(!shared().pairs.prev());
    shared().pairs.record("见", now_sec());
    CHECK(shared().pairs.prev().value_or("") == "见");
    r.p.host_edit(EditKey::Backspace);
    CHECK(!shared().pairs.prev());
}

TCASE("ai_off_backspace") {
    // AI 关闭时不维护会话历史：之后的退格不推算
    Rig r("bs_aioff");
    r.commit("今天");
    r.type("a");
    r.host.opts["ai_rerank"] = false;
    r.key(kBack);
    r.host.opts["ai_rerank"] = true;
    r.key(kBack);
    CHECK_EQ(r.ctx(), std::string(""));
}
