// 用户词：学习、撤回、删除、恢复，以及按读音查找。
// 存为一个只追加的文本文件，每行是一条词的完整状态加校验，后写的覆盖先写的，所以重放和断电都不会多算。
// 计数与衰减沿用 Rime 用户词典的语义（c 次数，负数为已删除；d 衰减后的热度；t 最近一次的时刻），便于迁移。
// 不加锁：由持有它的核心在同一线程上调用。
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace suzu::input {

struct WordKey {
    std::string code, text;   // code：音节以空格分隔
    bool operator<(const WordKey & o) const { return code != o.code ? code < o.code : text < o.text; }
};

class UserWords {
public:
    UserWords() = default;
    UserWords(const UserWords &) = delete;
    UserWords & operator=(const UserWords &) = delete;
    ~UserWords() { save(); }

    struct Record { int32_t c = 0; double d = 0; uint64_t t = 0; };
    // 一次学习改动过的词的原状，用来撤回
    struct Undo {
        struct Item { WordKey key; bool existed; Record before, after; };
        std::vector<Item> items;
    };

    // path 为空时只存在内存里。文件不可用（读不了，或是更新的版本写的）时返回 false：仍可读写，但不落盘，也不动原文件。
    // 有坏行时先把原文件另存为 .damaged，再用读得出的部分
    bool open(const std::string & path, std::string * err);
    bool persistent() const { return !path_.empty(); }
    // 学到的都已写进文件。磁盘满、没有权限等写不进去时为 false，内容留在内存里，以后每次改动和退出时再整份重写
    bool saved() const { return !unsaved_ && !unavailable_; }
    bool save();

    // whole 是整次上屏的词；parts 是它的各段，多字的段略微加热
    Undo learn(const WordKey & whole, const std::vector<WordKey> & parts);
    // 只留最近见过的 keep 条，删除记录另外都留着。多出一成才整理一次，免得每次上屏都重写文件
    void trim(size_t keep);
    void set_floor(double w) { floor_ = w; }     // 再久没用，权重也不低于它
    // 之后学到的都算在 day（形如 20261224）这天；day_of 由最近一次的时刻查是哪天，没有记过的为 0
    void on(int day);
    int day_of(uint64_t t) const;
    std::map<int, uint64_t> activity() const;    // 每天学了多少次，词后来被清理掉的也算
    void clear();                                // 全部清空，连同删除记录
    // 标成已删除，没有这条时补一条
    void ban(const WordKey & key);
    const Record * find(const WordKey & key) const { const auto it = words_.find(key); return it == words_.end() ? nullptr : &it->second; }
    void revert(const Undo & u);
    // 删除与恢复都让次数的绝对值加一，这样合并时较新的一次说了算。没有这条或已删除时返回 false
    bool forget(const WordKey & key) { return forget(std::vector<WordKey>{key}) == 1; }
    size_t forget(const std::vector<WordKey> & keys);   // 返回删掉几条，只写一次文件
    bool restore(const WordKey & key);

    // 并入另一份用户词（旧词库、别的设备的快照），tick 是那一份的时刻。同一个词取较大的次数与热度，次数相同时已删除的优先。
    // 重复合并次数不会多算，但隔一段时间再并入同一份旧快照会把已经冷下来的热度抬回去，由调用方避免
    struct Entry { WordKey key; Record rec; };
    void merge(const std::vector<Entry> & entries, uint64_t tick);
    uint64_t tick() const { return tick_; }
    template <class F> void each(F && f) const { for (const auto & [k, r] : words_) f(k, r); }

    int count(std::string_view text) const;     // 各读音次数之和
    size_t size() const { return words_.size(); }
    size_t skipped_lines() const { return skipped_; }

    // 有没有词的读音以 code 的全部音节开头
    bool has_prefix(const std::string & code) const;
    struct Hit { std::string text; double weight; };   // weight 为对数，与系统词同一口径
    void lookup(const std::string & code, std::vector<Hit> * out) const;
    // 编码以 head 开头的全部记录，已删除的也给（次数为负）。给码表的词用，那里的编码不分音节
    void starting(const std::string & head, const std::function<void(const WordKey &, const Record &, double weight)> & f) const;
    // 夹着字母的词的读音（短语才有，字母段以“/”开头）；text 从 from 起有没有它们的哪个字母段
    const std::set<std::string> & lettered() const { return lettered_; }
    bool lettered_in(const std::string & text, size_t from) const;
    // 以 head 开头的词里，紧接着的一段（到空格为止）有哪几种
    void next(const std::string & head, const std::function<void(const std::string &)> & f) const;
    // 读音以 code 的全部音节开头、比它更长的词
    void extend(const std::string & code, const std::function<void(const WordKey &, double weight)> & f) const;

private:
    double weight(const Record & r) const;
    double floor_ = -1e9;
    Record touch(const WordKey & key, int commits, Undo * u);
    void put(const WordKey & key, const Record & r);
    void erase(const WordKey & key);
    void note(const WordKey & key);
    void note_all();
    void append(const std::string & lines);
    bool compact(std::string * err);
    bool unsaved_ = false, unavailable_ = false;

    std::map<WordKey, Record> words_;
    std::set<std::string> lettered_, letters_;
    std::map<uint64_t, int> days_;               // 每天从哪个时刻起
    std::string path_;
    uint64_t tick_ = 0;
    size_t lines_ = 0, skipped_ = 0;
};

}  // namespace suzu::input
