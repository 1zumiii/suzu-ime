// 只读映射一个文件，以及直接向系统申请内存页
#pragma once
#include <cstddef>
#include <new>
#include <string>
#include <vector>

namespace suzu::input {

class MappedFile {
public:
    MappedFile() = default;
    MappedFile(const MappedFile &) = delete;
    MappedFile & operator=(const MappedFile &) = delete;
    ~MappedFile();
    bool open(const std::string & path);   // 只调用一次；空文件算失败
    const char * data() const { return data_; }
    size_t size() const { return size_; }

private:
    const char * data_ = nullptr;
    size_t size_ = 0;
#ifdef _WIN32
    void * file_ = nullptr, * section_ = nullptr;
#endif
};

void * alloc_pages(size_t bytes);           // 失败时返回空
void free_pages(void * p, size_t bytes);

// 只在编译词典时用的大数组：普通分配器会把释放的大块留着不还，输入法是常驻进程，等于一直占着
template <class T>
struct PageAllocator {
    using value_type = T;
    PageAllocator() = default;
    template <class U>
    PageAllocator(const PageAllocator<U> &) {}
    T * allocate(size_t n) {
        void * p = n > size_t(-1) / sizeof(T) ? nullptr : alloc_pages(n * sizeof(T));
        if (!p) throw std::bad_alloc();
        return static_cast<T *>(p);
    }
    void deallocate(T * p, size_t n) { free_pages(p, n * sizeof(T)); }
    friend bool operator==(const PageAllocator &, const PageAllocator &) { return true; }
    friend bool operator!=(const PageAllocator &, const PageAllocator &) { return false; }
};
template <class T>
using PageVector = std::vector<T, PageAllocator<T>>;

}  // namespace suzu::input
