#include "logic/select_info.h"

#include "logic/clock.h"

namespace suzu::logic {

namespace {
constexpr int64_t kFreshSec = 10;
}

std::optional<Selection> resolve_selection(const SelectQuery & q, const std::shared_ptr<SelectInfo> & info,
                                           const std::string & tag) {
    if (q.cand) {
        Selection s;
        s.text = q.cand->text;
        s.type = q.cand->type;
        s.input = q.input;
        s.sel = q.selected_index + 1;
        s.whole = q.cand->end - q.cand->start >= q.input.size();
        if (info && info->input == q.input) s.info = info;
        return s;
    }
    if (!info || info->used.count(tag) || info->input.empty()) return std::nullopt;
    if (now_sec() - info->t > kFreshSec) return std::nullopt;
    if (!q.last_commit || q.last_commit->text.empty()) return std::nullopt;
    std::string text = q.last_commit->text;
    int pos = 0;
    auto it = info->f.find(text);
    if (it != info->f.end()) {
        pos = it->second;
    } else {
        // 多段选词的最后一段：上屏的是前几段与这一段拼起来的文字，取能作为结尾的最长候选
        const std::string * best = nullptr;
        for (const auto & w : info->f_order) {
            if (w.size() < text.size() && text.compare(text.size() - w.size(), w.size(), w) == 0 &&
                (!best || w.size() > best->size())) {
                best = &w;
                pos = info->f.at(w);
            }
        }
        if (best) text = *best;
    }
    if (pos == 0) return std::nullopt;
    info->used.insert(tag);
    Selection s;
    s.text = text;
    s.type = q.last_commit->type;
    s.input = info->input;
    s.sel = pos;
    s.info = info;
    s.whole = text == q.last_commit->text;
    s.filled = true;
    return s;
}

}  // namespace suzu::logic
