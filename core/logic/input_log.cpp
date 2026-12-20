#include "logic/input_log.h"

#include <algorithm>
#include <cstdio>

#include "logic/clock.h"
#include "logic/files.h"
#include "logic/utf8.h"

namespace suzu::logic {

namespace {
bool is_nav(const std::string & r) {
    return r == "Left" || r == "Right" || r == "Up" || r == "Down" || r == "Home" || r == "End" || r == "Page_Up" ||
           r == "Page_Down" || r == "Tab";
}
bool harmless_mod(const std::string & r) {
    return r == "Control+c" || r == "Super+c" || r == "Control+C" || r == "Super+C";
}
// 返回 "del"、"cut"（why 给出原因）或空串
std::string classify(const std::string & repr, std::string & why) {
    if (repr == "BackSpace") return "del";
    if (repr == "Delete") { why = "delete"; return "cut"; }
    if (repr == "Return" || repr == "KP_Enter") { why = "enter"; return "cut"; }
    if (is_nav(repr)) { why = "nav"; return "cut"; }
    // ^(%a+)%+(.+)$
    size_t i = 0;
    while (i < repr.size() && ((repr[i] >= 'a' && repr[i] <= 'z') || (repr[i] >= 'A' && repr[i] <= 'Z'))) i++;
    if (i > 0 && i + 1 < repr.size() && repr[i] == '+') {
        const std::string mod = repr.substr(0, i), rest = repr.substr(i + 1);
        if (mod == "Control" || mod == "Super" || mod == "Alt" || mod == "Shift") {
            if (is_nav(rest) || rest == "Return") { why = "nav"; return "cut"; }
            if (mod != "Shift" && !harmless_mod(repr)) { why = "mod"; return "cut"; }
        }
    }
    return "";
}

void prune(const std::string & index_path, int days) {
    std::vector<std::string> lines, keep;
    if (!read_lines(index_path, lines)) return;
    const int64_t now = now_sec();
    for (const auto & line : lines) {
        size_t i = 0;
        while (i < line.size() && line[i] >= '0' && line[i] <= '9') i++;
        if (i == 0 || i + 1 >= line.size() || line[i] != '\t') continue;
        const int64_t ts = std::strtoll(line.substr(0, i).c_str(), nullptr, 10);
        const std::string name = line.substr(i + 1);
        if (now - ts > static_cast<int64_t>(days) * 86400) {
            std::remove(name.c_str());
            std::remove((name + ".gz").c_str());
        } else {
            keep.push_back(line);
        }
    }
    std::FILE * f = std::fopen(index_path.c_str(), "wb");
    if (!f) return;
    std::string text;
    for (size_t k = 0; k < keep.size(); k++) text += keep[k] + "\n";
    std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
}
}  // namespace

bool InputLog::alnum_only(const std::string & s, bool & ok) {
    ok = utf8_len(s) >= 0;
    if (!ok) return false;
    if (has_han_wide(s)) return false;
    for (char c : s)
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) return true;
    for (size_t i = 0; i + 2 < s.size(); i++) {
        const auto a = static_cast<unsigned char>(s[i]), b = static_cast<unsigned char>(s[i + 1]),
                   c = static_cast<unsigned char>(s[i + 2]);
        if (a == 0xEF && b == 0xBC && ((c >= 0x90 && c <= 0x99) || (c >= 0xA1 && c <= 0xBA))) return true;
        if (a == 0xEF && b == 0xBD && c >= 0x81 && c <= 0x9A) return true;
    }
    return false;
}

std::unique_ptr<InputLog> InputLog::attach(const std::string & ud, int days, const std::vector<CommitRecord> & history,
                                           bool no_log) {
    if (ud.empty() || !file_exists(ud + "/input_log.enabled")) return nullptr;
    auto st = std::unique_ptr<InputLog>(new InputLog());
    st->path_ = ud + "/input_log.jsonl";
    st->index_ = ud + "/input_log.parts";
    char buf[48];
    std::snprintf(buf, sizeof buf, "%llx%04x", static_cast<unsigned long long>(now_sec()), random_u16());
    st->sid_ = buf;
    prune(st->index_, days);
    st->flush_commits(history, true, no_log);
    JValue ev = JValue::object();
    ev.set("k", JValue::str("start"));
    st->write(std::move(ev), no_log);
    return st;
}

void InputLog::write(JValue ev, bool no_log) {
    // 密码框、数字框等：运行时选项 ai_no_log 为真时不记任何事件
    if (no_log) return;
    q_++;
    ev.set("v", JValue::integer(1));
    ev.set("t", JValue::integer(now_sec()));
    ev.set("q", JValue::integer(q_));
    ev.set("s", JValue::str(sid_));
    long long size = -1;
    if (!append_text(path_, ev.encode() + "\n", &size)) return;
    if (size > 2 * 1024 * 1024) {
        const std::string rot = archive_rotate(path_);
        if (!rot.empty()) append_text(index_, std::to_string(now_sec()) + "\t" + rot + "\n");
    }
}

// commit_history 有长度上限（满了以后长度不变），所以按“上次快照的末尾与这次的开头重叠多少”找出新增部分
void InputLog::flush_commits(const std::vector<CommitRecord> & cur, bool quiet, bool no_log) {
    const auto & prev = snap_;
    size_t overlap = 0;
    for (size_t len = std::min(prev.size(), cur.size()); len >= 1; len--) {
        bool match = true;
        for (size_t j = 0; j < len; j++) {
            const auto & a = prev[prev.size() - len + j];
            const auto & b = cur[j];
            if (a.text != b.text || a.type != b.type) { match = false; break; }
        }
        if (match) { overlap = len; break; }
    }
    for (size_t i = quiet ? cur.size() : overlap; i < cur.size(); i++) {
        const std::string & text = cur[i].text;
        bool ok;
        const bool alnum = alnum_only(text, ok);
        if (text.empty()) {
            // 空上屏：忽略
        } else if (!ok || alnum) {
            if (!ascii_) {
                ascii_ = true;
                JValue ev = JValue::object();
                ev.set("k", JValue::str("cut"));
                ev.set("why", JValue::str("ascii"));
                write(std::move(ev), no_log);
            }
        } else {
            ascii_ = false;
            JValue ev = JValue::object();
            ev.set("k", JValue::str("cmt"));
            ev.set("w", JValue::str(text));
            ev.set("ty", JValue::str(cur[i].type));
            write(std::move(ev), no_log);
        }
    }
    snap_ = cur;
}

void InputLog::on_select(const std::vector<CommitRecord> & history, const std::optional<Selection> & s, bool ai_on,
                         bool no_log) {
    flush_commits(history, false, no_log);
    if (!s || !has_han_wide(s->text)) return;
    JValue ev = JValue::object();
    ev.set("k", JValue::str("sel"));
    ev.set("in", JValue::str(s->input));
    ev.set("w", JValue::str(s->text));
    ev.set("ty", JValue::str(s->type));
    ev.set("i", JValue::integer(s->sel));
    ev.set("ai", JValue::integer(ai_on ? 1 : 0));
    if (s->info) {
        ev.set("top", JValue::str(s->info->ft));
        ev.set("orig", JValue::str(s->info->of));
        if (s->info->rp && s->info->has_nat) ev.set("c", *s->info->rp);
    }
    if (s->filled) ev.set("late", JValue::integer(1));
    write(std::move(ev), no_log);
}

void InputLog::on_commit(const std::vector<CommitRecord> & history, bool no_log) {
    flush_commits(history, false, no_log);
}

void InputLog::note_reset(bool no_log, const SessionState & st) {
    JValue ev = JValue::object();
    ev.set("k", JValue::str("cut"));
    ev.set("why", JValue::str("click"));
    // 诊断（ime-230）：hl 清空前会话历史的字数，tr 历史可信度，fc 排序缓存是否有内容，pp 个人词对是否有前一个词。
    // 四项都为 0 说明这次清空本来就是空操作
    int hl = 0;
    for (const auto & h : st.history) hl += std::max(0, utf8_len(h));
    ev.set("hl", JValue::integer(hl));
    ev.set("tr", JValue::integer(static_cast<int>(st.hist_trust)));
    ev.set("fc", JValue::integer(shared().filter_cache ? 1 : 0));
    ev.set("pp", JValue::integer(shared().pairs.prev() ? 1 : 0));
    write(std::move(ev), no_log);
}

void InputLog::on_key(const std::vector<CommitRecord> & history, const std::string & input, const std::string & repr,
                      bool ascii_mode, bool no_log) {
    flush_commits(history, false, no_log);
    if (!input.empty()) return;   // 有未上屏的拼音：按键作用于拼音
    std::string why;
    const std::string kind = classify(repr, why);
    if (kind == "del") {
        JValue ev = JValue::object();
        ev.set("k", JValue::str("del"));
        write(std::move(ev), no_log);
    } else if (kind == "cut") {
        JValue ev = JValue::object();
        ev.set("k", JValue::str("cut"));
        ev.set("why", JValue::str(why));
        write(std::move(ev), no_log);
    } else if (!ascii_ && ascii_mode && (repr.size() == 1 || repr == "space")) {
        ascii_ = true;   // 英文模式下直接输入的字母不经过 Rime 上屏：记一次失步
        JValue ev = JValue::object();
        ev.set("k", JValue::str("cut"));
        ev.set("why", JValue::str("ascii"));
        write(std::move(ev), no_log);
    }
}

}  // namespace suzu::logic
