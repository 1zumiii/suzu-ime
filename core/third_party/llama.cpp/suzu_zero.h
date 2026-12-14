#pragma once

#include <sys/mman.h>
#include <unistd.h>
#include <cstdint>
#include <cstring>

// Keep untouched CPU KV pages demand-zero without reducing the context window.
// Never advise pages shared with the allocator or neighbouring allocations.
inline bool suzu_zero_pages(void * data, size_t size) {
#if defined(MADV_ZERO)
    constexpr int advice = MADV_ZERO;
#elif defined(__linux__) && defined(MADV_DONTNEED)
    constexpr int advice = MADV_DONTNEED;
#else
    (void)data;
    (void)size;
    return false;
#endif
#if defined(MADV_ZERO) || (defined(__linux__) && defined(MADV_DONTNEED))
    const size_t page = getpagesize();
    if (size < 2 * page) return false;
    auto * p = static_cast<unsigned char *>(data);
    const size_t head = (page - reinterpret_cast<uintptr_t>(p) % page) % page;
    const size_t body = (size - head) / page * page;
    if (madvise(p + head, body, advice) != 0) return false;
    std::memset(p, 0, head);
    std::memset(p + head + body, 0, size - head - body);
    return true;
#endif
}
