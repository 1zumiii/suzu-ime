// 输入会话：按键、选词、上屏、学习的唯一入口。不依赖平台、Rime 或推理运行时。
//
// 约定：
//   - 每个事件返回一个 Output，里面是这次要上屏的文字（至多一次）和新的快照。重取快照不会带出文字。
//   - 选词用快照里的 page_token 加页内下标。组合或查询变了，旧令牌即失效；同一次查询内翻页不失效。
//   - 已经给出去的页不再变动；晚到的结果只能调整还没给出去的部分。
//   - 上屏后由宿主回执，成功才学习。上屏的字很快又被删掉时撤回，规则见 commit_ledger.h。
// 同一个 Core 及其全部会话由调用方在同一线程上使用。
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "input/code_table.h"
#include "input/commit_ledger.h"
#include "input/lattice.h"
#include "input/punct.h"

namespace suzu::input {

// ---- 按键
enum : int { kShift = 1 << 0, kLock = 1 << 1, kControl = 1 << 2, kAlt = 1 << 3, kSuper = 1 << 26, kRelease = 1 << 30 };
enum : int {
    kSpace = 0x20, kBackspace = 0xff08, kTab = 0xff09, kReturn = 0xff0d, kEscape = 0xff1b, kHome = 0xff50, kLeft = 0xff51,
    kUp = 0xff52, kRight = 0xff53, kDown = 0xff54, kPageUp = 0xff55, kPageDown = 0xff56, kEnd = 0xff57,
    kKeypadEnter = 0xff8d, kKeypadMultiply = 0xffaa, kKeypadAdd = 0xffab, kKeypadSubtract = 0xffad, kKeypadDecimal = 0xffae,
    kKeypadDivide = 0xffaf, kKeypad0 = 0xffb0, kKeypad9 = 0xffb9, kShiftL = 0xffe1, kShiftR = 0xffe2, kControlL = 0xffe3, kControlR = 0xffe4, kCapsLock = 0xffe5, kAltL = 0xffe9, kAltR = 0xffea,
    kDelete = 0xffff,
};

// 判定一个键归不归输入法所需的全部状态，随快照下发。宿主可以在另一个进程里用 decide_key 先作判断
struct KeyPolicy {
    uint64_t version = 0;
    bool composing = false;
    bool ascii = false;
    bool wide = false;                    // 全角：没在组合时，可见字符也由输入法转成全角上屏
    std::string keys;                     // 没在组合时，小写字母之外还归输入法的键（双拼的分号、标点、大写字母）
    struct Chord { int key = 0, mods = 0; };
    std::vector<Chord> chords;            // 此刻另外归输入法的快捷键（置顶、删词、切换开关等，键位可由用户改）
};
bool decide_key(const KeyPolicy & p, int key, int mods);   // true：输入法吃掉这个键

// ---- 输出
struct Snapshot {
    KeyPolicy policy;
    std::string picked, rest;             // 已选的文字、还没选的编码
    std::string raw;                      // 整段编码，rest 是它的后一截
    std::string preview;                  // 现在失去焦点会上屏的文字
    uint32_t caret = 0;                   // 光标在 rest 的第几个字节后面；候选只对应光标之前的编码
    std::vector<uint32_t> cuts;           // 按高亮的候选切分，查询的编码里各音节在 rest 里的终点
    uint32_t hidden = 0;                  // rest 开头有几个字节不显示，不会越过光标
    std::vector<std::string> candidates;  // 当前页
    std::vector<std::string> comments;    // 与 candidates 一一对应，没有注释时为空
    int highlighted = -1;                 // 页内下标；没有候选时为 -1
    int page = 0;
    bool last_page = true;
    uint64_t page_token = 0;
    uint64_t query_id = 0;                // 异步结果带着它回来
    char pinyin_key = 0;                  // 码表的编码打空了，按这个键可以改打拼音；0 为不适用
};

struct Output {
    bool handled = false;
    std::string commit;
    uint64_t commit_id = 0;               // 没有上屏时为 0
    Snapshot view;
};

struct Candidate {
    // Table：短语、英文等文字表里的词，UserTable 为用过的，TableMore 为还没打完的；Symbol：符号表；Other：工具与后处理新造、对不上读音的
    //（选了 Emoji 时 word 是它跟着的那个词，屏幕上并没有这个词）
    // Made：码表方案下自动造出来、还没选过的词。选过就是 UserTable
    enum class Kind { Word, UserWord, Sentence, Completion, Table, UserTable, TableMore, Made, Symbol, Other };
    std::string text;
    uint32_t end = 0;                     // 消耗到原码的哪里
    WordKey word;                         // 学习用的词；code 为空：不学习。文字表的词在 code 前加“/”，与读音分开
    std::vector<WordKey> parts;
    Kind kind = Kind::Other;
    float score = 0, slip = 0;            // slip 是其中模糊音与误触的代价。score 在覆盖同一段编码的候选之间可比；次序与分数一致
    std::string comment;
    bool exact = false;                   // 按拼音一字不差地打出来的
    bool repaired = false;                // 靠猜一处手误得来
    Typed typed = {};                     // 各音节是怎么打的，选中后用来学习拼写习惯
    float own = 0;                        // 个人词频比词库高出多少（已含在 score 里）
    std::string plain = {};               // 展示时换过写法（繁体）的，这里是原来的文字；没换过时为空
    std::string fixed = {};               // 整句里有打错一键的英文时，改对以后的编码
    uint32_t hidden = 0;                  // 高亮它时，编码开头有几个字节不显示（计算器的前缀）
};

// 拼音之外的候选，以及它与覆盖整段编码的拼音候选的先后
struct Extra {
    // Front：最前。Exact：在一字不差的拼音词之后、整句之前；用过的按使用频率与拼音词比先后。
    // Tail：在词与通顺的整句之后、勉强拼出的整句之前；用过的与 Exact 相同，但不越过一字不差的拼音词
    // Fixed：打错一键的英文词。与 Exact 相同，但也不越过猜出来的拼音词
    // Late：只对上了拼音部分的中英混合词（zhin → 智能 ABC）。让到打出来的拼音词之后，只留一个
    enum class Place { Front, Exact, Fixed, Tail, Late };
    Candidate cand;
    Place place = Place::Front;
};

// ---- 核心
struct Switches {
    bool ascii = false, ascii_punct = false, full_shape = false;
};

// 单独按一下修饰键怎样切换中英，按下时还在组合：编码原样上屏、上屏拼出的词句、丢掉、改成临时英文（上屏后回到中文）
enum class SwitchStyle { None, CommitCode, CommitText, Clear, Inline, ToAscii, ToChinese };

// 组合中把一个键当作另一个键
struct KeyBinding {
    enum When { Paging, HasMenu, Composing };   // 翻过页、有候选、组合中。同一个键有几条时靠前的条件优先
    int key = 0, mods = 0, to = 0, to_mods = 0;
    When when = HasMenu;
};

struct Options {
    int page_size = 5;
    SwitchStyle shift_left = SwitchStyle::CommitCode, shift_right = SwitchStyle::None;
    SwitchStyle caps = SwitchStyle::Clear;   // 开大写时；只认 None、CommitCode、CommitText、Clear
    std::vector<KeyBinding> bindings = {{'-', 0, kPageUp, 0}, {'=', 0, kPageDown, 0}};   // 按 when 排好
    std::string select_keys;              // 依次选本页候选的键；为空时用数字
    std::vector<std::string> select_labels;   // 候选前的标签；不够时用选词键或数字
    int ignored_keys = 0;                 // 配置里没有支持的按键设置有几处，只用于诊断
    char aux_key = 0;                     // 组合中按它之后的字母是辅码，只用来筛选候选；0 为不用
    std::string start_keys;               // 小写字母之外能开始组合的键（大写字母）
    PunctOptions punct;
    Recognizer recognizer;
    size_t max_input = 256;               // 一次组合最多多少字节的编码
    ScoreOptions score;
    SearchOptions search;
    // 拼音之外的候选：code 是当前这段编码，tag 是它匹配的识别规则（没有时为空）。end 由会话填
    std::function<std::vector<Extra>(const std::string & code, const std::string & tag)> extras;
    // 编码里可能是英文的各段。lower：全小写的词也认，否则只认带大写的
    std::function<std::vector<Latin>(const std::string & code, uint32_t from, bool lower)> latin;
    // 怎么都读不通时，猜其中一段是打错一键的英文
    std::function<std::vector<Latin>(const std::string & code, uint32_t from)> fixed_latin;
    // 模型只给前十来个候选打分。模糊音与误触的词按原价排会全落在外面，所以排队时只算这么多代价，最终排序仍按全价
    float queue_slip = 0.25f;
    float extra_score = -10.f;            // 正好打完的英文词相当于多少分的拼音词：比它常用的简拼、没打完的拼音词排在英文前面
    float extra_more_score = -14.f;       // 同上，还没打完的英文词
    // 每次查询开始时调用，返回“是否已超时”的判断；为空表示不限时
    std::function<std::function<bool()>()> deadline;
    std::function<int()> today;           // 今天的日期，形如 20261224；为空时用系统的本地时间
    std::function<int64_t()> clock;       // 毫秒，只用来比先后两次上屏隔了多久；为空时用系统的单调时钟
};

class Core {
public:
    Core(std::shared_ptr<const WordIndex> lex, std::shared_ptr<const Spelling> spelling, Options opt = {});

    UserWords & words() { return words_; }
    UserWords & phrases() { return phrases_; }   // 拼出来的短语，只存在本机。编码里以“/”开头的一段是字母
    void use_phrases(bool on) { phrases_on_ = on; }   // 关掉后不学也不出，学过的留着
    // 不再出现，也不会再学回来。没有这条时返回 false
    bool forget_phrase(const WordKey & key);
    size_t forget_phrases(std::vector<WordKey> keys);   // 成批删，不逐条列进已删除的词；返回删掉几条
    bool phrase_shown(const WordKey & key, const UserWords::Record & r) const;   // 没被删掉的
    SpellingHabits & habits() { return habits_; }
    void set_scorer(std::shared_ptr<PathScorer> s) { scorer_ = std::move(s); }   // 下一次查询起生效
    // 换成码表方案；空为拼音。mixed：不按引导键，编码也能当拼音读
    void set_table(std::shared_ptr<const CodeTable> t, bool mixed = false) { table_ = std::move(t); mixed_ = mixed; }
    const CodeTable * table() const { return table_.get(); }
    // 码表方案自己的词，只存在本机，与拼音的用户词分开。code_words：选过的（打开调频时，码表里的字词也记）；code_made：自动造的，还没选过
    UserWords & code_words() { return code_words_; }
    UserWords & code_made() { return code_made_; }
    void use_codes(bool make, bool order) { code_make_ = make; code_order_ = order; }   // 造不造词、调不调频
    const WordIndex & lexicon() const { return *lex_; }
    const Options & options() const { return opt_; }
    // 换识别规则与辅码键（设置里开关了输入工具），下一次按键起生效
    void set_rules(Recognizer r, char aux_key) {
        opt_.recognizer = std::move(r);
        opt_.aux_key = aux_key;
    }

    static bool letters(const WordKey & key);    // 照着字母原样打出来的一段：编码是“/”加这些字母
    // 宿主回执。重复或不认识的提交号忽略，返回 false。有会话时走 Session::receipt
    bool receipt(uint64_t commit_id, bool ok);

private:
    friend class Session;
    // 学到哪里：用户词；短语（夹着字母的整串）；不学，只用来与前后拼接（单独的一段字母）
    enum class Into { Words, Phrases, Nowhere, Codes };
    struct Commit {
        enum State { Waiting, Learned, Plain, Closed } state = Waiting;   // Plain：收下了，没有可学的；Closed：没收下或已撤回
        WordKey word;                    // text 为空表示不学习
        std::vector<WordKey> parts;
        UserWords::Undo undo;
        Typed typed;
        Into into = Into::Words;
        uint64_t after = 0;              // 紧接着哪一次上屏；0 表示不接
        UserWords::Undo phrases, joined; // 与前面几段拼成的：新短语、词库里本来就有的词
        UserWords::Undo made;            // 同上，码表方案造的词
    };
    uint64_t record(WordKey word, std::vector<WordKey> parts, Typed typed, Into into);
    void assemble(Commit & c);       // 与紧挨着的前几段拼成短语
    void assemble_codes(Commit & c); // 同上，码表方案按取码规则造词
    bool in_lexicon(const WordKey & k) const;
    Dictionary dictionary() const { return {*lex_, words_, opt_.score, phrases_on_ ? &phrases_ : nullptr}; }
    bool undo(uint64_t commit_id);   // 已经撤回过或太久以前的返回 false
    int64_t now() const;
    int today() const;

    std::shared_ptr<const WordIndex> lex_;
    std::shared_ptr<const Spelling> spelling_;
    std::shared_ptr<PathScorer> scorer_;
    std::shared_ptr<const CodeTable> table_;
    bool mixed_ = false;
    std::string extra_keys_;
    Options opt_;
    UserWords words_, phrases_;
    bool phrases_on_ = true;
    UserWords code_words_, code_made_;
    bool code_make_ = true, code_order_ = false;
    SpellingHabits habits_;
    std::map<uint64_t, Commit> commits_;     // 只留最近若干次
    uint64_t next_commit_, next_query_ = 0;
};

// 会话的扩展：候选后处理（工具、最近使用、AI 重排）与选词、上屏通知。没有扩展时基础候选就是最终候选。
// 回调里可以读会话的状态，不能再按键或选词
class Extension {
public:
    virtual ~Extension() = default;
    struct Item { Candidate cand; int base = -1; bool derived = false; };   // base：第几个基础候选，-1 为新造的；derived：派生的（Emoji、造词工坊），文字与读音对不上
    using Base = std::function<const Candidate *(size_t)>;       // 没有第 i 个时返回空；指针用到下一次调用为止
    virtual int latin() const { return 1; }                      // 中英连写：0 不认，1 只认带大写的，2 大小写都认
    virtual bool fixes() const { return true; }                  // 英文打错一键时要不要纠正
    virtual bool scored() const { return false; }                // 候选之后还要由模型打分
    virtual void begin(Base base) = 0;                           // 新的一次查询
    virtual void idle() {}                                       // 组合清空，或转去选标点：上一次查询的候选全部作废
    virtual void bind(KeyPolicy & p) const { (void)p; }          // 往按键预判里补上扩展自己处理的键
    // 一次上屏的结局。先 confirmed 再 undone 是学了又撤回，只有 undone 是宿主没收下或回执之前就删了。各至多一次
    virtual void confirmed(uint64_t commit_id) { (void)commit_id; }
    virtual void undone(uint64_t commit_id) { (void)commit_id; }
    virtual int64_t undo_ms() const { return 10000; }            // 撤回的时限，0 为不撤回
    virtual bool next(Item & out) = 0;                           // 逐个给出最终候选
    virtual void picking(size_t index, const Candidate & c) { (void)index; (void)c; }   // 即将选中，状态还没变
    struct Segment { std::string text; Candidate::Kind kind; std::string plain = {}; };   // plain 同 Candidate
    // 即将上屏，组合还没清空。segments 是依次选中的各段，raw 是跟在后面原样上屏的编码
    virtual void committing(const std::vector<Segment> & segments, const std::string & raw) { (void)segments; (void)raw; }
    virtual void committed_punct(const std::string & text) { (void)text; }   // 单独上屏或接在后面的标点
};

enum class Blur { Commit, CommitRaw, Discard };   // 上屏高亮的候选、原样上屏编码、丢弃

class Session {
public:
    explicit Session(Core & core, Extension * ext = nullptr) : core_(core), ext_(ext) {}

    // ---- 组合的当前状态
    std::string code() const { return raw_.substr(0, upto()); }   // 参与查询的编码，含已选的部分
    uint32_t start() const { return picked_.empty() ? 0 : picked_.back().cand.end; }
    std::string picked_text() const;
    bool composing() const { return !raw_.empty(); }
    bool spelling() const { return !raw_.empty() && mode_ == Mode::Spell; }   // 正在拼写，不是在选标点
    bool at_end() const { return caret_ == raw_.size(); }
    bool by_table() const { return by_table_; }   // 眼前的候选由码表给出：次序固定，不重排
    bool borrowing() const { return pinyin_; }    // 用着码表方案，这一段打的是拼音
    std::string preview() const;          // 现在按空格再按回车会上屏的文字
    size_t highlighted_index() const { return hl_; }
    std::vector<uint32_t> cuts_of(const Candidate & c) const;     // 各音节的终点；没有读音时为空
    const Candidate * highlighted() const { return hl_ < cands_.size() ? &cands_[hl_] : nullptr; }
    // 在当前词图上找出 text 的读音与分数；对不上时返回空
    std::optional<Candidate> resolve(const std::string & text) const;
    // 另查一段编码（不影响当前组合）：从 from 开始的候选，最多 limit 个，end 按 code 计
    std::vector<Candidate> lookup(const std::string & code, uint32_t from, size_t limit) const;

    Output key(int code, int mods);
    // 短按哪个修饰键切换中英：kShift（默认，左右各按方案里写的办）、kControl、kAlt，0 为都不切换
    void set_switch_key(int modifier) { switch_key_ = modifier; }
    int switch_key() const { return switch_key_; }
    Output toggle_ascii();                // 按下了切换中英的快捷键，组合的处理与按 Shift 一致
    Output select(uint64_t page_token, int index);
    Output forget(uint64_t page_token, int index);   // 删除用户词；系统词不受影响
    Output blur(Blur how = Blur::CommitRaw);         // 失去焦点
    Output view() const { return out(false); }
    // 异步结果：希望把 text 提前。查询已过期则忽略；只调整还没给出去的候选
    Output promote(uint64_t query_id, const std::string & text);
    Output highlight(uint64_t page_token, int index);
    // 后处理的条件变了（模型结果回来、选项切换）：重新排一遍。令牌随之更新，旧页的点击不会落到新词上
    Output refresh(uint64_t query_id);
    // 整列候选，给手机上不分页的候选栏与展开面板：第 start 个起最多 limit 个的文字与注释。给出去的同样不再变动
    std::vector<std::pair<std::string, std::string>> list(size_t start, size_t limit);
    uint64_t token_of(size_t index);                 // 第 index 个候选所在页的令牌，配页内下标 index % page_size 用；没有这个候选时为 0
    Output set_caret(uint32_t pos);                  // 位置按快照里的 rest 计
    Output commit_text(std::string text, const std::string & rest = {});   // 工具直接上屏：清空组合，把 rest 当作新的编码
    Output set_switches(const Switches & s);         // 组合中切到英文：编码原样上屏
    const Switches & switches() const { return switches_; }
    bool ascii_by_caps() const { return switches_.ascii && caps_; }   // 英文是开大写带来的，不是用户切的
    // 关掉后上屏的词都不学习（密码框、无痕窗口）。以上屏那一刻为准，与回执何时到无关
    void set_learning(bool on);
    void rekey() { if (raw_.empty()) query(); }      // 归输入法的键变了：换一个版本号
    void receipt(uint64_t commit_id, bool ok);       // 宿主回执；重复或不认识的提交号忽略
    // 组合之外、宿主里的文字或光标变了：之后上屏的不与前面的拼成短语，删掉的上屏撤回学习
    void host_edit(HostEdit kind, int count = 1);

private:
    struct Picked { Candidate cand; uint32_t begin; };
    static bool derived(const Picked & p) { return p.cand.kind == Candidate::Kind::Other; }

    // 一次查询的基础候选：先整段（词、整句、没打完的词），再逐个展开更短的前缀
    struct Query {
        Lattice lattice;
        std::vector<Candidate> cands;
        std::vector<uint32_t> ends;       // 还没展开的前缀的结束位置，从长到短
        size_t next_end = 0;
    };
    SyllableGraph graph(const std::string & code, uint32_t from, std::vector<Latin> latin = {}) const;
    Lattice lattice(const std::string & code, uint32_t from) const;
    Query run(const std::string & code, uint32_t from, const std::string & context) const;
    void place(std::vector<Candidate> & cands, std::vector<Extra> extras) const;
    size_t spelled() const;               // 编码里辅码之前的长度
    std::string shape(std::string text) const;   // 全角时把可见字符换成全角
    bool expand(Query & q, size_t want) const;   // 备好前 want 个基础候选
    std::vector<Candidate> words_at(const Lattice & lat, uint32_t end) const;
    void query();
    bool fill(size_t want);               // 备好前 want 个候选；不够时返回 false
    const Candidate * at(uint64_t token, int index);
    size_t page_size() const { return static_cast<size_t>(core_.opt_.page_size); }
    uint64_t token(size_t page) const { return query_ << 20 | static_cast<uint64_t>(page); }
    Output pick(size_t index);
    Output finish(std::string text, WordKey word, std::vector<WordKey> parts, Typed typed = {}, Core::Into into = Core::Into::Words);
    Output finish_raw();
    // 依次选中的各段加上原样上屏的 raw 合成一个词；学不了时文字为空
    WordKey whole(const std::string & raw, Core::Into * into) const;
    Output confirm_all();                 // 从高亮的候选起一路选到底
    Output punct(char c);
    Output begin(char c, Output committed);   // 接着 committed 的上屏开始新的组合
    void add_tail(Output & o, const std::string & text);   // 接在这次上屏后面一起上屏
    void break_run() { run_ = {}; }
    std::string punct_text(char c);           // 这个键现在打出什么；Choose 类取第一个
    const Punct * punct_of(char c) const;
    bool choosing() const { return mode_ == Mode::Choose; }
    Output switch_ascii(SwitchStyle how);
    bool active(const KeyBinding & b) const;  // 现在满不满足它的条件
    KeyPolicy policy() const;
    void insert(char c);
    // 下面几个只用于码表方案
    bool coded(const std::string & code) const { return core_.table_ && !pinyin_ && core_.table_->covers(code); }   // 这段编码归码表查
    bool reads_pinyin(const std::string & code) const;   // 混输时：编码能读成打全的拼音，末尾可以没打完
    std::vector<Candidate> coded_words(const std::string & code) const;   // 从 start() 起
    std::string spell_keys() const;           // 小写字母之外，此刻还有哪些键是编码
    Output type_code(char c);
    void move(uint32_t caret);
    bool reopen();                        // 撤销最后一次选词；没选过词时返回 false
    std::vector<uint32_t> cuts() const;   // 高亮候选的音节终点；没有读音时取代价最小的切法
    std::vector<uint32_t> split(const std::vector<int> & want, uint32_t end) const;
    void clear();
    Output out(bool handled) const;
    bool goto_candidate(size_t index);

    Core & core_;
    Extension * ext_ = nullptr;
    // Hold：raw_ 是数字后面暂存的分隔符。Choose：raw_ 是标点键，候选是它的几种写法。Inline：临时英文，raw_ 原样上屏
    enum class Mode { Spell, Hold, Choose, Inline } mode_ = Mode::Spell;
    std::string raw_;
    uint32_t caret_ = 0;                  // 不小于 start()
    // 查到光标为止；光标在最前面时查整段，不让候选窗变空
    uint32_t upto() const { return caret_ > start() ? caret_ : static_cast<uint32_t>(raw_.size()); }
    std::vector<Picked> picked_;
    Switches switches_;
    int switch_key_ = kShift, alone_ = 0; // alone_：按下后还没碰过别的键的修饰键
    bool after_digit_ = false, learning_ = true;
    bool caps_ = false;                   // 英文是开大写时进的，关大写就回中文
    std::map<char, bool> second_;         // 成对标点下一次打后一半
    bool dead_code() const;               // 码表里没有这样的编码，再按一键就重新开始
    bool pinyin_ = false, by_table_ = false;
    bool paged_ = false;                  // 这批候选翻过页
    bool just_picked_ = false;            // 上一个操作是选词：退格先撤销它
    CommitLedger ledger_;
    struct Run { uint64_t id = 0; int64_t at = 0; } run_;   // 上一次上屏的提交号与时刻

    uint64_t query_ = 0;
    Query q_;
    std::vector<Candidate> cands_;        // 最终候选
    bool ext_done_ = true;
    size_t published_ = 0;                // 已经给出去的候选个数
    size_t hl_ = 0;
};

}  // namespace suzu::input
