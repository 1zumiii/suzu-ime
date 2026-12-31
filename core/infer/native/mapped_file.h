// 只读文件内存映射封装（跨 macOS/POSIX 与 Windows），供权重加载器使用。
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

namespace suzu::nn {

class MappedFile {
public:
    MappedFile() = default;
    ~MappedFile();

    MappedFile(const MappedFile &) = delete;
    MappedFile & operator=(const MappedFile &) = delete;
    MappedFile(MappedFile && other) noexcept;
    MappedFile & operator=(MappedFile && other) noexcept;

    // 不接管 file 所有权；映射建立后调用方可以立即关闭 file，映射保持有效。
    static bool open(FILE * file, MappedFile & out, std::string * err);
    static bool open_path(const char * path, MappedFile & out, std::string * err);

    void reset();
    bool valid() const { return data_ != nullptr; }
    const uint8_t * data() const { return data_; }
    size_t size() const { return size_; }

private:
    const uint8_t * data_ = nullptr;
    size_t size_ = 0;
};

}  // namespace suzu::nn
