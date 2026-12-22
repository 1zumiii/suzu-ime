// 移植自 rime-ice lua/cold_word_drop/filter.lua 与 processor.lua（GPL-3.0）
#include "addons/cold_word_drop.h"

#include <algorithm>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "addons/addon_util.h"
#include "logic/files.h"

namespace suzu::addons {

namespace {

// ------------------------------------------------------------------ 共享词表存储
// 同一 user_dir 下 filter 与 processor 共享一份存储。表本身发布后只读（ColdWordTables），
// 改动时复制一份改好、写盘、再整体换上：输入线程在 reset() 时取一份快照，整轮候选只读这份，
// 同步线程重载或别的会话改表都不会动到它手里的这份（以前原地 clear() 再填充，与输入线程有数据竞争）。
struct ColdWordTables {
    std::set<std::string, std::less<>> drop_words;
    std::map<std::string, std::set<std::string, std::less<>>, std::less<>> hide_words;
    std::map<std::string, std::set<std::string, std::less<>>, std::less<>> reduce_words;
    // 置顶：输入码 → 置顶词（最新置顶的在前）
    std::map<std::string, std::vector<std::string>, std::less<>> pin_words;

    bool empty() const {
        return drop_words.empty() && hide_words.empty() && reduce_words.empty() && pin_words.empty();
    }
    bool is_drop(std::string_view word) const {
        return drop_words.find(word) != drop_words.end();
    }
    bool is_hide(std::string_view word, std::string_view code) const {
        auto it = hide_words.find(word);
        if (it == hide_words.end()) return false;
        return it->second.find(code) != it->second.end();
    }
    bool is_reduce(std::string_view word, std::string_view code) const {
        auto it = reduce_words.find(word);
        if (it == reduce_words.end()) return false;
        return it->second.find(code) != it->second.end();
    }
};

using TablesPtr = std::shared_ptr<const ColdWordTables>;

struct ColdWordStore {
    std::string user_dir;
    std::string tsv_path;
    // 读改写文件（删词、恢复、同步合并、重载）都持这把锁，免得一方用旧内容覆盖另一方刚写的文件
    std::mutex file_mu;

    TablesPtr snapshot() const {
        std::lock_guard<std::mutex> lk(mu_);
        return tables_;
    }
    bool loaded() const {
        std::lock_guard<std::mutex> lk(mu_);
        return loaded_;
    }
    void publish(TablesPtr t) {
        std::lock_guard<std::mutex> lk(mu_);
        tables_ = std::move(t);
        loaded_ = true;
    }

private:
    mutable std::mutex mu_;
    TablesPtr tables_ = std::make_shared<const ColdWordTables>();
    bool loaded_ = false;
};

// 解析 Lua 字面量字符串（支持 "..."、'...'、[[...]]），推进 pos 到结束引号之后
bool parse_lua_string(std::string_view s, size_t & pos, std::string & out) {
    while (pos < s.size() && std::isspace(static_cast<unsigned char>(s[pos]))) ++pos;
    if (pos >= s.size()) return false;
    out.clear();
    if (s[pos] == '"' || s[pos] == '\'') {
        char quote = s[pos++];
        while (pos < s.size()) {
            char c = s[pos++];
            if (c == '\\' && pos < s.size()) {
                char nxt = s[pos++];
                switch (nxt) {
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case '\\': out.push_back('\\'); break;
                    case '"': out.push_back('"'); break;
                    case '\'': out.push_back('\''); break;
                    default: out.push_back(nxt); break;
                }
            } else if (c == quote) {
                return true;
            } else {
                out.push_back(c);
            }
        }
        return false;
    }
    if (pos + 1 < s.size() && s[pos] == '[' && s[pos + 1] == '[') {
        pos += 2;
        if (pos < s.size() && s[pos] == '\n') ++pos;
        auto end = s.find("]]", pos);
        if (end == std::string_view::npos) return false;
        out.assign(s.substr(pos, end - pos));
        pos = end + 2;
        return true;
    }
    return false;
}

std::string read_whole_file(const std::string & path) {
    std::vector<std::string> lines;
    if (!logic::read_lines(path, lines)) return {};
    std::string s;
    for (auto & l : lines) {
        s += l;
        s.push_back('\n');
    }
    return s;
}

// 解析旧 drop_words.lua: { "词1", "词2", }
void parse_legacy_drop_lua(const std::string & path, std::set<std::string, std::less<>> & dst) {
    std::string content = read_whole_file(path);
    if (content.empty()) return;
    size_t pos = content.find('{');
    if (pos == std::string::npos) return;
    ++pos;
    std::string str;
    while (pos < content.size()) {
        while (pos < content.size() && (std::isspace(static_cast<unsigned char>(content[pos])) || content[pos] == ','))
            ++pos;
        if (pos >= content.size() || content[pos] == '}') break;
        if (content[pos] == '-' && pos + 1 < content.size() && content[pos + 1] == '-') {
            auto nl = content.find('\n', pos);
            pos = (nl == std::string::npos) ? content.size() : nl + 1;
            continue;
        }
        if (parse_lua_string(content, pos, str)) {
            if (!str.empty()) dst.insert(str);
        } else {
            ++pos;
        }
    }
}

// 解析旧 hide_words.lua / reduce_freq_words.lua / turn_down_words.lua:
// { ["词"] = { "code1", "code2", }, }
void parse_legacy_map_lua(const std::string & path,
                          std::map<std::string, std::set<std::string, std::less<>>, std::less<>> & dst) {
    std::string content = read_whole_file(path);
    if (content.empty()) return;
    size_t pos = content.find('{');
    if (pos == std::string::npos) return;
    ++pos;
    std::string key, val;
    while (pos < content.size()) {
        while (pos < content.size() && (std::isspace(static_cast<unsigned char>(content[pos])) || content[pos] == ','))
            ++pos;
        if (pos >= content.size() || content[pos] == '}') break;
        if (content[pos] == '-' && pos + 1 < content.size() && content[pos + 1] == '-') {
            auto nl = content.find('\n', pos);
            pos = (nl == std::string::npos) ? content.size() : nl + 1;
            continue;
        }
        if (content[pos] == '[') {
            ++pos;
            if (!parse_lua_string(content, pos, key)) { ++pos; continue; }
            auto rb = content.find(']', pos);
            if (rb == std::string::npos) break;
            pos = rb + 1;
            auto lb = content.find('{', pos);
            if (lb == std::string::npos) break;
            pos = lb + 1;
            auto & codes = dst[key];
            while (pos < content.size()) {
                while (pos < content.size() &&
                       (std::isspace(static_cast<unsigned char>(content[pos])) || content[pos] == ','))
                    ++pos;
                if (pos >= content.size() || content[pos] == '}') {
                    if (pos < content.size()) ++pos;
                    break;
                }
                if (parse_lua_string(content, pos, val)) {
                    if (!val.empty()) codes.insert(val);
                } else {
                    ++pos;
                }
            }
        } else {
            ++pos;
        }
    }
}

bool save_store_tsv(const std::string & tsv_path, const ColdWordTables & st) {
    if (tsv_path.empty()) return false;
    std::string out;
    for (const auto & w : st.drop_words) {
        out += "drop\t";
        out += w;
        out.push_back('\n');
    }
    for (const auto & kv : st.hide_words) {
        for (const auto & code : kv.second) {
            out += "hide\t";
            out += kv.first;
            out.push_back('\t');
            out += code;
            out.push_back('\n');
        }
    }
    for (const auto & kv : st.reduce_words) {
        for (const auto & code : kv.second) {
            out += "reduce\t";
            out += kv.first;
            out.push_back('\t');
            out += code;
            out.push_back('\n');
        }
    }
    for (const auto & kv : st.pin_words) {
        for (const auto & word : kv.second) {
            out += "pin\t";
            out += word;
            out.push_back('\t');
            out += kv.first;
            out.push_back('\n');
        }
    }
    return write_file_atomic(tsv_path, out);
}

void load_store_tsv(const std::string & tsv_path, ColdWordTables & st) {
    std::vector<std::string> lines;
    if (!logic::read_lines(tsv_path, lines)) return;
    for (auto & line : lines) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        auto t1 = line.find('\t');
        if (t1 == std::string::npos) continue;
        std::string_view kind(line.data(), t1);
        auto t2 = line.find('\t', t1 + 1);
        if (kind == "drop") {
            std::string word = (t2 == std::string::npos) ? line.substr(t1 + 1) : line.substr(t1 + 1, t2 - t1 - 1);
            if (!word.empty()) st.drop_words.insert(std::move(word));
        } else if (kind == "pin" && t2 != std::string::npos) {
            std::string word = line.substr(t1 + 1, t2 - t1 - 1);
            std::string code = line.substr(t2 + 1);
            if (!word.empty() && !code.empty()) {
                auto & v = st.pin_words[std::move(code)];
                if (std::find(v.begin(), v.end(), word) == v.end()) v.push_back(std::move(word));
            }
        } else if ((kind == "hide" || kind == "reduce") && t2 != std::string::npos) {
            std::string word = line.substr(t1 + 1, t2 - t1 - 1);
            std::string code = line.substr(t2 + 1);
            if (!word.empty()) {
                if (kind == "hide") st.hide_words[std::move(word)].insert(std::move(code));
                else st.reduce_words[std::move(word)].insert(std::move(code));
            }
        }
    }
}

// 从磁盘读出一份新表；文件不存在时尝试从旧 lua/cold_word_drop/*.lua 导入一次（旧文件不动）。调用方持 file_mu
TablesPtr load_or_migrate(const ColdWordStore & store) {
    auto st = std::make_shared<ColdWordTables>();
    if (store.tsv_path.empty()) return st;
    if (logic::file_exists(store.tsv_path)) {
        load_store_tsv(store.tsv_path, *st);
        return st;
    }
    std::string legacy_dir = join_path(store.user_dir, "lua/cold_word_drop");
    std::string drop_lua = join_path(legacy_dir, "drop_words.lua");
    std::string hide_lua = join_path(legacy_dir, "hide_words.lua");
    std::string turn_lua = join_path(legacy_dir, "turn_down_words.lua");
    std::string red_lua = join_path(legacy_dir, "reduce_freq_words.lua");

    bool any_legacy = false;
    if (logic::file_exists(drop_lua)) {
        parse_legacy_drop_lua(drop_lua, st->drop_words);
        any_legacy = true;
    }
    if (logic::file_exists(hide_lua)) {
        parse_legacy_map_lua(hide_lua, st->hide_words);
        any_legacy = true;
    }
    if (logic::file_exists(turn_lua)) {
        parse_legacy_map_lua(turn_lua, st->reduce_words);
        any_legacy = true;
    } else if (logic::file_exists(red_lua)) {
        parse_legacy_map_lua(red_lua, st->reduce_words);
        any_legacy = true;
    }
    if (any_legacy) save_store_tsv(store.tsv_path, *st);
    return st;
}

std::mutex & store_registry_mutex() {
    static std::mutex m;
    return m;
}

std::shared_ptr<ColdWordStore> get_or_load_store(const std::string & user_dir, bool force_reload) {
    std::shared_ptr<ColdWordStore> st;
    {
        std::lock_guard<std::mutex> lk(store_registry_mutex());
        static std::unordered_map<std::string, std::weak_ptr<ColdWordStore>> cache;
        if (!user_dir.empty()) {
            auto it = cache.find(user_dir);
            if (it != cache.end()) st = it->second.lock();
        }
        if (!st) {
            st = std::make_shared<ColdWordStore>();
            st->user_dir = user_dir;
            if (!user_dir.empty()) {
                st->tsv_path = join_path(user_dir, "suzu/cold_word_drop.tsv");
                cache[user_dir] = st;
            }
        }
    }
    if (force_reload || !st->loaded()) {
        std::lock_guard<std::mutex> lk(st->file_mu);
        if (force_reload || !st->loaded()) st->publish(load_or_migrate(*st));
    }
    return st;
}

// 改表：持 file_mu 先从磁盘重读（别处刚写进文件的规则不被内存里的旧表覆盖），在副本上改，写盘后换上。
// fn 返回 false 表示没有改动。写盘失败时 keep_on_io_error 决定是否仍换上新表（快捷键删词：本次会话照样生效）
enum class MutateResult { Unchanged, Saved, IoError };
template <class Fn>
MutateResult mutate_store(ColdWordStore & store, Fn && fn, bool keep_on_io_error) {
    std::lock_guard<std::mutex> lk(store.file_mu);
    TablesPtr base = store.tsv_path.empty() ? store.snapshot() : load_or_migrate(store);
    auto next = std::make_shared<ColdWordTables>(*base);
    if (!fn(*next)) {
        store.publish(base);
        return MutateResult::Unchanged;
    }
    const bool saved = save_store_tsv(store.tsv_path, *next);
    if (saved || keep_on_io_error) store.publish(std::move(next));
    else store.publish(base);
    return saved ? MutateResult::Saved : MutateResult::IoError;
}

// ------------------------------------------------------------------ Filter
class ColdWordDropFilter final : public pipeline::Filter {
public:
    const char * name() const override { return "cold_word_drop.filter"; }

    void configure(pipeline::ToolHost & host) override {
        auto & s = host.session();
        word_reduce_idx_ = s.config().get_int("cold_word_reduce/idx").value_or(4);
        if (word_reduce_idx_ < 1) word_reduce_idx_ = 1;
        store_ = get_or_load_store(s.user_dir(), /*force_reload=*/true);
        deferred_.reserve(static_cast<size_t>(cap()));
    }

    bool active(const pipeline::InputView &) override {
        return store_ && !store_->snapshot()->empty();
    }

    void reset(const pipeline::InputView & in) override {
        input_compact_ = in.input_compact;
        remaining_head_ = std::max(0, word_reduce_idx_ - 1);
        deferred_.clear();
        pins_ = nullptr;
        pin_found_.clear();
        pin_others_.clear();
        tables_ = store_ ? store_->snapshot() : nullptr;   // 整轮候选只读这份快照；pins_ 指向它里面
        if (tables_) {
            auto it = tables_->pin_words.find(in.segment_or_input());
            if (it != tables_->pin_words.end() && !it->second.empty()) {
                pins_ = &it->second;
                pin_found_.resize(pins_->size());
            }
        }
    }

    void push(pipeline::Item && it, pipeline::Sink & out) override {
        if (!pins_) {
            push_cold(std::move(it), out);
            return;
        }
        // 置顶：攒到置顶词都出现（或攒满上限）再按置顶顺序先输出它们
        if (it.origin != pipeline::Origin::Derived) {
            std::string_view word = strip_spaces(it.base_text(), word_buf_);
            for (size_t i = 0; i < pins_->size(); i++) {
                if (!pin_found_[i] && (*pins_)[i] == word) {
                    pin_found_[i] = std::make_unique<pipeline::Item>(std::move(it));
                    if (std::all_of(pin_found_.begin(), pin_found_.end(), [](const auto & p) { return p != nullptr; }))
                        flush_pins(out);
                    return;
                }
            }
        }
        pin_others_.push_back(std::move(it));
        if (static_cast<int>(pin_others_.size()) >= cap()) flush_pins(out);
    }

    void flush(pipeline::Sink & out) override {
        if (pins_) flush_pins(out);
        for (auto & d : deferred_) out.push(std::move(d));
        deferred_.clear();
    }

    int cap() const override { return 32; }

private:
    void flush_pins(pipeline::Sink & out) {
        pins_ = nullptr;
        for (auto & p : pin_found_) {
            if (!p) continue;
            p->cand.pinned = true;   // AI 重排据此把置顶词固定在最前面
            out.push(std::move(*p));
        }
        pin_found_.clear();
        for (auto & o : pin_others_) push_cold(std::move(o), out);
        pin_others_.clear();
    }

    void push_cold(pipeline::Item && it, pipeline::Sink & out) {
        if (!tables_) {
            out.push(std::move(it));
            return;
        }
        // 派生候选按 base_text() 判定，跟随原候选一起隐藏/删除/降频
        std::string_view word = strip_spaces(it.base_text(), word_buf_);
        std::string_view code = it.cand.preedit.empty()
                                    ? input_compact_
                                    : strip_spaces(it.cand.preedit, code_buf_);

        if (remaining_head_ > 0) {
            if (tables_->is_reduce(word, code)) {
                it.cand.not_before = word_reduce_idx_ - 1;   // 重排之后照样不早于这个位次
                if (static_cast<int>(deferred_.size()) < cap()) {
                    deferred_.push_back(std::move(it));
                    return;
                }
                // 超过缓存上限直接放行，保证有界惰性
                out.push(std::move(it));
                return;
            }
            if (tables_->is_drop(word) || tables_->is_hide(word, code)) {
                return;
            }
            out.push(std::move(it));
            --remaining_head_;
            if (remaining_head_ == 0 && !deferred_.empty()) {
                for (auto & d : deferred_) out.push(std::move(d));
                deferred_.clear();
            }
            return;
        }

        // 前 idx-1 个已输出且暂存降频词已放行，后续直接单次透传（跳过 drop / hide）
        if (tables_->is_drop(word) || tables_->is_hide(word, code)) {
            return;
        }
        out.push(std::move(it));
    }

    int word_reduce_idx_ = 4;
    std::shared_ptr<ColdWordStore> store_;
    TablesPtr tables_;
    std::string_view input_compact_;
    int remaining_head_ = 3;
    std::vector<pipeline::Item> deferred_;
    const std::vector<std::string> * pins_ = nullptr;
    std::vector<std::unique_ptr<pipeline::Item>> pin_found_;
    std::vector<pipeline::Item> pin_others_;
    std::string word_buf_;
    std::string code_buf_;
};

// ------------------------------------------------------------------ Processor
class ColdWordDropProcessor final : public pipeline::Processor {
public:
    const char * name() const override { return "cold_word_drop.processor"; }

    void configure(pipeline::ToolHost & host) override {
        auto & s = host.session();
        auto & cfg = s.config();
        store_ = get_or_load_store(s.user_dir(), /*force_reload=*/true);

        std::string drop_str = cfg.get_string("key_binder/drop_cand").value_or("Control+d");
        std::string hide_str = cfg.get_string("key_binder/hide_cand").value_or("Control+x");
        auto turn_down = cfg.get_string("key_binder/turn_down_cand");
        std::string reduce_str = turn_down ? *turn_down
                                           : cfg.get_string("key_binder/reduce_freq_cand").value_or("Control+j");

        drop_key_ = parse_key_spec(drop_str);
        hide_key_ = parse_key_spec(hide_str);
        reduce_key_ = parse_key_spec(reduce_str);
        pin_key_ = parse_key_spec(cfg.get_string("key_binder/pin_cand").value_or("Control+t"));
    }

    pipeline::KeyResult process(const pipeline::KeyEvent & key, const pipeline::InputView & in,
                                pipeline::ToolHost & host) override {
        if (key.release()) return pipeline::KeyResult::Noop;
        int action = 0;  // 1=drop, 2=hide, 3=reduce, 4=pin
        if (drop_key_.matches(key)) action = 1;
        else if (hide_key_.matches(key)) action = 2;
        else if (reduce_key_.matches(key)) action = 3;
        else if (pin_key_.matches(key)) action = 4;
        return apply(action, in, host);
    }

    void keys(bool highlighted, std::vector<pipeline::KeyEvent> & out) const override {
        if (!highlighted || !store_) return;
        for (const KeySpec * k : {&drop_key_, &hide_key_, &reduce_key_, &pin_key_}) if (k->valid) out.push_back({k->keycode, k->mask});
    }

    // 动作名：drop、hide、reduce、pin，与快捷键 key_binder/*_cand 一一对应
    pipeline::KeyResult action(std::string_view name, const pipeline::InputView & in, pipeline::ToolHost & host) override {
        int action = 0;
        if (name == "drop") action = 1;
        else if (name == "hide") action = 2;
        else if (name == "reduce") action = 3;
        else if (name == "pin") action = 4;
        return apply(action, in, host);
    }

private:
    pipeline::KeyResult apply(int action, const pipeline::InputView & in, pipeline::ToolHost & host) {
        if (action == 0) return pipeline::KeyResult::Noop;

        const pipeline::Item * hl = host.highlighted();
        if (!hl || !store_) return pipeline::KeyResult::Noop;

        std::string_view word_sv = strip_spaces(hl->base_text(), word_buf_);
        std::string_view code_sv = hl->cand.preedit.empty()
                                       ? in.input_compact
                                       : strip_spaces(hl->cand.preedit, code_buf_);
        if (word_sv.empty()) return pipeline::KeyResult::Noop;

        std::string word(word_sv);
        std::string code(code_sv);
        const std::string input(in.segment_or_input());
        if (action == 4 && input.empty()) return pipeline::KeyResult::Noop;
        mutate_store(*store_, [&](ColdWordTables & t) {
            if (action == 1) {
                t.drop_words.insert(word);
            } else if (action == 2) {
                t.hide_words[word].insert(code);
            } else if (action == 4) {
                // 置顶按输入码记（与过滤器查找一致）；已置顶的再按一次取消
                auto & v = t.pin_words[input];
                auto pos = std::find(v.begin(), v.end(), word);
                if (pos != v.end()) {
                    v.erase(pos);
                    if (v.empty()) t.pin_words.erase(input);
                } else {
                    v.insert(v.begin(), word);
                    // 置顶的词不再隐藏、降频（同一输入码下）
                    for (auto * m : {&t.hide_words, &t.reduce_words}) {
                        auto mi = m->find(word);
                        if (mi == m->end()) continue;
                        mi->second.erase(code);
                        mi->second.erase(input);
                        if (mi->second.empty()) m->erase(mi);
                    }
                }
            } else {
                t.reduce_words[word].insert(code);
            }
            return true;
        }, /*keep_on_io_error=*/true);
        host.refresh();
        return pipeline::KeyResult::Accepted;
    }

    std::shared_ptr<ColdWordStore> store_;
    KeySpec drop_key_;
    KeySpec hide_key_;
    KeySpec reduce_key_;
    KeySpec pin_key_;
    std::string word_buf_;
    std::string code_buf_;
};

}  // namespace

std::unique_ptr<pipeline::Filter> make_cold_word_drop_filter() {
    return std::make_unique<ColdWordDropFilter>();
}

std::unique_ptr<pipeline::Processor> make_cold_word_drop_processor() {
    return std::make_unique<ColdWordDropProcessor>();
}

ColdWordCheck make_cold_word_check(const std::string & user_dir) {
    std::shared_ptr<ColdWordStore> st = get_or_load_store(user_dir, /*force_reload=*/false);
    return [st](std::string_view word, std::string_view code) {
        std::string wb, cb;
        const std::string_view w = strip_spaces(word, wb);
        const std::string_view c = strip_spaces(code, cb);
        const TablesPtr t = st->snapshot();
        return t->is_drop(w) || t->is_hide(w, c);
    };
}

void drop_cold_generated(std::vector<pipeline::Entry> & list, const ColdWordCheck & check,
                         std::string_view input_compact) {
    if (!check) return;
    list.erase(std::remove_if(list.begin(), list.end(),
                              [&](const pipeline::Entry & e) {
                                  if (e.origin != pipeline::Origin::Suzu || e.menu_index >= 0) return false;
                                  const std::string & word = e.genuine.empty() ? e.cand.text : e.genuine;
                                  const std::string_view code =
                                      e.cand.preedit.empty() ? input_compact : std::string_view(e.cand.preedit);
                                  return check(word, code);
                              }),
               list.end());
}

std::vector<std::string> list_cold_dropped_words(const std::string & user_dir) {
    std::vector<std::string> out;
    if (user_dir.empty()) return out;
    const TablesPtr t = get_or_load_store(user_dir, /*force_reload=*/false)->snapshot();
    out.assign(t->drop_words.begin(), t->drop_words.end());
    return out;
}

ColdDropRestoreStatus restore_cold_dropped_word(const std::string & user_dir, const std::string & word) {
    if (user_dir.empty() || word.empty()) return ColdDropRestoreStatus::AlreadyRestored;
    auto st = get_or_load_store(user_dir, /*force_reload=*/false);
    const MutateResult r = mutate_store(*st, [&](ColdWordTables & t) { return t.drop_words.erase(word) > 0; },
                                        /*keep_on_io_error=*/false);
    if (r == MutateResult::Unchanged) return ColdDropRestoreStatus::AlreadyRestored;
    return r == MutateResult::Saved ? ColdDropRestoreStatus::Ok : ColdDropRestoreStatus::IoError;
}

void update_cold_word_file(const std::string & user_dir, const std::function<bool()> & write) {
    if (user_dir.empty()) {
        write();
        return;
    }
    auto st = get_or_load_store(user_dir, /*force_reload=*/false);
    std::lock_guard<std::mutex> lk(st->file_mu);
    if (write()) st->publish(load_or_migrate(*st));
}

void reload_cold_word_store(const std::string & user_dir) {
    if (!user_dir.empty()) get_or_load_store(user_dir, /*force_reload=*/true);
}

}  // namespace suzu::addons
