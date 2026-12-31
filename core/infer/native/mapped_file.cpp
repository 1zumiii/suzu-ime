#include "infer/native/mapped_file.h"

#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <io.h>
#include <windows.h>
#include <vector>
#else
#include <sys/mman.h>
#include <sys/stat.h>
#endif

namespace suzu::nn {

namespace {

FILE * open_utf8_read(const char * path) {
#if defined(_WIN32)
    const int wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, nullptr, 0);
    if (wlen <= 0) return std::fopen(path, "rb");
    std::vector<wchar_t> wpath(static_cast<size_t>(wlen));
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wpath.data(), wlen) <= 0) {
        return std::fopen(path, "rb");
    }
    FILE * f = nullptr;
    if (_wfopen_s(&f, wpath.data(), L"rb") != 0) return nullptr;
    return f;
#else
    return std::fopen(path, "rb");
#endif
}

}  // namespace

MappedFile::~MappedFile() {
    reset();
}

MappedFile::MappedFile(MappedFile && other) noexcept
    : data_(std::exchange(other.data_, nullptr)),
      size_(std::exchange(other.size_, 0)) {}

MappedFile & MappedFile::operator=(MappedFile && other) noexcept {
    if (this != &other) {
        reset();
        data_ = std::exchange(other.data_, nullptr);
        size_ = std::exchange(other.size_, 0);
    }
    return *this;
}

void MappedFile::reset() {
    if (!data_) return;
#if defined(_WIN32)
    UnmapViewOfFile(data_);
#else
    munmap(const_cast<uint8_t *>(data_), size_);
#endif
    data_ = nullptr;
    size_ = 0;
}

bool MappedFile::open(FILE * file, MappedFile & out, std::string * err) {
    out.reset();
    if (!file) {
        if (err) *err = "null file handle";
        return false;
    }
#if defined(_WIN32)
    HANDLE h = reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(file)));
    LARGE_INTEGER sz{};
    if (h != INVALID_HANDLE_VALUE && GetFileSizeEx(h, &sz) && sz.QuadPart > 0) {
        if (HANDLE m = CreateFileMappingW(h, nullptr, PAGE_READONLY, 0, 0, nullptr)) {
            out.data_ = static_cast<const uint8_t *>(MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0));
            CloseHandle(m);
        }
        if (out.data_) out.size_ = static_cast<size_t>(sz.QuadPart);
    }
#else
    struct stat st{};
    if (fstat(fileno(file), &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
        void * p = mmap(nullptr, static_cast<size_t>(st.st_size), PROT_READ, MAP_SHARED, fileno(file), 0);
        if (p != MAP_FAILED) {
            out.data_ = static_cast<const uint8_t *>(p);
            out.size_ = static_cast<size_t>(st.st_size);
        }
    }
#endif
    if (!out.data_) {
        if (err) *err = "cannot map file";
        return false;
    }
    return true;
}

bool MappedFile::open_path(const char * path, MappedFile & out, std::string * err) {
    out.reset();
    if (!path || !*path) {
        if (err) *err = "empty path";
        return false;
    }
    FILE * f = open_utf8_read(path);
    if (!f) {
        if (err) *err = "cannot open file";
        return false;
    }
    const bool ok = open(f, out, err);
    std::fclose(f);
    return ok;
}

}  // namespace suzu::nn
