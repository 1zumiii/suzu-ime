// 场景解析，以及带假时钟的假宿主：文档、上屏回执、绘制延迟都由它模拟。
#include "contract/contract.h"

#include <algorithm>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>

namespace suzu::contract {
namespace {

std::string trim(const std::string & s) {
    const size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

// 预编辑只比较内容：各引擎的音节分隔方式不同
std::string compact(const std::string & s) {
    std::string out;
    for (char c : s) if (c != ' ' && c != '\'') out.push_back(c);
    return out;
}

void pop_utf8(std::string & s) {
    while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back();
    if (!s.empty()) s.pop_back();
}

std::string join(const std::vector<std::string> & v) {
    std::string out;
    for (const auto & s : v) out += (out.empty() ? "" : " ") + s;
    return out;
}

// 一个宿主输入框。引擎发布的快照经过绘制延迟才显示，用户只能点到显示出来的那一页
struct Field {
    std::string doc;
    int commits = 0;
    bool reject = false;
    View shown;
    std::deque<std::pair<int, View>> frames;
    uint64_t last_commit = 0;
    std::vector<std::string> marked;
};

class Host {
public:
    explicit Host(Engine & e) : e_(e) {}

    std::string step(const std::string & cmd, const std::string & raw_arg) {
        const std::string arg = expand(raw_arg);
        Field & f = fields_[cur_];
        if (cmd == "use") { cur_ = std::stoi(arg); return ""; }
        if (cmd == "delay") { delay_ = std::stoi(arg); return ""; }
        if (cmd == "advance") { now_ += std::stoi(arg); paint(); return ""; }
        if (cmd == "host") { f.reject = arg == "reject"; return ""; }
        if (cmd == "type") { for (char c : arg) key(static_cast<unsigned char>(c), 0); return ""; }
        if (cmd == "key") return named_key(arg);
        if (cmd == "blur") { apply(e_.blur(cur_)); return ""; }
        if (cmd == "redraw") { apply(e_.peek(cur_)); return ""; }
        if (cmd == "receipt_again") { e_.receipt(cur_, f.last_commit, true); return ""; }
        if (cmd == "restart") { e_.restart(); for (auto & kv : fields_) { kv.second.frames.clear(); kv.second.shown = {}; } return ""; }
        if (cmd == "mark") { f.marked = f.shown.cands; return ""; }
        if (cmd == "late") {
            const size_t sp = arg.find(' ');
            apply(e_.late_result(cur_, arg.substr(0, sp), arg.substr(sp + 1)));
            return "";
        }
        if (cmd == "restore") {
            const size_t sp = arg.find(' ');
            return e_.restore(arg.substr(0, sp), arg.substr(sp + 1)) ? "" : "恢复失败";
        }
        if (cmd == "click" || cmd == "digit" || cmd == "forget") {
            const auto it = std::find(f.shown.cands.begin(), f.shown.cands.end(), arg);
            if (it == f.shown.cands.end()) return "显示的页里没有“" + arg + "”：" + join(f.shown.cands);
            const int i = static_cast<int>(it - f.shown.cands.begin());
            if (cmd == "digit") key('1' + i, 0);
            else if (cmd == "click") apply(e_.select(cur_, f.shown.page_token, i));
            else apply(e_.forget(cur_, f.shown.page_token, i));
            return "";
        }
        if (cmd == "click_first") {
            if (f.shown.cands.empty()) return "没有候选";
            var_ = f.shown.cands[0];
            apply(e_.select(cur_, f.shown.page_token, 0));
            return "";
        }
        if (cmd == "expect") return expect(arg, f);
        return "未知命令 " + cmd;
    }

private:
    // $ 代表最近一次 click_first 选中的文字
    std::string expand(std::string s) const {
        for (size_t p; (p = s.find('$')) != std::string::npos;) s.replace(p, 1, var_);
        return s;
    }

    void paint() {
        for (auto & kv : fields_) {
            Field & f = kv.second;
            while (!f.frames.empty() && f.frames.front().first <= now_) {
                f.shown = std::move(f.frames.front().second);
                f.frames.pop_front();
            }
        }
    }

    void apply(View v) {
        Field & f = fields_[cur_];
        if (!v.commit.empty()) {
            f.last_commit = v.commit_id;
            if (!f.reject) { f.doc += v.commit; f.commits++; }
            e_.receipt(cur_, v.commit_id, !f.reject);
            v.commit.clear();
        }
        f.frames.emplace_back(now_ + delay_, std::move(v));
        paint();
    }

    // 先执行上屏，再把引擎没有处理的键交给宿主，与三端前端的顺序一致
    void key(int k, int mods) {
        View v = e_.press(cur_, k, mods);
        const bool handled = v.handled;
        apply(std::move(v));
        if (handled || (mods & kRelease)) return;
        Field & f = fields_[cur_];
        if (k == kKeyBackspace) pop_utf8(f.doc);
        else if (k >= 0x20 && k < 0x7f) f.doc.push_back(static_cast<char>(k));
        else if (k == kKeyEnter) f.doc.push_back('\n');
    }

    std::string named_key(const std::string & n) {
        static const std::map<std::string, int> kKeys = {
            {"space", kKeySpace}, {"backspace", kKeyBackspace}, {"enter", kKeyEnter},
            {"esc", kKeyEsc},     {"pageup", kKeyPageUp},       {"pagedown", kKeyPageDown},
            {"left", kKeyLeft},   {"right", kKeyRight},         {"home", kKeyHome},   {"end", kKeyEnd}, {"delete", kKeyDelete}};
        if (n == "syl_left" || n == "syl_right") { key(n == "syl_left" ? kKeyLeft : kKeyRight, kShift); return ""; }
        if (n == "shift") { key(kKeyShift, kShift); key(kKeyShift, kRelease); return ""; }
        const auto it = kKeys.find(n);
        if (it == kKeys.end()) return "未知按键 " + n;
        key(it->second, 0);
        return "";
    }

    std::string expect(const std::string & arg, const Field & f) {
        const size_t sp = arg.find(' ');
        const std::string what = arg.substr(0, sp), val = sp == std::string::npos ? "" : trim(arg.substr(sp + 1));
        auto same = [&](const std::string & got) { return got == val ? "" : what + " 应为“" + val + "”，实际“" + got + "”"; };
        if (what == "doc") return same(f.doc);
        if (what == "commits") return same(std::to_string(f.commits));
        if (what == "composition") return same(compact(f.shown.composition));
        if (what == "first") return same(f.shown.cands.empty() ? "" : f.shown.cands[0]);
        if (what == "same_page") return f.shown.cands == f.marked ? "" : "页面变了：" + join(f.marked) + " → " + join(f.shown.cands);
        if (what == "other_page") return f.shown.cands != f.marked && !f.shown.cands.empty() ? "" : "没有翻页";
        if (what == "no_cands") return f.shown.cands.empty() ? "" : "还有候选：" + join(f.shown.cands);
        if (what == "has" || what == "lacks") {
            const bool found = std::find(f.shown.cands.begin(), f.shown.cands.end(), val) != f.shown.cands.end();
            return found == (what == "has") ? "" : what + " " + val + "，实际：" + join(f.shown.cands);
        }
        if (what == "learned") {
            const size_t s2 = val.rfind(' ');
            const std::string word = val.substr(0, s2);
            const int want = std::stoi(val.substr(s2 + 1)), got = e_.learned(word);
            return got == want ? "" : "“" + word + "”应学习 " + std::to_string(want) + " 次，实际 " + std::to_string(got);
        }
        return "未知断言 " + what;
    }

    Engine & e_;
    std::map<int, Field> fields_;
    int cur_ = 0, now_ = 0, delay_ = 0;
    std::string var_;
};

}  // namespace

bool load_suite(const std::string & path, Suite * out, std::string * err) {
    std::ifstream f(std::filesystem::u8path(path), std::ios::binary);
    if (!f) { *err = "打不开 " + path; return false; }
    std::string line;
    for (int n = 1; std::getline(f, line); n++) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        const size_t sp = line.find(' ');
        const std::string cmd = line.substr(0, sp), arg = sp == std::string::npos ? "" : trim(line.substr(sp + 1));
        auto bad = [&](const char * why) { *err = path + ":" + std::to_string(n) + "：" + why; return false; };
        if (cmd == "word" || cmd == "tool") {
            std::istringstream is(arg);
            Word w;
            w.tool = cmd == "tool";
            std::string part;
            if (!w.tool && !(is >> w.text >> w.weight)) return bad("应为 word 词 词频 音节…");
            while (is >> part) w.code += (w.code.empty() ? "" : " ") + part;
            if (w.code.empty()) return bad("缺少编码");
            out->words.push_back(std::move(w));
        } else if (cmd == "==") {
            out->scenarios.push_back({arg, "", {}});
        } else if (out->scenarios.empty()) {
            return bad("步骤不在任何场景里");
        } else if (cmd == "known") {
            out->scenarios.back().known = arg;
        } else {
            out->scenarios.back().steps.push_back({n, cmd, arg});
        }
    }
    if (out->scenarios.empty()) { *err = path + "：没有场景"; return false; }
    return true;
}

std::string run_scenario(const Scenario & s, Engine & e) {
    Host host(e);
    for (const auto & st : s.steps) {
        const std::string why = host.step(st.cmd, st.arg);
        if (!why.empty()) return "第 " + std::to_string(st.line) + " 行 " + st.cmd + " " + st.arg + "：" + why;
    }
    return "";
}

}  // namespace suzu::contract
