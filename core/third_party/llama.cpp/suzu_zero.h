#pragma once

// Keep untouched CPU KV pages demand-zero without reducing the context window (ime-191).
// llama.cpp clears every KV buffer once after allocating it, which commits and dirties all of its pages
// although most cells are never written. Included at the top of the build-tree copy of llama-kv-cache.cpp.

#include <cstdint>
#include <cstring>

#include "ggml-backend.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "ggml-alloc.h"
#include "ggml-backend-impl.h"
#include "ggml-cpu.h"

// Windows has no madvise. Heap blocks may be reused and are not guaranteed to be zero, so the KV buffer
// is taken from VirtualAlloc instead: freshly committed pages read as zero and stay out of the working set
// until written. The pointer of the last such buffer tells suzu_zero_pages that it may skip the clear.
inline thread_local void * suzu_kv_fresh = nullptr;

inline void suzu_kv_free(ggml_backend_buffer_t buf) {
    VirtualFree(buf->context, 0, MEM_RELEASE);
}

// Returns nullptr when the caller should use its usual allocation.
inline ggml_backend_buffer_t suzu_kv_alloc(ggml_context * ctx, ggml_backend_buffer_type_t buft) {
    suzu_kv_fresh = nullptr;
    if (buft != ggml_backend_cpu_buffer_type()) return nullptr;
    const size_t align = ggml_backend_buft_get_alignment(buft);
    size_t size = 0;
    for (ggml_tensor * t = ggml_get_first_tensor(ctx); t; t = ggml_get_next_tensor(ctx, t)) {
        if (t->data || t->view_src) continue;   // views get their data from their source below
        size += GGML_PAD(ggml_backend_buft_get_alloc_size(buft, t), align);
    }
    if (size == 0) return nullptr;
    void * mem = VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!mem) return nullptr;
    ggml_backend_buffer_t buf = ggml_backend_cpu_buffer_from_ptr(mem, size);
    if (!buf) {
        VirtualFree(mem, 0, MEM_RELEASE);
        return nullptr;
    }
    buf->iface.free_buffer = suzu_kv_free;   // from_ptr buffers do not own their memory; this one does
    ggml_backend_buffer_set_usage(buf, GGML_BACKEND_BUFFER_USAGE_ANY);
    ggml_tallocr talloc = ggml_tallocr_new(buf);
    // Same order as ggml_backend_alloc_ctx_tensors_from_buft: tensors first, then the views into them
    for (ggml_tensor * t = ggml_get_first_tensor(ctx); t; t = ggml_get_next_tensor(ctx, t)) {
        if (t->data || t->view_src) continue;
        if (ggml_tallocr_alloc(&talloc, t) != GGML_STATUS_SUCCESS) {
            ggml_backend_buffer_free(buf);
            return nullptr;
        }
    }
    for (ggml_tensor * t = ggml_get_first_tensor(ctx); t; t = ggml_get_next_tensor(ctx, t)) {
        if (t->view_src && !t->data && ggml_backend_view_init(t) != GGML_STATUS_SUCCESS) {
            ggml_backend_buffer_free(buf);
            return nullptr;
        }
    }
    suzu_kv_fresh = mem;
    return buf;
}

inline bool suzu_zero_pages(void * data, size_t) {
    const bool fresh = data && data == suzu_kv_fresh;
    suzu_kv_fresh = nullptr;
    return fresh;
}

#else
#include <sys/mman.h>
#include <unistd.h>

inline ggml_backend_buffer_t suzu_kv_alloc(ggml_context *, ggml_backend_buffer_type_t) { return nullptr; }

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
#endif
