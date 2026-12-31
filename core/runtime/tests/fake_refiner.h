// 测试用的精排模型：把读入的编号原样记下来，分数只由记忆内容和候选决定。
#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "model/refiner.h"

namespace refine_test {

struct FakeLog {
    std::vector<int> memory;            // 当前记忆
    std::string ever;                   // 读过的全部文字
    int scored = 0, clears = 0, saves = 0, loads = 0;
    bool fail = false;                  // 下一次 score 失败
    std::map<std::string, double> bonus;   // 候选文字 → 固定分；没有的按记忆算
};

class FakeRefiner : public suzu::Refiner {
public:
    explicit FakeRefiner(std::shared_ptr<FakeLog> log) : log_(std::move(log)) {}

    int id(std::string_view ch) const override {
        if (ch == "龘") return kUnknown;
        const auto it = ids_.find(std::string(ch));
        if (it != ids_.end()) return it->second;
        const int n = (int)pieces_.size() + 4;
        ids_.emplace(std::string(ch), n);
        pieces_.emplace_back(ch);
        return n;
    }
    void clear() override { log_->memory.clear(); log_->clears++; undo_ = 0; }
    long size() const override { return (long)log_->memory.size(); }
    int undoable() const override { return undo_; }
    bool rewind(int n) override {
        if (n > undo_) return false;
        log_->memory.resize(log_->memory.size() - (size_t)n);
        undo_ -= n;
        return true;
    }
    bool score(const std::vector<int> & ids, const std::vector<std::vector<int>> & words, std::vector<double> * out) override {
        for (int i : ids) {
            log_->memory.push_back(i);
            log_->ever += text(i);
            undo_ = undo_ < 48 ? undo_ + 1 : 33;
        }
        if (log_->fail) { log_->fail = false; return false; }
        if (!words.empty()) log_->scored++;
        if (out) out->clear();
        for (const auto & w : words) {
            std::string s;
            for (int i : w) s += text(i);
            const auto it = log_->bonus.find(s);
            out->push_back(it != log_->bonus.end() ? it->second : -1.0 - 0.01 * (double)(log_->memory.size() % 7));
        }
        return true;
    }
    struct Snap : Snapshot { std::vector<int> memory; };
    std::unique_ptr<Snapshot> save() override {
        auto s = std::make_unique<Snap>();
        s->memory = log_->memory;
        undo_ = 0;
        log_->saves++;
        return s;
    }
    bool load(const Snapshot & s) override {
        log_->memory = static_cast<const Snap &>(s).memory;
        undo_ = 0;
        log_->loads++;
        return true;
    }
    void set_abort(const std::atomic<bool> *, std::atomic<uint64_t> *) override {}

    // 记忆还原成文字，段首记为 |
    std::string memory() const {
        std::string s;
        for (int i : log_->memory) s += text(i);
        return s;
    }

private:
    std::string text(int i) const {
        if (i == kStart) return "|";
        return i >= 4 && (size_t)i - 4 < pieces_.size() ? pieces_[(size_t)i - 4] : "?";
    }
    std::shared_ptr<FakeLog> log_;
    int undo_ = 0;
    mutable std::map<std::string, int> ids_;
    mutable std::vector<std::string> pieces_;
};

}  // namespace refine_test
