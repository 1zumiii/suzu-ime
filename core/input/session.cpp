#include "input/session.h"

#include <algorithm>
#include <chrono>
#include <random>
#include <unordered_set>
#include <utility>

#include "logic/us_keys.h"

namespace suzu::input {

namespace {
constexpr int kModifiers = kControl | kAlt | kSuper;
bool is_letter(int k) { return k >= 'a' && k <= 'z'; }
bool is_digit(int k) { return k >= '0' && k <= '9'; }
// 能单独按一下来切换中英的修饰键，不分左右；别的键为 0
int tap_modifier(int k) {
    return k == kShiftL || k == kShiftR ? kShift : k == kControlL || k == kControlR ? kControl : k == kAltL || k == kAltR ? kAlt : 0;
}
bool printable(int k) { return k > 0x20 && k < 0x7f; }
bool navigation(int k) {
    return k == kSpace || k == kBackspace || k == kTab || k == kReturn || k == kEscape || k == kDelete || (k >= kHome && k <= kEnd);
}
bool table_kind(Candidate::Kind k) {
    using Kind = Candidate::Kind;
    return k == Kind::Table || k == Kind::UserTable || k == Kind::TableMore || k == Kind::Made;
}
// 组合中的小键盘按主键盘处理
int plain_key(int k) {
    if (k >= kKeypad0 && k <= kKeypad9) return '0' + (k - kKeypad0);
    switch (k) {
    case kKeypadEnter: return kReturn;
    case kKeypadMultiply: return '*';
    case kKeypadAdd: return '+';
    case kKeypadSubtract: return '-';
    case kKeypadDecimal: return '.';
    case kKeypadDivide: return '/';
    default: return k;
    }
}
// 组合中归输入法的组合键：按音节移动、删一个音节、删除候选、上屏拼音
bool shortcut(int k, int mods) {
    switch (mods & kModifiers) {
    case kControl: return k == kLeft || k == kRight || k == kBackspace || k == kDelete || k == kReturn;
    case kAlt: return k == kLeft || k == kRight;
    default: return false;
    }
}
// 按下的是不是配置里写的这个键。Shift 打出的符号，写不写 Shift、写哪个符号都认
bool same_key(const KeyBinding & b, int key, int mods) {
    const int m = mods & (kModifiers | kShift);
    if (key == b.key) return m == b.mods || (printable(key) && !is_letter(key) && (m | kShift) == (b.mods | kShift));
    return b.mods & kShift && m == b.mods && logic::unshift_us(key) == logic::unshift_us(b.key);
}
}  // namespace

bool decide_key(const KeyPolicy & p, int key, int mods) {
    if (mods & kRelease) return false;
    for (const auto & c : p.chords)
        if ((mods & (kModifiers | kShift)) == c.mods &&
            (key == c.key || (c.mods & kShift && logic::unshift_us(key) == logic::unshift_us(c.key)))) return true;
    if (p.wide && !p.composing && !(mods & kModifiers) && key >= 0x20 && key < 0x7f) return true;
    if (p.ascii) return false;
    if (p.composing) {
        const int k = plain_key(key);
        return mods & kModifiers ? shortcut(k, mods) : printable(k) || navigation(k);
    }
    if (mods & (kModifiers | kLock)) return false;
    return (is_letter(key) && !(mods & kShift)) || (key >= 0x20 && key < 0x7f && p.keys.find(static_cast<char>(key)) != std::string::npos);
}

// ---------------------------------------------------------------- Session

size_t Session::spelled() const {
    const size_t p = core_.opt_.aux_key && !coded(raw_) ? raw_.find(core_.opt_.aux_key, start()) : std::string::npos;
    return p == std::string::npos ? raw_.size() : p;
}

std::string Session::preview() const {
    const Candidate * c = highlighted();
    const size_t n = c ? spelled() : 0, end = c ? std::min<size_t>(c->end, n) : 0;
    return picked_text() + (c ? c->text + raw_.substr(end, n - end) : raw_.substr(start()));
}

std::string Session::shape(std::string text) const {
    if (!switches_.full_shape) return text;
    std::string s;
    for (char c : text) {
        if (c == ' ') s += "\u3000";
        else if (c > ' ' && c < 0x7f) {          // U+FF01 起，与 ASCII 的次序相同
            const unsigned u = 0xFF00u + static_cast<unsigned>(c - 0x20);
            for (unsigned b : {0xE0u | (u >> 12), 0x80u | ((u >> 6) & 0x3Fu), 0x80u | (u & 0x3Fu)}) s += static_cast<char>(b);
        } else s += c;
    }
    return s;
}

std::string Session::picked_text() const {
    std::string s;
    for (const auto & p : picked_) s += p.cand.text;
    return s;
}

void Session::clear() {
    raw_.clear();
    caret_ = 0;
    mode_ = Mode::Spell;
    picked_.clear();
    just_picked_ = false;
    query();
}

void Session::query() {
    query_ = ++core_.next_query_;
    if (raw_.empty()) { mode_ = Mode::Spell; pinyin_ = false; }
    by_table_ = false;
    paged_ = false;
    cands_.clear();
    published_ = hl_ = 0;
    ext_done_ = true;
    q_ = {};
    if (choosing()) {
        for (const auto & t : punct_of(raw_[0])->text) cands_.push_back({t, 1, {}, {}, Candidate::Kind::Other, 0, {}});
    } else if (mode_ == Mode::Spell && raw_.size() > start()) {
        const std::string code = raw_.substr(0, std::min<size_t>(upto(), spelled()));   // 不含辅码
        std::vector<Candidate> own = coded(code) ? coded_words(code) : std::vector<Candidate>();
        by_table_ = coded(code) && (!own.empty() || !core_.mixed_);
        const std::string tag = by_table_ ? std::string() : core_.opt_.recognizer.match(code);
        // 网址、计算式等含有拼写之外的字符：不拿其中的字母去查词
        const bool special = !tag.empty() && std::any_of(code.begin(), code.end(), [&](char c) { return c != '\'' && !core_.spelling_->is_key(c); });
        if (!special && (!by_table_ || core_.mixed_)) q_ = run(code, start(), picked_text());
        q_.cands.insert(q_.cands.begin(), std::make_move_iterator(own.begin()), std::make_move_iterator(own.end()));
        if (!by_table_ && core_.opt_.extras && spelled() == raw_.size()) place(q_.cands, core_.opt_.extras(code.substr(start()), start() ? std::string() : tag));
        if (ext_) {
            ext_done_ = false;
            ext_->begin([this](size_t i) { return expand(q_, i + 1) ? &q_.cands[i] : nullptr; });
        }
    }
    if (ext_ && ext_done_) ext_->idle();
    goto_candidate(0);
}

bool Session::fill(size_t want) {
    if (choosing()) return cands_.size() >= want;
    while (cands_.size() < want) {
        if (!ext_) {
            if (!expand(q_, cands_.size() + 1)) return false;
            cands_.push_back(q_.cands[cands_.size()]);
            continue;
        }
        Extension::Item it;
        if (ext_done_ || !ext_->next(it)) { ext_done_ = true; return false; }
        if (it.base >= 0 && static_cast<size_t>(it.base) < q_.cands.size()) {   // 文字与注释可能改过，读音以基础候选为准
            const Candidate & b = q_.cands[static_cast<size_t>(it.base)];
            it.cand.end = b.end; it.cand.word = b.word; it.cand.parts = b.parts; it.cand.typed = b.typed; it.cand.kind = it.derived ? Candidate::Kind::Other : b.kind; it.cand.score = b.score; it.cand.slip = b.slip;
        } else if (!it.derived && it.cand.word.code.empty() && it.cand.end == q_.lattice.graph.reach) {
            std::string plain = it.cand.text;    // 中英之间的空格不是打出来的
            if (!q_.lattice.graph.latin.empty()) plain.erase(std::remove(plain.begin(), plain.end(), ' '), plain.end());
            if (auto r = resolve(plain)) { r->comment = it.cand.comment; r->text = std::move(it.cand.text); it.cand = std::move(*r); }
        }
        cands_.push_back(std::move(it.cand));
    }
    return true;
}

// 高亮移到第 index 个候选并给出它所在的页；没有这个候选时不动
bool Session::goto_candidate(size_t index) {
    const size_t size = page_size(), begin = index / size * size;
    fill(begin + size + 1);                      // 多备一个，用来判断是不是末页
    if (index >= cands_.size()) return false;
    hl_ = index;
    published_ = std::max(published_, std::min(begin + size, cands_.size()));
    return true;
}

KeyPolicy Session::policy() const {
    KeyPolicy p{query_, !raw_.empty(), switches_.ascii, switches_.full_shape, spell_keys() + core_.opt_.start_keys, {}};
    if (!switches_.ascii_punct)
        for (const auto & [c, def] : switches_.full_shape ? core_.opt_.punct.full : core_.opt_.punct.half) p.keys += c;
    if (ext_) ext_->bind(p);
    if (p.composing && mode_ != Mode::Inline)
        for (const auto & b : core_.opt_.bindings)
            if (active(b) && !decide_key(p, b.key, b.mods)) p.chords.push_back({b.key, b.mods});
    return p;
}

bool Session::active(const KeyBinding & b) const {
    return b.when == KeyBinding::Composing || (!cands_.empty() && (b.when == KeyBinding::HasMenu || paged_));
}

Output Session::out(bool handled) const {
    Output o;
    o.handled = handled;
    Snapshot & v = o.view;
    v.policy = policy();
    v.picked = picked_text();
    v.rest = raw_.substr(start());
    v.raw = raw_;
    if (!raw_.empty()) v.preview = preview();
    v.caret = caret_ - start();
    v.cuts = cuts();
    for (auto & c : v.cuts) c -= start();
    if (const Candidate * c = highlighted()) v.hidden = std::min(c->hidden, v.caret);
    const size_t size = page_size(), page = hl_ / size, begin = page * size;
    for (size_t i = begin; i < cands_.size() && i < begin + size; i++) {
        v.candidates.push_back(cands_[i].text);
        v.comments.push_back(cands_[i].comment);
    }
    if (!v.candidates.empty()) v.highlighted = static_cast<int>(hl_ - begin);
    v.page = static_cast<int>(page);
    v.last_page = cands_.size() <= begin + size;
    v.page_token = token(page);
    v.query_id = query_;
    if (dead_code() && picked_.empty() && caret_ == raw_.size()) v.pinyin_key = core_.table_->rules().pinyin_key;
    return o;
}

const Candidate * Session::at(uint64_t t, int index) {
    if (index < 0 || index >= core_.opt_.page_size || t >> 20 != query_) return nullptr;
    const size_t i = static_cast<size_t>(t & 0xFFFFF) * page_size() + static_cast<size_t>(index);
    return i < published_ ? &cands_[i] : nullptr;
}

Output Session::pick(size_t index) {
    if (index >= published_) return out(true);
    const Candidate c = cands_[index];
    if (choosing()) {
        clear();
        if (ext_) ext_->committed_punct(c.text);
        return finish(c.text, {}, {});
    }
    if (ext_) ext_->picking(index, c);
    const bool coded_pick = by_table_ && picked_.empty() && c.end == raw_.size() && table_kind(c.kind);
    if (core_.table_ && !table_kind(c.kind) && c.end < raw_.size() && !c.word.code.empty()) pinyin_ = true;   // 混输时选了前一段的拼音词，后面的也是拼音
    raw_.resize(spelled());                      // 辅码用完了
    caret_ = std::min(caret_, static_cast<uint32_t>(raw_.size()));
    picked_.push_back({c, start()});
    if (c.end >= caret_) caret_ = static_cast<uint32_t>(raw_.size());   // 光标前选完了，接着选后面的
    if (c.end < raw_.size()) {
        just_picked_ = true;
        query();
        return out(true);
    }
    Core::Into into;
    WordKey word = whole({}, &into);
    if (coded_pick) into = Core::Into::Codes;
    else if (by_table_) word = std::any_of(picked_.begin(), picked_.end(), [](const Picked & p) { return table_kind(p.cand.kind); }) ? WordKey() : std::move(word);   // 在中间改编码时分段选的：编码拼不成一个词
    std::vector<WordKey> parts;
    std::vector<Extension::Segment> segments;
    Typed typed;
    std::string text = picked_text();            // 工具可能改写过文字（中英间加空格）；学习用改写前的词
    for (const auto & p : picked_) {
        parts.insert(parts.end(), p.cand.parts.begin(), p.cand.parts.end());
        typed.add(p.cand.typed);
        segments.push_back({p.cand.text, p.cand.kind, p.cand.plain});
    }
    if (ext_) ext_->committing(segments, {});
    return finish(std::move(text), std::move(word), std::move(parts), std::move(typed), into);
}

Output Session::finish(std::string text, WordKey word, std::vector<WordKey> parts, Typed typed, Core::Into into) {
    if (!learning_) { word = {}; parts.clear(); typed = {}; }
    constexpr int64_t kApart = 5000;             // 隔得更久的不算连着
    const bool chains = !word.code.empty() && std::none_of(picked_.begin(), picked_.end(), derived) && (into != Core::Into::Words || word.code[0] != '/' || Core::letters(word));
    const uint64_t id = core_.record(std::move(word), std::move(parts), std::move(typed), into);
    const Run last = std::exchange(run_, {});
    if (chains) {
        run_ = {id, core_.now()};
        if (last.id && run_.at - last.at <= kApart) core_.commits_[id].after = last.id;
    }
    std::vector<int> pieces;                     // 逐段记下字数；文字被工具改写过、对不上时整个算一段
    std::string spelled_out;
    for (const auto & p : picked_) {
        std::string joined;
        for (const auto & part : p.cand.parts) joined += part.text;
        if (joined != p.cand.text) pieces.push_back(code_points(p.cand.text));
        else for (const auto & part : p.cand.parts) pieces.push_back(code_points(part.text));
        spelled_out += p.cand.text;
    }
    if (text.compare(0, spelled_out.size(), spelled_out) != 0) { pieces.clear(); spelled_out.clear(); }
    pieces.push_back(code_points(text) - code_points(spelled_out));
    ledger_.add(id, std::move(pieces), core_.now());
    clear();
    Output o = out(true);
    o.commit = shape(std::move(text));
    o.commit_id = id;
    return o;
}

Output Session::finish_raw() {
    const std::string rest = raw_.substr(start()), text = picked_text() + rest;
    if (ext_ && !raw_.empty()) {
        std::vector<Extension::Segment> segments;
        for (const auto & p : picked_) segments.push_back({p.cand.text, p.cand.kind, p.cand.plain});
        ext_->committing(segments, rest);
    }
    after_digit_ = !text.empty() && is_digit(text.back());
    Core::Into into;
    WordKey word = whole(rest, &into);
    return finish(text, std::move(word), {}, {}, into);
}

Output Session::confirm_all() {
    if (caret_ < raw_.size() && !choosing()) move(static_cast<uint32_t>(raw_.size()));
    Output o = cands_.empty() ? finish_raw() : pick(hl_);
    while (!o.commit_id) o = cands_.empty() ? finish_raw() : pick(0);
    return o;
}

void Session::add_tail(Output & o, const std::string & text) {
    o.commit += text;
    ledger_.tail(code_points(text));
}

Output Session::begin(char c, Output committed) {
    raw_ = c;
    caret_ = 1;
    query();
    Output o = out(true);
    o.commit = std::move(committed.commit);
    o.commit_id = committed.commit_id;
    return o;
}

const Punct * Session::punct_of(char c) const {
    const PunctTable & t = switches_.full_shape ? core_.opt_.punct.full : core_.opt_.punct.half;
    const auto it = t.find(c);
    return switches_.ascii_punct || it == t.end() || it->second.text.empty() ? nullptr : &it->second;
}

std::string Session::punct_text(char c) {
    const Punct * p = punct_of(c);
    std::string text(1, c);
    if (p && (p->kind != Punct::Pair || p->text.size() < 2)) {
        text = p->text[0];
    } else if (p) {
        bool & second = second_[c];
        second = !second;
        text = p->text[second ? 0 : 1];
    }
    if (ext_) ext_->committed_punct(text);
    return shape(std::move(text));
}

Output Session::punct(char c) {
    const Punct * p = punct_of(c);
    const bool choose = p && p->kind == Punct::Choose && p->text.size() > 1;
    if (raw_.empty()) {
        if (!choose) return finish(punct_text(c), {}, {});
        mode_ = Mode::Choose;
        return begin(c, {});
    }
    Output o = confirm_all();                    // 先上屏首选，同一次把标点接在后面
    break_run();
    if (choose) {
        mode_ = Mode::Choose;
        return begin(c, std::move(o));
    }
    add_tail(o, punct_text(c));
    return o;
}

void Session::insert(char c) {
    if (raw_.size() >= core_.opt_.max_input) return;
    raw_.insert(raw_.begin() + static_cast<std::ptrdiff_t>(caret_), c);
    caret_++;
    just_picked_ = false;
    query();
}

std::string Session::spell_keys() const {
    if (!core_.table_ || pinyin_ || (!raw_.empty() && !coded(raw_))) return core_.extra_keys_;
    const CodeTable & t = *core_.table_;
    std::string s;
    for (char c : t.rules().keys) if (!is_letter(c) && (!raw_.empty() || t.starts(c))) s += c;
    if (raw_.empty() && t.rules().pinyin_key && !is_letter(t.rules().pinyin_key)) s += t.rules().pinyin_key;
    return s;
}

// 码表方案下接着打一码：顶字、空码清除、唯一时自动上屏。规则与 Rime 的 speller 相同
bool Session::dead_code() const {
    if (!by_table_ || !cands_.empty()) return false;
    const CodeRules & r = core_.table_->rules();
    return r.clear == CodeRules::Clear::Next || (r.clear == CodeRules::Clear::Full && (!r.max_code || core_.table_->full(raw_)));
}

Output Session::type_code(char c) {
    const CodeTable & t = *core_.table_;
    const CodeRules & r = t.rules();
    if (r.pinyin_key && raw_.size() == 1 && raw_[0] == r.pinyin_key) {   // 引导键之后是拼音，引导键本身不留在编码里
        if (is_letter(c)) { raw_.clear(); caret_ = 0; pinyin_ = true; }
        insert(c);
        return out(true);
    }
    if (caret_ < raw_.size() || !picked_.empty()) { insert(c); return out(true); }   // 在中间改编码时不自动上屏
    const auto fixed = [&](const std::string & code) { return by_table_ && !cands_.empty() && !(core_.mixed_ && reads_pinyin(code)); };
    if (t.starts(c) || c == r.pinyin_key) {
        if (t.full(raw_) && fixed(raw_ + c)) return begin(c, pick(hl_));
        if (dead_code()) { clear(); return begin(c, {}); }
    }
    // 没有限定码长也没有写明规则的方案：再打一键就没有候选时，先上屏前面的
    const bool split = r.auto_select && !r.max_code && !r.auto_pattern && t.starts(c) && fixed(raw_);
    insert(c);
    if (split && by_table_ && cands_.empty()) {
        raw_.pop_back();
        caret_--;
        query();
        return begin(c, pick(hl_));
    }
    // 自动造的词还没选过时不算数：不妨碍码表里唯一的字词上屏，自己也不自动上屏
    using Kind = Candidate::Kind;
    if (fixed(raw_) && t.selects(raw_) && (cands_[0].kind == Kind::Table || cands_[0].kind == Kind::UserTable) &&
        std::all_of(cands_.begin() + 1, cands_.end(), [](const Candidate & x) { return x.kind == Kind::Made; })) return pick(0);
    if (by_table_ && cands_.empty() && r.clear == CodeRules::Clear::Auto) clear();
    return out(true);
}

void Session::move(uint32_t caret) {
    just_picked_ = false;
    if (caret == caret_) return;
    caret_ = caret;
    query();
}

bool Session::reopen() {
    just_picked_ = false;
    if (picked_.empty()) return false;
    picked_.pop_back();
    return true;
}

Output Session::switch_ascii(SwitchStyle how) {
    if (mode_ == Mode::Inline || (how == SwitchStyle::Inline && spelling())) {   // 进出临时英文，组合留着
        mode_ = mode_ == Mode::Inline ? Mode::Spell : Mode::Inline;
        just_picked_ = false;
        query();
        return out(false);
    }
    Switches s = switches_;
    s.ascii = how == SwitchStyle::ToAscii || (how != SwitchStyle::ToChinese && !s.ascii);
    if (s.ascii == switches_.ascii) return out(false);
    Output done;
    if (how == SwitchStyle::Clear) clear();
    else if (how == SwitchStyle::CommitText && !raw_.empty()) done = confirm_all();
    Output o = set_switches(s);
    if (done.commit_id) { o.commit = std::move(done.commit); o.commit_id = done.commit_id; }
    return o;
}

Output Session::toggle_ascii() {
    const auto & opt = core_.opt_;
    const SwitchStyle how = opt.shift_left != SwitchStyle::None ? opt.shift_left : opt.shift_right;
    return switch_ascii(how != SwitchStyle::None ? how : SwitchStyle::CommitCode);
}

Output Session::key(int code, int mods) {
    // 能开始一段拼写的键：小写字母，以及方案另外用到的（双拼的分号、九键的数字）
    const std::string more = spell_keys();
    const auto spells = [&](int k) { return is_letter(k) || (printable(k) && more.find(static_cast<char>(k)) != std::string::npos); };
    if (const int mod = tap_modifier(code)) {        // 键本身总是交还应用
        if (!(mods & kRelease)) {
            alone_ = mods & (kModifiers | (mod == kShift ? 0 : kShift)) & ~mod ? 0 : mod;
            if (mod != kShift) after_digit_ = false;
            return out(false);
        }
        if (std::exchange(alone_, 0) != mod || mod != switch_key_) return out(false);
        const SwitchStyle how = code == kShiftR ? core_.opt_.shift_right : core_.opt_.shift_left;
        if (mod == kShift && how == SwitchStyle::None) return out(false);
        Output o = mod == kShift ? switch_ascii(how) : toggle_ascii();
        o.handled = false;
        return o;
    }
    if (mods & kRelease) return out(false);
    alone_ = 0;
    if (code == kCapsLock) {                     // 开大写：默认丢掉组合，进英文；关大写：回中文。键本身交还系统
        const SwitchStyle how = core_.opt_.caps;
        if (how == SwitchStyle::None) return out(false);
        after_digit_ = false;
        if (switches_.ascii && !caps_) return out(false);   // 英文是用别的键切的：只管大小写
        caps_ = !(mods & kLock);                 // kLock 是按下之前的状态
        Output done;
        if (caps_ && how == SwitchStyle::CommitText && !raw_.empty()) done = confirm_all();
        else if (!caps_ || how != SwitchStyle::CommitCode) clear();
        Switches s = switches_;
        s.ascii = caps_;
        Output o = set_switches(s);
        if (done.commit_id) { o.commit = std::move(done.commit); o.commit_id = done.commit_id; }
        o.handled = false;
        return o;
    }
    const bool after_digit = std::exchange(after_digit_, false);
    if (!decide_key(policy(), code, mods)) {
        if (code < kShiftL || code > 0xffee)     // 单独按修饰键不算
            host_edit(code == kBackspace ? (mods & kModifiers ? HostEdit::Word : HostEdit::Backspace)
                      : code == kDelete && !(mods & (kModifiers | kShift)) ? HostEdit::Delete : HostEdit::Other);
        after_digit_ = !(mods & kModifiers) && raw_.empty() && (is_digit(code) || (code >= kKeypad0 && code <= kKeypad9));
        return out(false);
    }
    const bool composing = !raw_.empty();
    const auto & opt = core_.opt_;
    const auto recognized = [&](char k) {        // 加上这个键就是网址、计算式等：它是编码，不作别的用
        if (!picked_.empty() || coded(raw_)) return false;
        std::string next = raw_;
        next.insert(next.begin() + static_cast<std::ptrdiff_t>(caret_), k);
        return !opt.recognizer.match(next).empty();
    };
    if (composing && mode_ != Mode::Inline)
        for (const auto & b : opt.bindings) {
            if (!active(b) || !same_key(b, code, mods)) continue;
            if (mode_ == Mode::Spell && printable(code) && !(mods & kModifiers) && recognized(static_cast<char>(code))) break;
            code = b.to;
            mods = b.to_mods;
            break;
        }
    if (composing) code = plain_key(code);
    const char c = static_cast<char>(code);

    if (!composing) {
        if (switches_.full_shape && (switches_.ascii || (is_digit(code) && !spells(code)) || code == kSpace)) {
            after_digit_ = is_digit(code);
            return finish(std::string(1, c), {}, {});
        }
        if (spells(code) || opt.start_keys.find(c) != std::string::npos) return begin(c, {});
        if (after_digit && !switches_.ascii_punct && opt.punct.digit_separators.find(c) != std::string::npos) {
            mode_ = Mode::Hold;
            return begin(c, {});
        }
        return punct(c);
    }

    if (mode_ == Mode::Inline) {
        if (mods & kModifiers || code == kTab) return out(true);
        if (printable(code) || code == kSpace) { insert(c); return out(true); }
    } else if (mode_ != Mode::Spell) {
        const bool same = raw_[0] == c;
        if (code == kBackspace) { clear(); return out(true); }
        if (mods & kModifiers || code == kTab || code == kLeft || code == kRight || code == kHome || code == kEnd || code == kDelete) return out(true);
        if (mode_ == Mode::Hold) {
            if ((is_digit(code) && !spells(code)) || code == kSpace) {
                Output o = finish_raw();
                add_tail(o, shape(std::string(1, c)));
                after_digit_ = is_digit(code);
                return o;
            }
            if (same || spells(code)) {          // 恢复成中文标点；组合先清掉，通知时已不在组合中
                const char sep = raw_[0];
                clear();
                Output o = finish(punct_text(sep), {}, {});
                return same ? o : begin(c, std::move(o));
            }
        } else if (same) {
            goto_candidate((hl_ + 1) % cands_.size());
            return out(true);
        } else if (spells(code)) {
            return begin(c, confirm_all());
        }
    }

    if (mods & kModifiers || code == kTab || (mods & kShift && (code == kLeft || code == kRight))) {   // 按音节的操作与其他组合键
        const bool back = code == kLeft || code == kBackspace || (code == kTab && mods & kShift);
        if (code == kDelete) {
            Output o = forget(token(hl_ / page_size()), static_cast<int>(hl_ % page_size()));
            o.handled = true;                    // 系统词删不掉，这个键也不交给应用
            return o;
        }
        if (code == kReturn && mods & kShift) {   // 上屏高亮候选的注释
            const Candidate * h = highlighted();
            const std::string text = h ? h->comment : std::string();
            if (text.empty()) return out(true);
            if (ext_) ext_->committing({{text, Candidate::Kind::Other}}, {});
            return finish(text, {}, {});
        }
        const std::vector<uint32_t> ends = cuts();
        if (code == kReturn) {                   // 上屏分好音节的编码
            std::string text = picked_text();
            uint32_t p = start();
            for (uint32_t e : ends) {
                text += (p > start() ? " " : "") + raw_.substr(p, e - p);
                p = e;
            }
            if (p < raw_.size()) text += (p > start() ? " " : "") + raw_.substr(p);
            return finish(std::move(text), {}, {});
        }
        const uint32_t size = static_cast<uint32_t>(raw_.size());
        uint32_t to;
        if (back) {
            to = start();
            for (uint32_t e : ends) if (e < caret_) to = e;
            if (code == kBackspace) {
                if (caret_ > start()) { raw_.erase(to, caret_ - to); just_picked_ = false; }
                else reopen();
                caret_ = std::max(to, start());
                query();
                return out(true);
            }
            if (caret_ == start()) to = size;    // 到头后转到另一端
        } else {
            // 光标后面的编码还没查过词，按整段重新切分
            const auto g = graph(raw_, start());
            to = caret_ == size ? start() : size;
            const uint32_t from = caret_ == size ? start() : caret_;
            std::vector<std::pair<float, uint32_t>> best(size + 1, {-1e30f, 0});
            best[g.start].first = 0;
            for (uint32_t p = g.start; p < g.reach; p++)
                for (const auto & e : g.out[p])
                    if (best[p].first + e.cost - 0.01f > best[e.end].first) best[e.end] = {best[p].first + e.cost - 0.01f, p};
            to = size;
            for (uint32_t p = g.reach; p > from && p > g.start; p = best[p].second) to = p;
        }
        move(to);
        return out(true);
    }

    const auto choose = [&](size_t i) { return i < page_size() ? pick(hl_ / page_size() * page_size() + i) : out(true); };
    if (printable(code) && !spells(code) && !cands_.empty()) {
        const size_t i = opt.select_keys.find(c);
        if (i != std::string::npos && !recognized(c)) return choose(i);
    }
    if (mode_ == Mode::Spell && coded(raw_)) {
        if (spells(code)) return type_code(c);
        if (code == '\'' || (opt.aux_key && c == opt.aux_key)) return punct(c);
    }
    if (spells(code) || (code >= 'A' && code <= 'Z') || code == '\'' || (opt.aux_key && c == opt.aux_key && caret_ > start())) {
        insert(c);
        return out(true);
    }
    if (printable(code)) {
        if (recognized(c)) { insert(c); return out(true); }
        if (opt.select_keys.empty() && code >= '1' && code <= '9') return choose(static_cast<size_t>(code - '1'));
    }
    switch (code) {
    case kSpace:
        return cands_.empty() ? finish_raw() : pick(hl_);
    case kReturn: return finish_raw();
    case kEscape: clear(); return out(true);
    case kDown: goto_candidate(hl_ + 1); return out(true);
    case kUp: if (hl_) goto_candidate(hl_ - 1); return out(true);
    case kPageDown:
        paged_ = true;
        if (!goto_candidate(hl_ + page_size()) && (hl_ / page_size() + 1) * page_size() < cands_.size()) goto_candidate(cands_.size() - 1);
        return out(true);
    case kPageUp: paged_ = true; if (hl_ >= page_size()) goto_candidate(hl_ - page_size()); return out(true);
    case kLeft:
        if (caret_ > start()) move(caret_ - 1);
        else if (reopen()) { caret_--; query(); }
        return out(true);
    case kRight: if (caret_ < raw_.size()) move(caret_ + 1); return out(true);
    case kHome:
        if (caret_ > start()) move(start());
        else if (!picked_.empty()) { picked_.clear(); caret_ = 0; just_picked_ = false; query(); }
        return out(true);
    case kEnd: move(static_cast<uint32_t>(raw_.size())); return out(true);
    case kDelete:
        if (caret_ < raw_.size()) { raw_.erase(caret_, 1); just_picked_ = false; }
        if (raw_.size() == start()) reopen();
        query();
        return out(true);
    case kBackspace:
        if (just_picked_) {
            just_picked_ = reopen() && !picked_.empty();   // 刚选完：逐段退回
        } else if (caret_ == start()) {
            reopen();                            // 光标前没有编码：也退回上一段
        } else {
            raw_.erase(--caret_, 1);
            if (raw_.size() == start()) reopen();
        }
        query();
        return out(true);
    default: break;
    }
    return printable(code) ? punct(c) : out(true);
}

std::vector<std::pair<std::string, std::string>> Session::list(size_t start, size_t limit) {
    fill(start + limit);
    const size_t end = std::min(start + limit, cands_.size());
    published_ = std::max(published_, end);
    std::vector<std::pair<std::string, std::string>> v;
    for (size_t i = start; i < end; i++) v.push_back({cands_[i].text, cands_[i].comment});
    return v;
}

uint64_t Session::token_of(size_t index) {
    fill(index + 1);
    if (index >= cands_.size()) return 0;
    published_ = std::max(published_, index + 1);
    return token(index / page_size());
}

Output Session::highlight(uint64_t t, int index) {
    const Candidate * c = at(t, index);
    if (c) goto_candidate(static_cast<size_t>(c - cands_.data()));
    return out(c != nullptr);
}

Output Session::refresh(uint64_t query_id) {
    if (query_id != query_ || raw_.empty() || mode_ != Mode::Spell) return out(false);
    query();
    return out(true);
}

Output Session::set_caret(uint32_t pos) {
    if (raw_.empty() || mode_ != Mode::Spell) return out(false);
    move(static_cast<uint32_t>(std::min<size_t>(raw_.size(), size_t{start()} + pos)));
    return out(true);
}

Output Session::commit_text(std::string text, const std::string & rest) {
    clear();
    Output o = finish(std::move(text), {}, {});
    if (rest.empty()) return o;
    raw_ = rest;
    caret_ = static_cast<uint32_t>(raw_.size());
    query();
    Output next = out(true);
    next.commit = std::move(o.commit);
    next.commit_id = o.commit_id;
    return next;
}

Output Session::set_switches(const Switches & s) {
    const bool commit = s.ascii && !switches_.ascii && !raw_.empty();
    switches_ = s;
    if (!s.ascii) caps_ = false;                 // 大写期间切回了中文：之后再进英文就不算大写带来的
    if (commit) {                                // 原样上屏的字母还接着前面的，之后直接打的就看不见了
        Output o = finish_raw();
        break_run();
        return o;
    }
    if (s.ascii) break_run();
    if (raw_.empty()) query();                   // 归输入法的键变了，换一个版本号
    else if (mode_ != Mode::Spell && mode_ != Mode::Inline) clear();   // 标点表换了，选到一半的标点作废
    return out(false);
}

void Session::set_learning(bool on) {
    if (on == learning_) return;
    learning_ = on;
    break_run();
    ledger_.clear();                             // 换了输入框，这里的退格删的不是那边的词
}

Output Session::select(uint64_t t, int index) {
    const Candidate * c = at(t, index);
    if (!c) return out(false);
    return pick(static_cast<size_t>(c - cands_.data()));
}

Output Session::forget(uint64_t t, int index) {
    const Candidate * c = at(t, index);
    if (!c || c->word.code.empty()) return out(false);
    if (by_table_ && table_kind(c->kind)) {      // 码表自带的删不掉，只清掉它的使用次数
        const WordKey k = c->word;
        const bool own = core_.code_words_.forget(k);
        if (!core_.table_->has(k.code, k.text)) core_.code_made_.ban(k);
        else if (!own) return out(false);
        query();
        return out(true);
    }
    if (!core_.forget_phrase(c->word) && !core_.words_.forget(c->word)) return out(false);
    query();
    return out(true);
}

Output Session::blur(Blur how) {
    alone_ = 0;
    break_run();
    ledger_.clear();
    if (raw_.empty()) return out(false);
    if (how != Blur::Discard) {
        Output o = how == Blur::Commit && mode_ != Mode::Hold ? confirm_all() : finish_raw();
        ledger_.clear();                         // 已离开这个输入框，之后的退格与它无关
        break_run();
        return o;
    }
    clear();
    return out(true);
}

Output Session::promote(uint64_t query_id, const std::string & text) {
    if (query_id != query_ || raw_.empty()) return out(false);
    const auto from = cands_.begin() + static_cast<std::ptrdiff_t>(published_);
    const auto it = std::find_if(from, cands_.end(), [&](const Candidate & c) { return c.text == text; });
    if (it != cands_.end()) std::rotate(from, it, it + 1);
    return out(false);
}

}  // namespace suzu::input
