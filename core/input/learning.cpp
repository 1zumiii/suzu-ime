// 核心：提交与学习。用户词之外，把连着上屏的几段拼成短语
#include "input/session.h"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <random>

namespace suzu::input {

namespace {

constexpr size_t kKeepCommits = 64;
constexpr size_t kKeepPhrases = 16000;           // 约 1 MB，够记住最近一两周拼过的短语
constexpr double kPhraseFloor = -13.8;           // 相当于词库里词频 100 的词：再久没用也翻得到，又排在常用的同音词后面
bool is_letter(int k) { return k >= 'a' && k <= 'z'; }
std::string lower(std::string s) {
    for (char & c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return s;
}
// 编码里有没有拼音：空格分开的各段，有一段不以“/”开头
bool pinyin(const std::string & code) {
    if (!code.empty() && code[0] != '/') return true;
    for (size_t p = code.find(' '); p != std::string::npos; p = code.find(' ', p + 1)) if (code[p + 1] != '/') return true;
    return false;
}
bool ideographs(const std::string & s) {          // 都在 U+2E80 之后，没有西文、符号
    for (size_t i = 0; i < s.size(); i++) {
        const auto c = static_cast<unsigned char>(s[i]);
        if ((c & 0xC0) == 0x80) continue;
        if (c < 0xE2 || (c == 0xE2 && static_cast<unsigned char>(s[i + 1]) < 0xBA)) return false;
    }
    return true;
}
}  // namespace


bool Core::letters(const WordKey & k) {
    constexpr size_t kMost = 16;
    return k.code.size() > 1 && k.code.size() <= kMost + 1 && k.code == "/" + lower(k.text) && std::all_of(k.code.begin() + 1, k.code.end(), [](char c) { return is_letter(c); });
}

Core::Core(std::shared_ptr<const WordIndex> lex, std::shared_ptr<const Spelling> spelling, Options opt)
    : lex_(std::move(lex)), spelling_(std::move(spelling)), opt_(std::move(opt)) {
    std::random_device rd;                       // 重启后旧回执不会对上新的提交号
    next_commit_ = (uint64_t{rd()} << 32) + 1;
    phrases_.set_floor(kPhraseFloor);
    opt_.page_size = std::max(1, opt_.page_size);
    for (int k = '!'; k < 0x7f; k++)
        if (!is_letter(k) && k != '\'' && spelling_->is_key(static_cast<char>(k))) extra_keys_ += static_cast<char>(k);
}

uint64_t Core::record(WordKey word, std::vector<WordKey> parts, Typed typed, Into into) {
    const uint64_t id = next_commit_++;
    Commit & c = commits_[id];
    c.word = std::move(word);
    c.parts = std::move(parts);
    c.typed = std::move(typed);
    c.into = into;
    if (commits_.size() > kKeepCommits) commits_.erase(commits_.begin());
    return id;
}

bool Core::receipt(uint64_t id, bool ok) {
    auto it = commits_.find(id);
    if (it == commits_.end() || it->second.state != Commit::Waiting) return false;
    Commit & c = it->second;
    c.state = ok ? Commit::Plain : Commit::Closed;
    if (!ok || c.word.text.empty() || c.word.code.empty()) return true;
    if (phrases_on_) phrases_.on(today());
    if (c.into == Into::Words) c.undo = words_.learn(c.word, c.parts);
    if (c.into == Into::Phrases && phrases_on_) c.phrases = phrases_.learn(c.word, {});
    if (c.into == Into::Codes && table_ && (code_order_ || !table_->has(c.word.code, c.word.text))) c.undo = code_words_.learn(c.word, {});
    habits_.learn(c.typed, spelling_->pairs());
    c.state = Commit::Learned;
    assemble(c);
    assemble_codes(c);
    return true;
}

bool Core::in_lexicon(const WordKey & k) const {
    WordIndex::Range at = lex_->all_codes();
    for (size_t b = 0; b < k.code.size() && !at.empty();) {
        const size_t e = std::min(k.code.find(' ', b), k.code.size());
        const int s = lex_->syllable_id(k.code.substr(b, e - b));
        at = s < 0 ? WordIndex::Range{} : lex_->descend(at, static_cast<uint16_t>(s));
        b = e + 1;
    }
    const WordIndex::WordRange same = at.empty() ? WordIndex::WordRange{} : lex_->words(at);
    for (uint32_t i = 0; i < same.count; i++) if (lex_->word_text(same.begin + i) == k.text) return true;
    return false;
}

// 以每次上屏为一段，拼上紧挨着的前一段、前两段。见一次就记下：同样的编码再来时，十有八九还是它
void Core::assemble(Commit & c) {
    if (!phrases_on_ || c.into == Into::Codes) return;
    constexpr int kParts = 3;                    // 四段以上很少再出现第二次
    constexpr size_t kSyllables = 8;
    WordKey k = c.word;
    uint64_t after = c.after;
    for (int n = 1; n < kParts; n++) {
        const auto it = commits_.find(after);
        if (it == commits_.end() || it->second.state != Commit::Learned || it->second.into == Into::Codes) break;
        k = {it->second.word.code + " " + k.code, it->second.word.text + k.text};
        after = it->second.after;
        const size_t syllables = static_cast<size_t>(std::count(k.code.begin(), k.code.end(), ' ')) + 1;
        if (syllables > kSyllables) break;
        if (!pinyin(k.code)) continue;           // 全是字母，不必记
        const auto * own = words_.find(k), * same = phrases_.find(k);
        if ((own && own->c < 0) || (same && same->c < 0)) continue;   // 删过的不因此回来
        // 逐字打出词库里就有的两字词，算用过一次。更长的常是词频太低才没排上来，当作短语记
        const bool word = syllables == 2 && in_lexicon(k);
        if (!word && own && own->c > 0) continue;   // 整串打过，已经是用户词
        auto undo = word ? words_.learn(k, {}) : phrases_.learn(k, {});
        auto & to = word ? c.joined : c.phrases;
        to.items.insert(to.items.end(), undo.items.begin(), undo.items.end());
    }
    phrases_.trim(kKeepPhrases);
}

// 逐字打“人工智能”，下次就能按四字词打。中间用拼音打的几段也算：记的是文字，编码由规则算
void Core::assemble_codes(Commit & c) {
    if (!table_ || !code_make_) return;
    constexpr int kParts = 4;                    // 四字词逐字打正好四段
    constexpr int kChars = 10;
    std::string text = c.word.text;
    uint64_t after = c.after;
    for (int n = 1; n < kParts; n++) {
        const auto it = commits_.find(after);
        if (it == commits_.end() || it->second.state != Commit::Learned) break;
        text = it->second.word.text + text;
        after = it->second.after;
        // 符号和字母码表里也有，不拿来造词
        if (code_points(text) > kChars || !ideographs(text)) break;
        if (table_->knows(text)) continue;
        const WordKey k{table_->encode(text), text};
        if (k.code.empty()) continue;
        const auto * own = code_words_.find(k), * same = code_made_.find(k);
        if (own || (same && same->c < 0)) continue;   // 选过的已经是词；删过的不因此回来
        const auto undo = code_made_.learn(k, {});
        c.made.items.insert(c.made.items.end(), undo.items.begin(), undo.items.end());
    }
    code_made_.trim(kKeepPhrases);
}

bool Core::phrase_shown(const WordKey & k, const UserWords::Record & r) const {
    const auto * own = words_.find(k);
    return r.c >= 0 && !(own && own->c < 0);
}

bool Core::forget_phrase(const WordKey & k) {
    const auto * r = phrases_.find(k);
    if (!r || !phrase_shown(k, *r)) return false;
    // 用户词会同步，别的设备上的旧版本不认识夹着字母的，删除记录只留在短语里
    if (k.code.find('/') != std::string::npos) return phrases_.forget(k);
    words_.ban(k);
    return true;
}

size_t Core::forget_phrases(std::vector<WordKey> keys) {
    keys.erase(std::remove_if(keys.begin(), keys.end(), [&](const WordKey & k) {
        const auto * r = phrases_.find(k);
        return !r || !phrase_shown(k, *r);
    }), keys.end());
    // 用户词会同步，也列在已删除的词里：只删其中真有的，别的只在短语里留下记录
    words_.forget(keys);
    return phrases_.forget(keys);
}

int Core::today() const {
    if (opt_.today) return opt_.today();
    const std::time_t t = std::time(nullptr);
    std::tm d{};
#ifdef _WIN32
    localtime_s(&d, &t);
#else
    localtime_r(&t, &d);
#endif
    return (d.tm_year + 1900) * 10000 + (d.tm_mon + 1) * 100 + d.tm_mday;
}

int64_t Core::now() const {
    using namespace std::chrono;
    return opt_.clock ? opt_.clock() : duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

bool Core::undo(uint64_t id) {
    auto it = commits_.find(id);
    if (it == commits_.end() || it->second.state == Commit::Closed) return false;
    if (it->second.state == Commit::Learned) {
        phrases_.revert(it->second.phrases);
        words_.revert(it->second.joined);
        (it->second.into == Into::Codes ? code_words_ : words_).revert(it->second.undo);
        code_made_.revert(it->second.made);
        habits_.learn(it->second.typed, spelling_->pairs(), -1);
    }
    it->second.state = Commit::Closed;           // 回执还没到的，到了也不再学习
    return true;
}

void Session::receipt(uint64_t id, bool ok) {
    if (!core_.receipt(id, ok)) return;
    if (!ok) ledger_.drop(id);
    if (!ext_) return;
    if (ok) ext_->confirmed(id);
    else ext_->undone(id);
}

void Session::host_edit(HostEdit kind, int count) {
    break_run();
    if (!raw_.empty()) kind = HostEdit::Other;   // 组合中宿主的文字变了，说不清变在哪里
    for (uint64_t id : ledger_.edit(kind, count, core_.now(), ext_ ? ext_->undo_ms() : 10000))
        if (core_.undo(id) && ext_) ext_->undone(id);
}

WordKey Session::whole(const std::string & raw, Core::Into * into) const {
    *into = Core::Into::Words;
    if (picked_.size() == 1 && raw.empty() && picked_[0].cand.word.code[0] == '/' && picked_[0].cand.word.code.find(' ') == std::string::npos) return picked_[0].cand.word;
    WordKey k;
    bool mixed = false, only = false;
    const auto add = [&](const WordKey & part) {
        if (part.code.empty()) return false;
        if (part.code.find('/') != std::string::npos) {
            if (part.code.find(' ') == std::string::npos && !Core::letters(part)) return false;
            mixed = true;
        }
        k.code += (k.code.empty() ? "" : " ") + part.code;
        return true;
    };
    for (const auto & p : picked_) {
        if (derived(p) && (picked_.size() > 1 || !raw.empty())) { only = true; break; }   // 前面真正打出的部分照样学，不接上 Emoji 背后的词
        if (p.cand.parts.empty() || p.cand.word.code.find('/') == std::string::npos) { if (!add(p.cand.word)) return {}; }
        else for (const auto & part : p.cand.parts) if (!add(part)) return {};
        k.text += p.cand.word.text;
    }
    if (!raw.empty() && !only) {
        if (!add({"/" + lower(raw), raw})) return {};
        k.text += raw;
    }
    if (mixed) *into = pinyin(k.code) ? Core::Into::Phrases : Core::Into::Nowhere;
    return k;
}

}  // namespace suzu::input
