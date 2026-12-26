// 用小词典参考引擎跑全部场景，证明场景之间不矛盾；再逐个注入故障，证明每种故障都有场景能抓到。
// 参考引擎只为测试存在：不链接 Rime 与推理核心，不处理模糊音、简拼等，不是产品实现。
#include "contract/contract.h"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <map>

using namespace suzu::contract;

namespace {

enum class Fault {
    None, RepeatCommit, StaleClick, LateReorder, LateOldQuery, LearnOnPick, LearnTwice, LearnRejected, KeepPrefix,
    SharedPrefix, WrongSpan, Resurrect, KeepKeys, NoUndo, UndoLastOnly,
};
struct FaultName { Fault f; const char * name; };
constexpr FaultName kFaults[] = {
    {Fault::RepeatCommit, "重取快照时重复上屏"},     {Fault::StaleClick, "按下标接受旧页点击"},
    {Fault::LateReorder, "迟到结果重排已显示的页"}, {Fault::LateOldQuery, "旧查询的结果并入当前组合"},
    {Fault::LearnOnPick, "选中即学习"},             {Fault::LearnTwice, "重复回执重复学习"},
    {Fault::LearnRejected, "宿主拒绝仍学习"},       {Fault::KeepPrefix, "取消后残留已选段"},
    {Fault::SharedPrefix, "已选段跨会话共享"},      {Fault::WrongSpan, "按字数反算消耗的编码"},
    {Fault::Resurrect, "删除的词重启后复活"},       {Fault::KeepKeys, "上屏后残留按键记录"},
    {Fault::NoUndo, "立刻退格不撤回学习"},          {Fault::UndoLastOnly, "连删几个词只撤回最后一个"},
};

struct Cand { std::string text, code; size_t end = 0; bool tool = false; };

class ReferenceEngine final : public Engine {
public:
    ReferenceEngine(const std::vector<Word> & words, Fault fault) : dict_(words), fault_(fault) {}

    View press(int s, int key, int mods) override {
        S & x = at(s);
        if (key == kKeyShift) {
            if (!(mods & kRelease) || x.raw.empty()) return view(x, false);
            View v = commit(x, segs(x), picked_text(x) + x.keys, {});
            v.handled = false;
            x.ascii = true;
            return v;
        }
        if (x.ascii) return view(x, false);
        if ((key >= 'a' && key <= 'z') || (key == '\'' && !x.raw.empty())) {
            const bool tail = x.caret == x.raw.size();
            x.raw.insert(x.raw.begin() + static_cast<std::ptrdiff_t>(x.caret++), static_cast<char>(key));
            if (tail) x.keys.push_back(static_cast<char>(key)); else x.keys = x.raw;
            x.can_reopen = false;
            query(x);
            return view(x, true);
        }
        if (x.raw.empty()) {
            if (key == kKeyBackspace) erase_one(x); else x.tail.clear();
            return view(x, false);
        }
        if (key == kKeyEsc) { clear(x); return view(x, true); }
        if (key == kKeyEnter) return commit(x, segs(x), picked_text(x) + x.raw.substr(start(x)), {});
        if (key == kKeyBackspace) {
            if (x.can_reopen && !segs(x).empty()) segs(x).pop_back();
            else if (x.caret > start(x)) { x.raw.erase(--x.caret, 1); x.keys = x.raw; }
            x.can_reopen = !segs(x).empty();
            query(x);
            return view(x, true);
        }
        if (key == kKeyDelete && x.caret < x.raw.size()) { x.raw.erase(x.caret, 1); x.keys = x.raw; query(x); return view(x, true); }
        if (key == kKeyHome || key == kKeyEnd || key == kKeyLeft || key == kKeyRight) {
            const size_t from = start(x), end = x.raw.size();
            if (key == kKeyHome) x.caret = from;
            else if (key == kKeyEnd) x.caret = end;
            else if (!(mods & kShift)) x.caret = key == kKeyLeft ? std::max(from, x.caret - (x.caret > 0)) : std::min(end, x.caret + 1);
            else x.caret = syllable(x, key == kKeyLeft);
            query(x);
            return view(x, true);
        }
        if (key == kKeyPageDown || key == kKeyPageUp) {
            if (key == kKeyPageDown && (x.page + 1) * kPage < x.cands.size()) x.page++;
            if (key == kKeyPageUp && x.page > 0) x.page--;
            x.token = ++next_token_;
            return view(x, true);
        }
        if (key == kKeySpace) return pick(x, 0);
        if (key >= '1' && key <= '9') return pick(x, static_cast<size_t>(key - '1'));
        return view(x, false);
    }
    View select(int s, uint64_t token, int index) override {
        S & x = at(s);
        if (token != x.token && fault_ != Fault::StaleClick) return view(x, false);
        return pick(x, static_cast<size_t>(index));
    }
    View forget(int s, uint64_t token, int index) override {
        S & x = at(s);
        const size_t i = x.page * kPage + static_cast<size_t>(index);
        if (token != x.token || i >= x.cands.size()) return view(x, false);
        count_[{x.cands[i].text, x.cands[i].code}] = -1;
        query(x);
        return view(x, true);
    }
    View blur(int s) override {
        S & x = at(s);
        x.tail.clear();
        if (x.raw.empty()) return view(x, false);
        View v = commit(x, segs(x), picked_text(x) + x.raw.substr(start(x)), {});
        x.tail.clear();
        return v;
    }
    View peek(int s) override {
        S & x = at(s);
        View v = view(x, false);
        if (fault_ == Fault::RepeatCommit) v.commit = x.last_text;
        return v;
    }
    void receipt(int s, uint64_t id, bool ok) override {
        auto & tail = at(s).tail;
        if (!ok) tail.erase(std::remove_if(tail.begin(), tail.end(), [&](const Tail & t) { return t.id == id; }), tail.end());
        auto it = log_.find(id);
        if (it == log_.end() || it->second.word.first.empty()) return;
        if (!ok && fault_ != Fault::LearnRejected) return;
        if (it->second.learned && fault_ != Fault::LearnTwice) return;
        int & c = count_[it->second.word];
        c = std::max(c, 0) + 1;
        it->second.learned++;
    }
    View late_result(int s, const std::string & input, const std::string & text) override {
        S & x = at(s);
        const bool current = x.raw == input;
        if ((current && fault_ == Fault::LateReorder) || (!current && fault_ == Fault::LateOldQuery))
            x.cands.insert(x.cands.begin(), Cand{text, input, x.raw.size(), false});
        return view(x, false);
    }
    int learned(const std::string & text) override {
        int n = 0;
        for (const auto & [k, c] : count_) if (k.first == text) n += std::max(c, 0);
        return n;
    }
    bool restore(const std::string & text, const std::string & code) override {
        auto it = count_.find({text, code});
        if (it == count_.end() || it->second >= 0) return false;
        it->second = 1;
        return true;
    }
    void restart() override {
        sessions_.clear();
        log_.clear();
        if (fault_ == Fault::Resurrect) for (auto & kv : count_) kv.second = std::max(kv.second, 1);
    }

private:
    static constexpr size_t kPage = 5;
    using Key = std::pair<std::string, std::string>;   // 词、编码
    struct Tail { uint64_t id; int left; };            // 光标前的一次上屏，还剩几个字
    struct S {
        std::string raw, keys;     // 编码；短按 Shift 时上屏的按键
        std::vector<Cand> picked;
        std::vector<Cand> cands;
        size_t page = 0, caret = 0;
        uint64_t token = 0;
        std::string last_text;
        std::vector<Tail> tail;
        bool can_reopen = false, ascii = false;
    };
    struct Commit { Key word; int learned = 0; };

    S & at(int s) { return sessions_[s]; }
    std::vector<Cand> & segs(S & x) { return fault_ == Fault::SharedPrefix ? shared_ : x.picked; }
    size_t start(S & x) { return segs(x).empty() ? 0 : std::min(segs(x).back().end, x.raw.size()); }
    std::string picked_text(S & x) {
        std::string t;
        for (const auto & c : segs(x)) t += c.text;
        return t;
    }
    void clear(S & x) {
        x.raw.clear();
        x.keys.clear();
        x.caret = 0;
        if (fault_ == Fault::KeepPrefix) { for (auto & c : x.picked) c.end = 0; } else segs(x).clear();
        x.cands.clear();
        x.page = 0;
        x.can_reopen = false;
        x.token = ++next_token_;
    }

    // 宿主里删掉光标前一个字：它所在的那次上屏不算数。不管时限，场景里没有等待后再删的
    void erase_one(S & x) {
        if (x.tail.empty()) return;
        Commit & c = log_[x.tail.back().id];
        if (c.learned && fault_ != Fault::NoUndo) { count_[c.word]--; c.learned = 0; }
        if (--x.tail.back().left <= 0) x.tail.pop_back();
        if (fault_ == Fault::UndoLastOnly) x.tail.clear();
    }

    // 编码 code 从 pos 起能否对上，返回结束位置，对不上返回 0
    static size_t match(const std::string & raw, size_t pos, const std::string & code) {
        for (char c : code) {
            if (c == ' ') { while (pos < raw.size() && raw[pos] == '\'') pos++; continue; }
            if (pos >= raw.size() || raw[pos] != c) return 0;
            pos++;
        }
        return pos;
    }

    // 按音节移动：断点取整段编码最少词数的切分，到头绕回
    size_t syllable(S & x, bool left) {
        const size_t from = start(x), end = x.raw.size();
        std::map<size_t, size_t> back;       // 断点 → 前一个断点
        std::vector<size_t> todo{from};
        for (size_t i = 0; i < todo.size(); i++)
            for (const auto & w : dict_) {
                if (w.tool || w.code.find(' ') != std::string::npos) continue;
                const size_t e = match(x.raw, todo[i], w.code);
                if (e && back.emplace(e, todo[i]).second) todo.push_back(e);
            }
        std::vector<size_t> stops{end};
        while (back.count(stops.back()) && stops.back() > from) stops.push_back(back[stops.back()]);
        std::reverse(stops.begin(), stops.end());   // 含两端
        if (left) {
            size_t to = end;
            if (x.caret > from) for (size_t p : stops) if (p < x.caret) to = p;
            return to;
        }
        const size_t at = x.caret == end ? from : x.caret;
        for (size_t p : stops) if (p > at) return p;
        return end;
    }

    void query(S & x) {
        const std::string all = x.raw;
        x.raw.resize(x.caret);               // 只查光标之前的编码
        search(x);
        x.raw = all;
    }
    void search(S & x) {
        x.cands.clear();
        x.page = 0;
        x.token = ++next_token_;
        const size_t from = start(x);
        struct Hit { Cand c; int score; };
        std::map<size_t, std::vector<Hit>> hits;
        auto add = [&](const std::string & text, const std::string & code, int score, bool tool) {
            for (size_t p = from; p < x.raw.size(); p++)
                if (const size_t e = match(x.raw, p, code)) hits[p].push_back({{text, code, e, tool}, score});
        };
        for (const auto & w : dict_) {
            if (w.tool) {
                if (from == 0 && match(x.raw, 0, w.code) == x.raw.size()) x.cands.push_back({"<" + w.code + ">", w.code, x.raw.size(), true});
            } else {
                add(w.text, w.code, w.weight, false);
            }
        }
        for (const auto & [k, c] : count_) {
            const bool in_dict = std::any_of(dict_.begin(), dict_.end(), [&](const Word & w) { return w.text == k.first && w.code == k.second; });
            if (c > 0 && !in_dict) add(k.first, k.second, 1000, false);
        }
        // 整句：到每个位置词数最少、分数最高的一条
        struct Best { int words = 1 << 20, score = 0; std::string text, code; };
        std::vector<Best> best(x.raw.size() + 1);
        best[from].words = 0;
        for (size_t p = from; p < x.raw.size(); p++) {
            if (best[p].words >= (1 << 20)) continue;
            for (const auto & h : hits[p]) {
                Best n{best[p].words + 1, best[p].score + h.score, best[p].text + h.c.text,
                       best[p].code + (best[p].code.empty() ? "" : " ") + h.c.code};
                Best & o = best[h.c.end];
                if (n.words < o.words || (n.words == o.words && n.score > o.score)) o = std::move(n);
            }
        }
        if (best.back().words > 1 && best.back().words < (1 << 20))
            x.cands.push_back({best.back().text, best.back().code, x.raw.size(), false});
        auto & first = hits[from];
        std::stable_sort(first.begin(), first.end(), [](const Hit & a, const Hit & b) {
            return a.c.end != b.c.end ? a.c.end > b.c.end : a.score > b.score;
        });
        for (auto & h : first) x.cands.push_back(std::move(h.c));
    }

    View pick(S & x, size_t index) {
        const size_t i = x.page * kPage + index;
        if (i >= x.cands.size()) return view(x, false);
        Cand c = x.cands[i];
        if (fault_ == Fault::WrongSpan && c.end < x.raw.size()) c.end = std::min(x.raw.size(), start(x) + c.text.size());
        if (fault_ == Fault::LearnOnPick) count_[{c.text, c.code}]++;
        segs(x).push_back(c);
        if (c.end >= x.caret) x.caret = x.raw.size();
        if (c.end < x.raw.size()) {
            x.can_reopen = true;
            query(x);
            return view(x, true);
        }
        std::string code;
        bool tool = false;
        for (const auto & p : segs(x)) { code += (code.empty() ? "" : " ") + p.code; tool |= p.tool; }
        const std::string text = picked_text(x);
        return commit(x, segs(x), text, tool ? Key{} : Key{text, code});
    }

    View commit(S & x, std::vector<Cand> &, const std::string & text, Key word) {
        const std::string keys = x.keys;
        clear(x);
        if (fault_ == Fault::KeepKeys) x.keys = keys;
        const uint64_t id = ++next_commit_;
        x.last_text = text;
        x.tail.push_back({id, static_cast<int>(std::count_if(text.begin(), text.end(), [](char b) { return (b & 0xC0) != 0x80; }))});
        log_[id] = {std::move(word), 0};
        View v = view(x, true);
        v.commit = text;
        v.commit_id = id;
        return v;
    }

    View view(S & x, bool handled) {
        View v;
        v.handled = handled;
        v.page_token = x.token;
        v.composition = picked_text(x) + x.raw.substr(start(x));
        for (size_t i = x.page * kPage; i < x.cands.size() && i < (x.page + 1) * kPage; i++) v.cands.push_back(x.cands[i].text);
        return v;
    }

    std::vector<Word> dict_;
    Fault fault_;
    std::map<int, S> sessions_;
    std::vector<Cand> shared_;
    std::map<Key, int> count_;            // 负数为已删除
    std::map<uint64_t, Commit> log_;
    uint64_t next_token_ = 0, next_commit_ = 0;
};

}  // namespace

int main(int argc, char ** argv) {
    if (argc < 2) { std::fprintf(stderr, "用法：%s <scenarios.txt>\n", argv[0]); return 2; }
    Suite suite;
    std::string err;
    if (!load_suite(argv[1], &suite, &err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 2; }
    int failures = 0;
    for (const auto & s : suite.scenarios) {
        ReferenceEngine e(suite.words, Fault::None);
        const std::string why = run_scenario(s, e);
        if (!why.empty()) { std::fprintf(stderr, "[失败] %s：%s\n", s.name.c_str(), why.c_str()); failures++; }
    }
    for (const auto & f : kFaults) {
        std::string caught;
        for (const auto & s : suite.scenarios) {
            ReferenceEngine e(suite.words, f.f);
            if (!run_scenario(s, e).empty()) caught += (caught.empty() ? "" : "、") + s.name;
        }
        if (caught.empty()) { std::fprintf(stderr, "[漏检] %s\n", f.name); failures++; }
        else std::printf("[抓到] %s ← %s\n", f.name, caught.c_str());
    }
    std::printf("%zu 个场景，%zu 种注入故障，%d 项失败\n", suite.scenarios.size(), std::size(kFaults), failures);
    return failures ? 1 : 0;
}
