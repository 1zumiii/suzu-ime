#include "input/text_table.h"

#include <algorithm>

namespace suzu::input {

namespace {
enum Section { kKeyOff, kKeys, kValOff, kVals, kWeight };
}

const SectionFile::Format & TextTable::format() {
    static const SectionFile::Format f{0x4c425454, 1, {4, 1, 4, 1, 4}};
    return f;
}

void TextTable::Builder::add(std::string_view key, std::string_view value, int32_t weight) {
    if (key.empty() || value.empty() || key.size() > 0xFFFF || value.size() > 0xFFFF) return;
    items_.push_back({static_cast<uint32_t>(pool_.size()), static_cast<uint16_t>(key.size()), static_cast<uint16_t>(value.size()), weight});
    pool_.insert(pool_.end(), key.begin(), key.end());
    pool_.insert(pool_.end(), value.begin(), value.end());
}

std::shared_ptr<const TextTable> TextTable::Builder::build() {
    const auto key = [&](const Item & i) { return std::string_view(pool_.data() + i.at, i.key); };
    const auto value = [&](const Item & i) { return std::string_view(pool_.data() + i.at + i.key, i.value); };
    std::sort(items_.begin(), items_.end(), [&](const Item & a, const Item & b) {
        const int c = key(a).compare(key(b));
        return c ? c < 0 : a.weight != b.weight ? a.weight > b.weight : a.at < b.at;
    });
    PageVector<uint32_t> key_off, val_off;
    PageVector<char> keys, vals;
    PageVector<int32_t> weights;
    size_t from = 0;                            // 当前这个键的第一项在 kept 里的位置
    PageVector<uint32_t> kept;
    for (uint32_t i = 0; i < items_.size(); i++) {
        const Item & it = items_[i];
        if (kept.empty() || key(items_[kept.back()]) != key(it)) from = kept.size();
        bool dup = false;
        for (size_t k = from; k < kept.size() && !dup; k++) dup = value(items_[kept[k]]) == value(it);
        if (dup) continue;
        kept.push_back(i);
        key_off.push_back(static_cast<uint32_t>(keys.size()));
        val_off.push_back(static_cast<uint32_t>(vals.size()));
        keys.insert(keys.end(), key(it).begin(), key(it).end());
        vals.insert(vals.end(), value(it).begin(), value(it).end());
        weights.push_back(it.weight);
    }
    key_off.push_back(static_cast<uint32_t>(keys.size()));
    val_off.push_back(static_cast<uint32_t>(vals.size()));
    std::shared_ptr<TextTable> x(new TextTable);
    return x->attach(SectionFile::make(format(), {{key_off.data(), key_off.size()}, {keys.data(), keys.size()}, {val_off.data(), val_off.size()},
                                                  {vals.data(), vals.size()}, {weights.data(), weights.size()}})) ? x : nullptr;
}

bool TextTable::attach(std::unique_ptr<SectionFile> file) {
    if (!file || !file->count(kKeyOff) || file->count(kValOff) != file->count(kKeyOff) || file->count(kWeight) + 1 != file->count(kKeyOff)) return false;
    file_ = std::move(file);
    n_ = file_->count(kWeight);
    n_keys_ = file_->count(kKeys);
    n_vals_ = file_->count(kVals);
    key_off_ = file_->at<uint32_t>(kKeyOff);
    val_off_ = file_->at<uint32_t>(kValOff);
    keys_ = file_->at<char>(kKeys);
    vals_ = file_->at<char>(kVals);
    weight_ = file_->at<int32_t>(kWeight);
    return true;
}

std::shared_ptr<const TextTable> TextTable::open(const std::string & path) {
    std::shared_ptr<TextTable> x(new TextTable);
    return x->attach(SectionFile::open(path, format(), nullptr)) ? x : nullptr;
}

TextTable::Range TextTable::narrow(Range r, size_t known, std::string_view more) const {
    r.end = std::min(r.end, n_);
    const auto part = [&](uint32_t i) { const auto k = key(i); return k.substr(std::min(known, k.size()), more.size()); };
    const auto bound = [&](uint32_t lo, uint32_t hi, bool after) {   // 第一个不小于（after：大于）more 的键
        while (lo < hi) {
            const uint32_t mid = lo + (hi - lo) / 2;
            const int c = part(mid).compare(more);
            if (c < 0 || (after && c == 0)) lo = mid + 1;
            else hi = mid;
        }
        return lo;
    };
    if (r.empty()) return {};
    const uint32_t b = bound(r.begin, r.end, false);
    return {b, bound(b, r.end, true)};
}

TextTable::Range TextTable::exact(Range r, size_t length) const {
    uint32_t lo = r.begin, hi = std::max(r.begin, std::min(r.end, n_));
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        if (key(mid).size() <= length) lo = mid + 1;
        else hi = mid;
    }
    return {r.begin, lo};
}

}  // namespace suzu::input
