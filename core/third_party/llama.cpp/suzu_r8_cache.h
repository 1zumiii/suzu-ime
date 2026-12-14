#pragma once

#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>
#endif
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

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
    R8Cache * previous = current;
    std::filesystem::path dir;

    explicit R8Cache(bool enabled, const std::string & model_path = "") {
        (void)model_path;
        current = nullptr;
        if (!enabled) return;
        const char * env_dir = std::getenv("SUZU_R8_CACHE_DIR");
        if (env_dir && *env_dir == '/') {
            dir = env_dir;
        } else {
#ifdef __APPLE__
            const char * home = std::getenv("HOME");
            if (!home || *home != '/') return;
            dir = std::filesystem::path(home) / "Library/Caches/izumiii.suzu.inputmethod.Suzu/r8-v1";
#else
            if (model_path.empty()) return;
            auto parent = std::filesystem::path(model_path).parent_path();
            if (parent.empty()) return;
            dir = parent / ".r8-v1";
#endif
        }
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        struct stat st;
        if (ec || lstat(dir.c_str(), &st) || !S_ISDIR(st.st_mode) || st.st_uid != geteuid() ||
            chmod(dir.c_str(), 0700)) return;
        trim();
        current = this;
    }
    ~R8Cache() { current = previous; }
    R8Cache(const R8Cache &) = delete;
    R8Cache & operator=(const R8Cache &) = delete;

    static Digest digest(const void * data, size_t size) {
        Digest d{};
#ifdef __APPLE__
        CC_SHA256(data, static_cast<CC_LONG>(size), d.data());
#else
        // 4-lane 256-bit non-cryptographic integrity digest (~15 GB/s on arm64).
        auto mix = [](uint64_t a, uint64_t b) -> uint64_t {
            __uint128_t r = static_cast<__uint128_t>(a) * b;
            return static_cast<uint64_t>(r) ^ static_cast<uint64_t>(r >> 64);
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
#endif
        return d;
    }

    // File names include the row width because the same bytes can have different shapes.
    // Use a new directory version whenever the packed layout changes.
    template<class Pack>
    std::shared_ptr<void> get(const void * src, size_t bytes, int64_t width, Pack pack) {
        if (!bytes || bytes > 64 * 1024 * 1024) return {};
        std::string name;
        for (auto b : digest(src, bytes)) {
            constexpr char hex[] = "0123456789abcdef";
            name += hex[b >> 4];
            name += hex[b & 15];
        }
        name += "-" + std::to_string(width) + ".r8";
        if (auto mapped = read_file(name, bytes)) return mapped;

        // Never write through a file mapping. ENOSPC must fall back to heap repacking.
        std::string tmp = (dir / ".tmp.XXXXXX").string();
        int fd = mkstemp(tmp.data());
        if (fd < 0) return {};
        std::vector<unsigned char> buf(bytes);
        pack(buf.data());
        auto sum = checksum(name, buf.data(), bytes);
        bool ok = write_all(fd, buf.data(), bytes) && write_all(fd, sum.data(), sum.size());
        if (close(fd) || !ok || rename(tmp.c_str(), (dir / name).c_str())) {
            unlink(tmp.c_str());
            return {};
        }
        return read_file(name, bytes);
    }

private:
    // Bind the checksum to the source digest and width as well as the packed bytes.
    Digest checksum(std::string name, const void * data, size_t bytes) const {
        const auto sum = digest(data, bytes);
        name.append(reinterpret_cast<const char *>(sum.data()), sum.size());
        return digest(name.data(), name.size());
    }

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
            if (total <= 256 * 1024 * 1024) break;
            if (fs::remove(f.path, ec)) total -= f.size;
        }
    }
};

} // namespace suzu
