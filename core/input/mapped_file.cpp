#include "input/mapped_file.h"

#include <filesystem>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace suzu::input {

#ifdef _WIN32
bool MappedFile::open(const std::string & path) {
    HANDLE f = CreateFileW(std::filesystem::u8path(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    file_ = f;
    LARGE_INTEGER n;
    if (!GetFileSizeEx(f, &n) || n.QuadPart <= 0) return false;
    section_ = CreateFileMappingW(f, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (!section_) return false;
    data_ = static_cast<const char *>(MapViewOfFile(section_, FILE_MAP_READ, 0, 0, 0));
    size_ = data_ ? static_cast<size_t>(n.QuadPart) : 0;
    return data_ != nullptr;
}
MappedFile::~MappedFile() {
    if (data_) UnmapViewOfFile(data_);
    if (section_) CloseHandle(section_);
    if (file_) CloseHandle(file_);
}
void * alloc_pages(size_t bytes) { return VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE); }
void free_pages(void * p, size_t) { VirtualFree(p, 0, MEM_RELEASE); }
#else
bool MappedFile::open(const std::string & path) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st {};
    void * p = MAP_FAILED;
    if (fstat(fd, &st) == 0 && st.st_size > 0)
        p = mmap(nullptr, static_cast<size_t>(st.st_size), PROT_READ, MAP_SHARED, fd, 0);
    ::close(fd);
    if (p == MAP_FAILED) return false;
    data_ = static_cast<const char *>(p);
    size_ = static_cast<size_t>(st.st_size);
    return true;
}
MappedFile::~MappedFile() { if (data_) munmap(const_cast<char *>(data_), size_); }
void * alloc_pages(size_t bytes) {
    void * p = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    return p == MAP_FAILED ? nullptr : p;
}
void free_pages(void * p, size_t bytes) { munmap(p, bytes); }
#endif

}  // namespace suzu::input
