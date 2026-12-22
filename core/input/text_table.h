// 只读的文字表：键 → 若干个值，支持精确查找与前缀查找。英文、拆字、简繁、Emoji 都用它。编译、映射与缓存见 section_file.h
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

#include "input/section_file.h"

namespace suzu::input {

class TextTable {
public:
    struct Range {
        uint32_t begin = 0, end = 0;
        bool empty() const { return begin >= end; }
    };

    // 同一个键的值按 weight 降序，相同的按加入顺序；键与值都相同的只留一份
    class Builder {
    public:
        void add(std::string_view key, std::string_view value, int32_t weight = 0);
        size_t size() const { return items_.size(); }
        std::shared_ptr<const TextTable> build();
    private:
        struct Item { uint32_t at; uint16_t key, value; int32_t weight; };
        PageVector<Item> items_;
        PageVector<char> pool_;
    };
    static const SectionFile::Format & format();
    static std::shared_ptr<const TextTable> open(const std::string & path);
    bool write(const std::string & path) const { return file_->write(path); }
    bool mapped() const { return file_->mapped(); }
    size_t bytes() const { return file_->bytes(); }

    Range all() const { return {0, n_}; }
    Range prefix(std::string_view key) const { return narrow(all(), 0, key); }
    Range equal(std::string_view key) const { return exact(prefix(key), key.size()); }
    // r 里的键前 known 个字节都相同；再接 more
    Range narrow(Range r, size_t known, std::string_view more) const;
    Range exact(Range r, size_t length) const;   // r 里恰好 length 个字节的键（排在最前）

    std::string_view key(uint32_t i) const { return slice(key_off_, keys_, n_keys_, i); }
    std::string_view value(uint32_t i) const { return slice(val_off_, vals_, n_vals_, i); }
    int32_t weight(uint32_t i) const { return i < n_ ? weight_[i] : 0; }

private:
    bool attach(std::unique_ptr<SectionFile> file);
    std::string_view slice(const uint32_t * off, const char * text, uint32_t size, uint32_t i) const {   // 越界时为空
        if (i >= n_ || off[i] > off[i + 1] || off[i + 1] > size) return {};
        return {text + off[i], off[i + 1] - off[i]};
    }
    std::unique_ptr<SectionFile> file_;
    uint32_t n_ = 0, n_keys_ = 0, n_vals_ = 0;
    const uint32_t * key_off_ = nullptr, * val_off_ = nullptr;
    const char * keys_ = nullptr, * vals_ = nullptr;
    const int32_t * weight_ = nullptr;
};

}  // namespace suzu::input
