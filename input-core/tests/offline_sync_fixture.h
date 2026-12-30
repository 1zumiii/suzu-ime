// 离线同步测试的场地：几台“设备”各用一个临时用户目录，经内存里的远端存储同步。不碰真实用户目录，不联网。
#pragma once

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "hollow/legacy_words.h"
#include "input/user_words.h"
#include "sync/bundle.h"
#include "sync/folder_sync.h"
#include "sync/habits_sync.h"
#include "sync/mapping_sync.h"
#include "sync/remote/transfer.h"

namespace offline_test {

namespace fs = std::filesystem;
namespace sy = suzu::input::sync;
namespace rm = suzu::input::sync::remote;
using suzu::input::UserWords;
using suzu::input::WordKey;

inline int g_failed = 0, g_checks = 0;
inline const char * g_case = "";
inline fs::path g_root;

#define CHECK(cond)                                                                                            \
    do {                                                                                                       \
        offline_test::g_checks++;                                                                              \
        if (!(cond)) {                                                                                         \
            offline_test::g_failed++;                                                                          \
            std::fprintf(stderr, "FAIL [%s] %s:%d: %s\n", offline_test::g_case, __FILE__, __LINE__, #cond);    \
        }                                                                                                      \
    } while (0)

#define CHECK_EQ(a, b)                                                                                         \
    do {                                                                                                       \
        offline_test::g_checks++;                                                                              \
        const auto va_ = (a);                                                                                  \
        const auto vb_ = (b);                                                                                  \
        if (!(va_ == vb_)) {                                                                                   \
            offline_test::g_failed++;                                                                          \
            std::ostringstream o_;                                                                             \
            o_ << va_ << " != " << vb_;                                                                        \
            std::fprintf(stderr, "FAIL [%s] %s:%d: %s == %s (%s)\n", offline_test::g_case, __FILE__, __LINE__, #a, #b, o_.str().c_str()); \
        }                                                                                                      \
    } while (0)

inline fs::path fresh_dir(const std::string & name) {
    const fs::path p = g_root / name;
    fs::remove_all(p);
    fs::create_directories(p);
    return p;
}

inline std::string slurp(const fs::path & p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream o;
    o << in.rdbuf();
    return o.str();
}

inline void spit(const fs::path & p, const std::string & s) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << s;
}

// 内存里的远端。before 在每个请求之前调用，可以改动远端或让请求失败
struct Memory final : rm::Store {
    struct File { std::string data; int version = 0; };
    std::map<std::string, File> files;
    std::set<std::string> hidden;                 // 列表里漏掉的
    std::vector<std::string> log;                 // 例如 "put 名字"
    std::function<rm::Error(const std::string & op, const std::string & name)> before;
    std::function<rm::Error(const std::string & name)> after_put;   // 已写入，但返回错误
    int next = 0;

    rm::Error ask(const std::string & op, const std::string & name) {
        log.push_back(op + " " + name);
        const auto f = before;                    // 回调里可能把自己换掉
        return f ? f(op, name) : rm::Error::None;
    }
    void set(const std::string & name, const std::string & data) { files[name] = {data, ++next}; }
    int count(const std::string & op) const {
        return static_cast<int>(std::count_if(log.begin(), log.end(), [&](const auto & l) { return l.compare(0, op.size() + 1, op + " ") == 0; }));
    }

    rm::Result list(std::vector<rm::Entry> * out) override {
        if (const auto e = ask("list", ""); e != rm::Error::None) return {e, "test", 0};
        out->clear();
        for (const auto & [name, f] : files) if (!hidden.count(name)) out->push_back({name, std::to_string(f.version)});
        return {};
    }
    rm::Result get(const std::string & name, std::string * data) override {
        if (const auto e = ask("get", name); e != rm::Error::None) return {e, "test", 0};
        const auto it = files.find(name);
        if (it == files.end()) return {rm::Error::NotFound, "test", 0};
        *data = it->second.data;
        return {};
    }
    rm::Result put(const std::string & name, const std::string & data) override {
        if (const auto e = ask("put", name); e != rm::Error::None) return {e, "test", 0};
        set(name, data);
        if (after_put) if (const auto e = after_put(name); e != rm::Error::None) return {e, "test", 0};
        return {};
    }
    rm::Result remove(const std::string & name) override {
        if (const auto e = ask("remove", name); e != rm::Error::None) return {e, "test", 0};
        files.erase(name);
        return {};
    }
};

// 一台设备。词频用真的 UserWords，其余三类读写用户目录里的文件
class Device final : public sy::FolderHost, public rm::CorePort {
public:
    explicit Device(const std::string & name) : Device(name, fresh_dir(name)) {}
    Device(const std::string & name, const fs::path & dir) : name_(name), dir_(dir) {
        std::string err;
        CHECK(words_.open((dir_ / "suzu" / "user_words.tsv").u8string(), &err));
        reopen();
    }

    // 重新打开，相当于应用重启
    void reopen() {
        sync_.reset();
        sync_ = std::make_unique<sy::FolderSync>(dir_.u8string(), "", sy::FolderDevice{"sz-" + name_, name_, "macos"}, *this, gate,
                                                 [this](const std::string & e, const std::string & j) { if (on_event) on_event(e, j); });
    }
    sy::FolderSync & sync() { return *sync_; }
    const fs::path & dir() const { return dir_; }
    const std::string & name() const { return name_; }

    // ---- 用户在这台设备上做的事
    void type(const std::string & code, const std::string & text, int times = 1) { for (int i = 0; i < times; i++) words_.learn({code, text}, {}); }
    void forget(const std::string & code, const std::string & text) { CHECK(words_.forget(WordKey{code, text})); }
    void restore(const std::string & code, const std::string & text) { CHECK(words_.restore(WordKey{code, text})); }
    void cold(const std::string & lines) {        // 写整份词表。改动的先后由文件时间决定，隔开一点
        const fs::path p = dir_ / "suzu" / "cold_word_drop.tsv";
        spit(p, lines);
        fs::last_write_time(p, fs::file_time_type::clock::now() - std::chrono::seconds(1000 - ++clock_));
    }
    void recent(const std::string & line) { std::ofstream(dir_ / "recent_words.tsv", std::ios::app | std::ios::binary) << line << "\n"; }
    void mapping(const std::string & text) { spit(dir_ / "emoji_custom.txt", text); }

    int count(const std::string & code, const std::string & text) const { const auto * r = words_.find({code, text}); return r ? r->c : 0; }
    std::string cold() const { return slurp(dir_ / "suzu" / "cold_word_drop.tsv"); }
    std::string recent() const { return slurp(dir_ / "recent_words.tsv"); }
    std::string mapping() const { return slurp(dir_ / "emoji_custom.txt"); }
    UserWords & words() { return words_; }
    // 用户看得见的全部内容，用来比较各端是否一致
    std::string all() const {
        std::string s;
        words_.each([&](const WordKey & k, const UserWords::Record & r) { s += k.code + "/" + k.text + "=" + std::to_string(r.c) + "\n"; });
        // 映射里各个键的先后是本机自己的排法，不同步
        std::set<std::string> rows;
        std::istringstream in(mapping());
        for (std::string l; std::getline(in, l);) rows.insert(l);
        s += "|" + cold() + "|" + recent() + "|";
        for (const auto & l : rows) s += l + "\n";
        return s;
    }

    // ---- 同步
    rm::Outcome run(rm::Store & store, const sy::Task & task = {}) { return rm::run(store, *this, task, "server"); }
    std::string own() {
        sy::FolderState s;
        CHECK(sy::folder::load_state(state_file(), &s) == sy::folder::Loaded::Ok && s.cur);
        return s.cur ? s.cur->own() : std::string();
    }
    sy::FolderState state() const {
        sy::FolderState s;
        CHECK(sy::folder::load_state(state_file(), &s) == sy::folder::Loaded::Ok);
        return s;
    }
    fs::path state_file() const { return dir_ / "suzu_sync" / "offline" / "state.tsv"; }
    bool status_has(const std::string & part) { return sync_->status_json().find(part) != std::string::npos; }

    // FolderHost：与 Engine::exchange_words 相同
    bool exchange_words(const std::string * remote, std::string * before, std::string * after, uint64_t * tick, std::string * err) override {
        namespace ho = suzu::input::hollow;
        if (remote) {
            merges++;
            const auto in = ho::parse_snapshot(*remote, "");
            if (in.damaged) { *err = "对方的词频格式错误"; return false; }
            uint64_t latest = 0;
            for (const auto & e : in.entries) latest = std::max(latest, e.rec.t);
            if (before) *before = ho::write_snapshot(words_, "suzu", "suzu", "");
            words_.merge(in.entries, latest);
        } else if (before) {
            *before = ho::write_snapshot(words_, "suzu", "suzu", "");
        }
        if (after) *after = ho::write_snapshot(words_, "suzu", "suzu", "");
        if (tick) *tick = words_.tick();
        if (after && on_exchanged) on_exchanged();   // 刚放开词库的锁，用户接着打字
        return true;
    }

    // CorePort：都转成 JSON 再转回来，与跨进程时一样
    bool begin(const sy::Task & task, sy::Plan * out) override {
        sy::Task t;
        sy::Plan p;
        CHECK(sy::from_json(sy::to_json(task), &t));
        if (sync_->begin(t, &p) != sy::FolderSync::Status::Ok) return false;
        CHECK(sy::from_json(sy::to_json(p), out));
        return true;
    }
    sy::Step advance(uint64_t run, const sy::Report & report) override {
        sy::Report r;
        sy::Step s;
        CHECK(sy::from_json(sy::to_json(report), &r));
        CHECK(sy::from_json(sy::to_json(sync_->advance(run, r)), &s));
        return s;
    }
    void end(uint64_t run, const std::string & error) override { sync_->end(run, error); }

    std::shared_ptr<sy::SessionGate> gate = std::make_shared<sy::SessionGate>();
    std::function<void()> on_exchanged;
    std::function<void(const std::string &, const std::string &)> on_event;
    int merges = 0;                               // 并入过几次词频

private:
    const std::string name_;
    const fs::path dir_;
    UserWords words_;
    std::unique_ptr<sy::FolderSync> sync_;
    static inline int clock_ = 0;
};

inline sy::Bundle peek(const Device & d, const std::string & name, const std::string & data) {
    const auto s = d.state();
    std::string space, slot;
    sy::Bundle b;
    CHECK(sy::parse_bundle_name(name, &space, &slot));
    CHECK(sy::open_bundle(s.cur->key, slot, data, &b) == sy::Opened::Ok);
    return b;
}

}  // namespace offline_test
