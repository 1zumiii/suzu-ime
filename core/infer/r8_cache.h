#pragma once

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <intrin.h>
#include <atomic>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace suzu {

// Only the synchronous model loader opts in. Cloned contexts retain the same
// mappings through the model's shared deleter, including after a hot swap.
struct R8Cache {
    using Digest = std::array<unsigned char, 32>;
    using Owners = std::vector<std::shared_ptr<void>>;
    std::shared_ptr<Owners> owners = std::make_shared<Owners>();
    inline static thread_local R8Cache * current = nullptr;
    // 加载器把张量直接从模型的只读文件映射交给重排
    inline static thread_local bool source_mapped = false;
    R8Cache * previous = current;
    bool previous_mapped = source_mapped;
    std::filesystem::path dir;

    explicit R8Cache(bool enabled, const std::string & model_path = "", bool mapped = false) {
        (void)model_path;
        current = nullptr;
        source_mapped = enabled && mapped;
        if (!enabled) return;
#if defined(_WIN32)
        // 每个用户自己的 %LOCALAPPDATA%，与模型目录分开，便于一处清理
        if (const wchar_t * env_dir = _wgetenv(L"SUZU_R8_CACHE_DIR"); env_dir && *env_dir) {
            dir = env_dir;
        } else if (const wchar_t * local = _wgetenv(L"LOCALAPPDATA"); local && *local) {
            dir = std::filesystem::path(local) / L"Suzu" / L"cache" / L"r8-v2";
        } else {
            return;
        }
        if (!dir.is_absolute()) return;
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (ec || !std::filesystem::is_directory(std::filesystem::symlink_status(dir, ec)) || ec) return;
#else
        const char * env_dir = std::getenv("SUZU_R8_CACHE_DIR");
        if (env_dir && *env_dir == '/') {
            dir = env_dir;
        } else {
#ifdef __APPLE__
            const char * home = std::getenv("HOME");
            if (!home || *home != '/') return;
            dir = std::filesystem::path(home) / "Library/Caches/izumiii.suzu.inputmethod.Suzu/r8-v2";
#else
            if (model_path.empty()) return;
            auto parent = std::filesystem::path(model_path).parent_path();
            if (parent.empty()) return;
            dir = parent / ".r8-v2";
#endif
        }
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        struct stat st;
        if (ec || lstat(dir.c_str(), &st) || !S_ISDIR(st.st_mode) || st.st_uid != geteuid() ||
            chmod(dir.c_str(), 0700)) return;
#endif
        trim();
        current = this;
    }
    ~R8Cache() {
        current = previous;
        source_mapped = previous_mapped;
    }

    // 重排后原始数据不再需要，把它的映射页移出本进程。映射是共享只读的文件页，
    // 之后再读（输出层与 token_embd 共用同一段字节）会从文件重新换入。
    static void release_source(const void * data, size_t bytes) {
#if defined(_WIN32)
        (void)data;
        (void)bytes;
#else
        if (!source_mapped || !bytes) return;
        static const uintptr_t page = static_cast<uintptr_t>(sysconf(_SC_PAGESIZE));
        const uintptr_t begin = (reinterpret_cast<uintptr_t>(data) + page - 1) & ~(page - 1);
        const uintptr_t end = (reinterpret_cast<uintptr_t>(data) + bytes) & ~(page - 1);
        if (end <= begin) return;
        void * p = reinterpret_cast<void *>(begin);
#ifdef __APPLE__
        // macOS 的 madvise（DONTNEED、PAGEOUT）不减文件映射的驻留页，MS_INVALIDATE 才会
        msync(p, end - begin, MS_INVALIDATE);
#else
        // Linux 的 MS_INVALIDATE 不动页表，DONTNEED 解除映射，页仍在页缓存里
        madvise(p, end - begin, MADV_DONTNEED);
#endif
#endif
    }
    R8Cache(const R8Cache &) = delete;
    R8Cache & operator=(const R8Cache &) = delete;

    static Digest digest(const void * data, size_t size) {
        Digest d{};
        // 4-lane 256-bit non-cryptographic integrity digest (~15 GB/s on arm64).
        auto mix = [](uint64_t a, uint64_t b) -> uint64_t {
#if defined(_MSC_VER) && !defined(__clang__)
            uint64_t hi;
            const uint64_t lo = _umul128(a, b, &hi);
            return lo ^ hi;
#else
            __uint128_t r = static_cast<__uint128_t>(a) * b;
            return static_cast<uint64_t>(r) ^ static_cast<uint64_t>(r >> 64);
#endif
        };
        constexpr uint64_t k0 = 0xa0761d6478bd642full, k1 = 0xe7037ed1a0b428dbull;
        constexpr uint64_t k2 = 0x8ebc6af09c88c6e3ull, k3 = 0x589965cc75374cc3ull;
        uint64_t s0 = k0 ^ size, s1 = k1 ^ size, s2 = k2 ^ size, s3 = k3 ^ size;
        const auto * p = static_cast<const unsigned char *>(data);
        size_t n = size;
        while (n >= 32) {
            uint64_t v0, v1, v2, v3;
            std::memcpy(&v0, p, 8);
            std::memcpy(&v1, p + 8, 8);
            std::memcpy(&v2, p + 16, 8);
            std::memcpy(&v3, p + 24, 8);
            s0 = mix(s0 ^ v0, k0);
            s1 = mix(s1 ^ v1, k1);
            s2 = mix(s2 ^ v2, k2);
            s3 = mix(s3 ^ v3, k3);
            p += 32;
            n -= 32;
        }
        uint64_t tail[4] = {};
        if (n) std::memcpy(tail, p, n);
        s0 = mix(s0 ^ tail[0], k0 ^ s3);
        s1 = mix(s1 ^ tail[1], k1 ^ s0);
        s2 = mix(s2 ^ tail[2], k2 ^ s1);
        s3 = mix(s3 ^ tail[3], k3 ^ s2);
        s0 = mix(s0 ^ size, s2 ^ k1);
        s1 = mix(s1 ^ size, s3 ^ k2);
        s2 = mix(s2 ^ size, s0 ^ k3);
        s3 = mix(s3 ^ size, s1 ^ k0);
        std::memcpy(d.data(), &s0, 8);
        std::memcpy(d.data() + 8, &s1, 8);
        std::memcpy(d.data() + 16, &s2, 8);
        std::memcpy(d.data() + 24, &s3, 8);
        return d;
    }

    // File names include the row width because the same bytes can have different shapes.
    // Use a new directory version whenever the packed layout changes.
    template<class Pack>
    std::shared_ptr<void> get(const void * src, size_t bytes, int64_t width, Pack pack) {
        return get(src, bytes, width, bytes, pack);
    }
    // For layouts whose packed size differs from the source; width must carry a tag unique to the layout.
    template<class Pack>
    std::shared_ptr<void> get(const void * src, size_t src_bytes, int64_t width, size_t bytes, Pack pack) {
        if (!src_bytes || !bytes || bytes > 64 * 1024 * 1024) return {};
        std::string name;
        for (auto b : digest(src, src_bytes)) {
            constexpr char hex[] = "0123456789abcdef";
            name += hex[b >> 4];
            name += hex[b & 15];
        }
        name += "-" + std::to_string(width) + ".r8";
        if (auto mapped = read_file(name, bytes)) return mapped;

        // Never write through a file mapping. ENOSPC must fall back to heap repacking.
        std::vector<unsigned char> buf(bytes);
        pack(buf.data());
        auto sum = checksum(name, buf.data(), bytes);
#if defined(_WIN32)
        static std::atomic<unsigned> seq{0};
        const auto tmp = dir / (".tmp." + std::to_string(GetCurrentProcessId()) + "." + std::to_string(seq++));
        HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return {};
        bool ok = write_all(h, buf.data(), bytes) && write_all(h, sum.data(), sum.size());
        if (!CloseHandle(h) || !ok || !MoveFileExW(tmp.c_str(), (dir / name).c_str(), MOVEFILE_REPLACE_EXISTING)) {
            DeleteFileW(tmp.c_str());
            // 另一个进程可能已写好同名文件并正在映射（映射中的文件不能替换），直接读它
            return read_file(name, bytes);
        }
#else
        std::string tmp = (dir / ".tmp.XXXXXX").string();
        int fd = mkstemp(tmp.data());
        if (fd < 0) return {};
        bool ok = write_all(fd, buf.data(), bytes) && write_all(fd, sum.data(), sum.size());
        if (close(fd) || !ok || rename(tmp.c_str(), (dir / name).c_str())) {
            unlink(tmp.c_str());
            return {};
        }
#endif
        return read_file(name, bytes);
    }

private:
    // Bind the checksum to the source digest and width as well as the packed bytes.
    Digest checksum(std::string name, const void * data, size_t bytes) const {
        const auto sum = digest(data, bytes);
        name.append(reinterpret_cast<const char *>(sum.data()), sum.size());
        return digest(name.data(), name.size());
    }

#if defined(_WIN32)
    static bool write_all(HANDLE h, const unsigned char * p, size_t n) {
        while (n) {
            DWORD done = 0;
            const DWORD chunk = static_cast<DWORD>(std::min<size_t>(n, size_t(1) << 30));
            if (!WriteFile(h, p, chunk, &done, nullptr) || done == 0) return false;
            p += done;
            n -= done;
        }
        return true;
    }

    std::shared_ptr<void> read_file(const std::string & name, size_t bytes) const {
        const size_t len = bytes + sizeof(Digest);
        HANDLE h = CreateFileW((dir / name).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (h == INVALID_HANDLE_VALUE) return {};
        void * p = nullptr;
        LARGE_INTEGER size{};
        BY_HANDLE_FILE_INFORMATION info{};
        if (GetFileSizeEx(h, &size) && size.QuadPart == static_cast<LONGLONG>(len) &&
            GetFileInformationByHandle(h, &info) && !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            if (HANDLE m = CreateFileMappingW(h, nullptr, PAGE_READONLY, 0, 0, nullptr)) {
                p = MapViewOfFile(m, FILE_MAP_READ, 0, 0, len);
                CloseHandle(m);   // 视图仍持有映射
            }
        }
        CloseHandle(h);
        if (!p) return {};
        std::shared_ptr<void> owner(p, [](void * ptr) { UnmapViewOfFile(ptr); });
        auto sum = checksum(name, p, bytes);
        if (!std::equal(sum.begin(), sum.end(), static_cast<unsigned char *>(p) + bytes)) return {};
        return owner;
    }
#else
    static bool write_all(int fd, const unsigned char * p, size_t n) {
        while (n) {
            ssize_t done = write(fd, p, n);
            if (done < 0 && errno == EINTR) continue;
            if (done <= 0) return false;
            p += done;
            n -= done;
        }
        return true;
    }

    std::shared_ptr<void> read_file(const std::string & name, size_t bytes) const {
        int fd = open((dir / name).c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        if (fd < 0) return {};
        struct stat st;
        const size_t len = bytes + sizeof(Digest);
        void * p = MAP_FAILED;
        if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_uid == geteuid() && st.st_size == (off_t)len)
            p = mmap(nullptr, len, PROT_READ, MAP_PRIVATE, fd, 0);
        close(fd);
        if (p == MAP_FAILED) return {};
        std::shared_ptr<void> owner(p, [len](void * ptr) { munmap(ptr, len); });
        auto sum = checksum(name, p, bytes);
        if (!std::equal(sum.begin(), sum.end(), static_cast<unsigned char *>(p) + bytes)) return {};
        return owner;
    }

#endif

    // Drop old model revisions on subsequent loads. Unlinking leaves live mappings intact.
    void trim() const {
        namespace fs = std::filesystem;
        struct Entry { fs::file_time_type time; fs::path path; uintmax_t size; };
        std::vector<Entry> files;
        uintmax_t total = 0;
        std::error_code ec;
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            auto name = it->path().filename().string();
            if (name.size() < 69 || name.find_first_not_of("0123456789abcdef") != 64 ||
                name[64] != '-' || name.find_first_not_of("0123456789", 65) != name.size() - 3 ||
                it->path().extension() != ".r8" || !fs::is_regular_file(it->symlink_status(ec))) continue;
            auto size = it->file_size(ec);
            if (ec) return;
            auto time = it->last_write_time(ec);
            if (ec) return;
            files.push_back({time, it->path(), size});
            total += size;
        }
        std::sort(files.begin(), files.end(), [](const Entry & a, const Entry & b) { return a.time < b.time; });
        for (auto & f : files) {
            // 两个主模型加精排模型的重排文件可达约 270 MiB，避免重启时反复挤掉同组权重。
            if (total <= 320 * 1024 * 1024) break;
            if (fs::remove(f.path, ec)) total -= f.size;
        }
    }
};

} // namespace suzu
