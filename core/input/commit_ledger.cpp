#include "input/commit_ledger.h"

#include <algorithm>

namespace suzu::input {

namespace {
constexpr size_t kKeep = 32;                     // 各存储撤回时只在文件末尾几十行里找，不能攒得更多
}

int code_points(const std::string & s) {
    return static_cast<int>(std::count_if(s.begin(), s.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
}

void CommitLedger::add(uint64_t id, std::vector<int> pieces, int64_t now) {
    pieces.erase(std::remove_if(pieces.begin(), pieces.end(), [](int n) { return n <= 0; }), pieces.end());
    if (pieces.empty()) return;
    commits_.push_back({id, std::move(pieces)});
    if (commits_.size() > kKeep) commits_.erase(commits_.begin());
    at_ = now;
}

void CommitLedger::tail(int chars) {
    if (!commits_.empty()) commits_.back().tail += chars;
}

void CommitLedger::drop(uint64_t id) {
    commits_.erase(std::remove_if(commits_.begin(), commits_.end(), [&](const Commit & c) { return c.id == id; }), commits_.end());
}

std::vector<uint64_t> CommitLedger::edit(HostEdit kind, int count, int64_t now, int64_t limit) {
    std::vector<uint64_t> revoked;
    if (kind == HostEdit::Delete) return revoked;            // 光标前面没有变
    if (kind == HostEdit::Other || now - at_ > limit || limit <= 0) {
        clear();
        return revoked;
    }
    at_ = now;
    for (; count > 0 && !commits_.empty(); count--) {
        Commit & c = commits_.back();
        if (c.tail > 0) {
            c.tail = kind == HostEdit::Word ? 0 : c.tail - 1;
            continue;
        }
        if (!c.revoked) revoked.push_back(c.id);
        c.revoked = true;
        if (kind == HostEdit::Word || --c.pieces.back() == 0) c.pieces.pop_back();
        if (c.pieces.empty()) commits_.pop_back();
    }
    return revoked;
}

}  // namespace suzu::input
