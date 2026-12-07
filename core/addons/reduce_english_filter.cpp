// 移植自 rime-ice lua/reduce_english_filter.lua（GPL-3.0）
#include "addons/reduce_english_filter.h"

#include <algorithm>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace suzu::addons {
namespace {

constexpr std::string_view kDefaultWords[] = {
    "aid", "aim", "air", "ak", "and", "ann", "ant", "any", "as", "bach", "bad", "bag",
    "bail", "bait", "bam", "ban", "band", "bang", "bank", "bans", "bar", "bash", "bat", "bay",
    "bench", "bend", "benq", "bent", "benz", "bib", "bid", "bien", "big", "bin", "bind", "bit",
    "biz", "bob", "boc", "bog", "bop", "bos", "bot", "bow", "box", "boy", "bt", "bud",
    "buf", "bug", "bus", "bush", "but", "buy", "cab", "cad", "cain", "cam", "can", "cans",
    "cant", "cap", "car", "cash", "cat", "cd", "cef", "cen", "cent", "chad", "chan", "chap",
    "char", "chat", "chef", "chen", "cher", "chew", "chic", "chin", "chip", "chit", "cn", "couch",
    "coup", "cs", "cum", "cunt", "cup", "cur", "cut", "dab", "dad", "dag", "dal", "dam",
    "dash", "day", "def", "del", "den", "dent", "deny", "der", "dew", "dial", "did", "died",
    "dies", "diet", "dig", "dim", "din", "dip", "dir", "dis", "dish", "dit", "diy", "dj",
    "don", "doug", "dub", "dug", "dun", "dunn", "eg", "end", "err", "fab", "fan", "fans",
    "faq", "far", "fat", "fax", "fend", "fob", "fog", "for", "foul", "four", "fox", "fun",
    "fur", "gag", "gail", "gain", "gal", "gam", "gan", "gang", "gank", "gaol", "gap", "gas",
    "gay", "ged", "gel", "gem", "gen", "ger", "get", "guam", "guid", "gum", "gun", "guns",
    "gus", "gut", "guy", "had", "hail", "hair", "ham", "han", "hand", "hang", "hank", "hans",
    "has", "hash", "hat", "hay", "heil", "heir", "hem", "hen", "hep", "her", "hex", "hey",
    "hk", "hour", "hub", "hud", "hug", "huh", "hum", "hung", "hunk", "hunt", "hush", "hut",
    "jim", "js", "jug", "junk", "kat", "kent", "key", "lab", "lad", "lag", "laid", "lam",
    "lan", "land", "lang", "laos", "lap", "lash", "lat", "law", "lax", "lay", "led", "leg",
    "len", "let", "lex", "liam", "liar", "lib", "lid", "lied", "lien", "lies", "ling", "link",
    "linn", "lip", "lit", "liz", "lob", "loch", "log", "lol", "lot", "loud", "low", "lug",
    "lunch", "lund", "lung", "lush", "lux", "mac", "mad", "mag", "maid", "mail", "main", "man",
    "mann", "many", "map", "mar", "mat", "max", "may", "med", "mel", "men", "mend", "mens",
    "ment", "mesh", "met", "mic", "mid", "mil", "min", "mind", "ming", "mins", "mint", "mit",
    "mix", "ml", "mob", "moc", "mod", "mom", "mop", "mos", "mot", "mt", "much", "mud",
    "mug", "mum", "my", "nad", "nail", "nan", "nap", "nas", "nash", "nat", "nay", "neil",
    "net", "new", "nib", "nil", "nip", "noun", "nous", "nun", "nut", "nvm", "our", "out",
    "pac", "pad", "paid", "pail", "pain", "pair", "pak", "pal", "pam", "pan", "pans", "pant",
    "pap", "par", "pat", "paw", "pax", "pay", "pens", "pic", "pier", "pies", "pig", "pin",
    "pinch", "ping", "pink", "pins", "pint", "pit", "pix", "pk", "pod", "pop", "por", "pos",
    "pot", "pouch", "pour", "pow", "ps", "pub", "push", "put", "ranch", "rand", "rang", "rank",
    "rant", "red", "rent", "rep", "res", "ret", "rex", "rib", "rich", "rid", "rig", "rim",
    "rip", "rub", "rug", "ruin", "rum", "run", "runc", "runs", "rush", "sac", "sad", "said",
    "sail", "sal", "sam", "san", "sand", "sang", "sans", "sap", "sat", "saw", "sax", "say",
    "sec", "send", "sent", "set", "sew", "sex", "sham", "shaw", "shed", "shin", "ship", "shit",
    "shut", "sig", "sim", "sin", "sip", "sir", "sis", "sit", "six", "soul", "soup", "sour",
    "sub", "such", "suit", "sum", "sun", "sung", "suns", "sup", "sur", "sus", "tab", "tad",
    "tag", "tail", "taj", "tan", "tang", "tank", "tap", "tar", "tax", "tec", "tech", "ted",
    "tel", "ten", "ter", "tex", "tic", "tied", "tier", "ties", "tim", "tin", "tip", "tit",
    "touch", "tour", "tout", "tum", "wag", "wail", "wait", "wan", "wand", "want", "wap", "war",
    "was", "wash", "wax", "way", "weir", "went", "womens", "won", "wow", "yan", "yang", "yen",
    "yep", "yes", "yet", "yin", "your", "yum", "zach", "zen", "zip",
};
constexpr size_t kDefaultWordsCount = sizeof(kDefaultWords) / sizeof(kDefaultWords[0]);

inline bool has_ascii_alpha(std::string_view s) {
    for (char c : s) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) return true;
    }
    return false;
}

class ReduceEnglishFilter final : public pipeline::Filter {
public:
    explicit ReduceEnglishFilter(std::string_view ns)
        : ns_(ns.empty() ? "reduce_english_filter" : ns) {}
    const char * name() const override { return "reduce_english_filter"; }

    void configure(pipeline::ToolHost & host) override {
        auto & cfg = host.session().config();
        idx_ = cfg.get_int(ns_ + "/idx").value_or(2);
        if (idx_ < 1) idx_ = 1;
        custom_words_.clear();
        for (auto & w : cfg.get_list(ns_ + "/words")) {
            if (!w.empty()) custom_words_.insert(std::move(w));
        }
        std::string mode = cfg.get_string(ns_ + "/mode").value_or("all");
        if (mode == "none") mode_ = Mode::None;
        else if (mode == "custom") mode_ = Mode::Custom;
        else mode_ = Mode::All;
        pending_.reserve(static_cast<size_t>(cap()));
    }

    bool active(const pipeline::InputView & in) override { return matches_code(in.input); }

    void reset(const pipeline::InputView & in) override {
        active_ = matches_code(in.input);
        done_ = !active_;
        yielded_ = 0;
        pending_.clear();
    }

    void push(pipeline::Item && it, pipeline::Sink & out) override {
        if (done_) {
            out.push(std::move(it));
            return;
        }
        if (it.cand.preedit.find(' ') != std::string::npos ||
            !has_ascii_alpha(it.cand.text) ||
            it.cand.type == "user_table") {
            out.push(std::move(it));
            ++yielded_;
        } else {
            pending_.push_back(std::move(it));
        }
        // 等价于原 Lua index >= idx + #pending - 1，即 yielded >= idx - 1
        if (yielded_ >= idx_ - 1 || static_cast<int>(pending_.size()) >= cap()) {
            for (auto & p : pending_) out.push(std::move(p));
            pending_.clear();
            done_ = true;
        }
    }

    void flush(pipeline::Sink & out) override {
        if (!done_) {
            for (auto & p : pending_) out.push(std::move(p));
            pending_.clear();
            done_ = true;
        }
    }

    int cap() const override { return 32; }

private:
    bool matches_code(std::string_view code) const {
        if (mode_ == Mode::None || code.empty()) return false;
        if (mode_ == Mode::All) {
            if (std::binary_search(kDefaultWords, kDefaultWords + kDefaultWordsCount, code)) return true;
        }
        return custom_words_.find(code) != custom_words_.end();
    }

    enum class Mode : uint8_t { All, Custom, None };
    std::string ns_;
    Mode mode_ = Mode::All;
    int idx_ = 2;
    std::set<std::string, std::less<>> custom_words_;
    bool active_ = false;
    bool done_ = true;
    int yielded_ = 0;
    std::vector<pipeline::Item> pending_;
};

}  // namespace

std::unique_ptr<pipeline::Filter> make_reduce_english_filter(std::string_view ns) {
    return std::make_unique<ReduceEnglishFilter>(ns);
}

}  // namespace suzu::addons
