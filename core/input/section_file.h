// 预编译的只读数据文件：若干段定长元素的数组，映射后直接使用，内存由系统按需调入、随时可以回收。
// 文件是缓存，不是数据：格式版本或来源文件变了就重新编译，读不了也重新编译。只在本机生成和使用，按本机字节序存放。
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "input/mapped_file.h"

namespace suzu::input {

uint64_t hash64(const void * p, size_t n, uint64_t h = 0xcbf29ce484222325ull);

class SectionFile {
public:
    struct Format {
        uint32_t kind = 0, version = 0;     // version：改了布局或编译规则就加一
        std::vector<uint32_t> widths;       // 各段元素的字节数
    };
    struct Part { const void * data; size_t count; };

    static std::unique_ptr<SectionFile> make(const Format & f, const std::vector<Part> & parts);   // 留在内存里
    static std::unique_ptr<SectionFile> open(const std::string & path, const Format & f, std::string * err);
    bool write(const std::string & path) const;   // 先写临时文件再改名

    bool mapped() const { return map_ != nullptr; }
    size_t bytes() const { return size_; }
    uint32_t count(size_t section) const { return count_[section]; }
    template <class T>
    const T * at(size_t section) const { return reinterpret_cast<const T *>(data_ + at_[section]); }

private:
    bool attach(const char * data, size_t size, const Format & f, std::string * err);
    std::unique_ptr<MappedFile> map_;
    PageVector<uint64_t> owned_;            // 没有映射时的数据
    const char * data_ = nullptr;
    size_t size_ = 0;
    std::vector<uint32_t> count_;
    std::vector<uint64_t> at_;
};

// 缓存文件名带两个编号：来源是哪些（路径与编译条件）、它们现在的大小与修改时间。变了就换新文件，不改写别的进程正在映射的那份
struct CacheName {
    std::string dir, prefix, name;
    std::string path() const;
};
CacheName cache_name(const std::string & dir, const std::string & what, const SectionFile::Format & f,
                     const std::vector<std::string> & sources, uint64_t salt = 0);
// 安装前预建索引用：词库还在暂存目录 from 里，编号按装好后的目录 to 算，装好后就能直接用。
// 只在专门预建的进程里、开始读词库之前设一次
void set_source_alias(const std::string & from, const std::string & to);
bool make_cache_dir(const CacheName & c);
void drop_stale(const CacheName & c);       // 删同一组来源的旧文件；还被占用的下次再删

// 存在期间，记下本线程用到的缓存文件名
class CacheUse {
public:
    explicit CacheUse(std::vector<std::string> * names);
    ~CacheUse();
    CacheUse(const CacheUse &) = delete;
    CacheUse & operator=(const CacheUse &) = delete;
    static void note(const CacheName & c);
private:
    std::vector<std::string> * outer_;
};
void drop_unused(const std::string & dir, const std::vector<std::string> & used);   // 删掉 used 以外的缓存文件

// 有对得上的缓存就映射，没有就编译、写入并映射。写不了时用内存里的那份。open(路径) 与 build() 返回 shared_ptr<const T>
template <class T, class Open, class Build>
std::shared_ptr<const T> load_cached(const CacheName & c, Open && open, Build && build) {
    CacheUse::note(c);
    if (std::shared_ptr<const T> x = open(c.path())) return x;
    std::shared_ptr<const T> built = build();
    if (!built) return nullptr;
    make_cache_dir(c);
    built->write(c.path());                 // 写不进也再打开一次：可能是别的进程刚写好同一份并映射着，Windows 不允许覆盖
    std::shared_ptr<const T> x = open(c.path());
    if (!x) return built;
    drop_stale(c);
    return x;
}

}  // namespace suzu::input
