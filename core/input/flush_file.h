// 把写好的临时文件刷到盘上，再改名换上去：断电后要么是旧的一份，要么是新的一份，不会剩下空文件。
#pragma once
#include <filesystem>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace suzu::input {

// 只有确定没写进去（磁盘满、读写错误）才返回 false。有的文件系统不支持刷盘，照常使用
inline bool flush_file(const std::filesystem::path & p) {
#ifdef _WIN32
    const HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return true;
    const bool ok = FlushFileBuffers(h) || GetLastError() != ERROR_DISK_FULL;
    CloseHandle(h);
    return ok;
#else
    const int fd = ::open(p.c_str(), O_RDWR | O_CLOEXEC);
    if (fd < 0) return true;
    bool ok = true;
#ifdef F_BARRIERFSYNC
    if (::fcntl(fd, F_BARRIERFSYNC) != 0)       // 保证数据先于改名落盘，比 F_FULLFSYNC 快得多
#endif
        ok = ::fsync(fd) == 0 || (errno != EIO && errno != ENOSPC && errno != EDQUOT);
    ::close(fd);
    return ok;
#endif
}

}  // namespace suzu::input
