#include "infer/native/kernels.h"

#include <cstdlib>
#include <cstring>
#include <initializer_list>

namespace suzu::nn {

#if !defined(__x86_64__) && !defined(_M_X64) && !(defined(__aarch64__) && defined(__ARM_FEATURE_DOTPROD))
const Kernels * find_kernels(const char * name) { return std::strcmp(name, "scalar") ? nullptr : &kScalarKernels; }
#endif

const Kernels & best_kernels() {
    static const Kernels * const best = [] {
        if (const char * env = std::getenv("SUZU_KERNEL"))
            if (const Kernels * k = find_kernels(env)) return k;
        for (const char * n : {"avx512vnni", "avxvnni", "avx2", "i8mm", "neon"})
            if (const Kernels * k = find_kernels(n)) return k;
        return &kScalarKernels;
    }();
    return *best;
}

}  // namespace suzu::nn
