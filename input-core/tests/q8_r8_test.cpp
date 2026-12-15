// 对同一组权重分别走 R8 与 b11632 4×4 重排。额外四列只用于触发回退。
#include "ggml.h"
#include "ggml-alloc.h"
#include "ggml-backend.h"
#include "ggml-cpu.h"
#include "../../core/third_party/llama.cpp/suzu_r8_cache.h"
#include "../../core/third_party/llama.cpp/suzu_zero.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>

namespace {
bool used_r8 = false;

void test_memory(const char * scratch) {
    namespace fs = std::filesystem;
    // 故意让两端都不对齐，前后各留一个字节检查越界。
    std::vector<unsigned char> buf(4 * getpagesize(), 42);
    if (!suzu_zero_pages(buf.data() + 1, buf.size() - 2))
        std::memset(buf.data() + 1, 0, buf.size() - 2);
    GGML_ASSERT(buf.front() == 42 && buf.back() == 42);
    GGML_ASSERT(std::all_of(buf.begin() + 1, buf.end() - 1, [](auto b) { return b == 0; }));

    fs::create_directories(scratch);
    auto home = (fs::absolute(scratch) / "r8.XXXXXX").string();
    GGML_ASSERT(mkdtemp(home.data()) && !setenv("HOME", home.c_str(), 1));
    std::shared_ptr<void> live;
    {
        suzu::R8Cache cache(true);
        GGML_ASSERT(suzu::R8Cache::current == &cache);
        int packs = 0;
        auto load = [&](int width) {
            return cache.get(buf.data(), buf.size(), width, [&](void * out) {
                ++packs;
                std::memcpy(out, buf.data(), buf.size());
            });
        };
        GGML_ASSERT(load(32) && load(32) && packs == 1);
        auto file = fs::directory_iterator(cache.dir)->path();
        std::fstream(file, std::ios::in | std::ios::out | std::ios::binary).put('!');
        live = load(32);
        GGML_ASSERT(live && packs == 2 && std::memcmp(live.get(), buf.data(), buf.size()) == 0);
        GGML_ASSERT(load(64) && packs == 3);
        buf.front()++;
        GGML_ASSERT(load(32) && packs == 4);
        buf.front()--;
        fs::remove_all(home);
        GGML_ASSERT(!load(32)); // 目录不可用时回退
    }
    GGML_ASSERT(!suzu::R8Cache::current && std::memcmp(live.get(), buf.data(), buf.size()) == 0);

    // 释放只读文件映射的页后再读，内容从文件换回
    const auto src = fs::absolute(scratch) / "r8-source.bin";
    std::ofstream(src, std::ios::binary).write(reinterpret_cast<const char *>(buf.data()), buf.size());
    int fd = open(src.c_str(), O_RDONLY);
    GGML_ASSERT(fd >= 0);
    void * map = mmap(nullptr, buf.size(), PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    GGML_ASSERT(map != MAP_FAILED);
    {
        suzu::R8Cache cache(true, "", true);
        GGML_ASSERT(suzu::R8Cache::source_mapped);
        suzu::R8Cache::release_source(static_cast<char *>(map) + 1, buf.size() - 2);
    }
    GGML_ASSERT(!suzu::R8Cache::source_mapped && std::memcmp(map, buf.data(), buf.size()) == 0);
    munmap(map, buf.size());
    fs::remove(src);
}

ggml_backend_buffer_type_t repack_buffer(ggml_backend_t backend) {
    auto dev = ggml_backend_get_device(backend);
    auto get = reinterpret_cast<ggml_backend_dev_get_extra_bufts_t>(
        ggml_backend_reg_get_proc_address(ggml_backend_dev_backend_reg(dev), "ggml_backend_dev_get_extra_bufts"));
    if (!get) return nullptr;
    for (auto p = get(dev); p && *p; ++p) {
        if (std::strcmp(ggml_backend_buft_name(*p), "CPU_REPACK") == 0) return *p;
    }
    return nullptr;
}

std::vector<float> multiply(ggml_backend_t cpu, ggml_backend_buffer_type_t buffer,
                            int k, int cols, int rows, const void * weights) {
    const ggml_init_params params{16 * ggml_tensor_overhead() + ggml_graph_overhead(), nullptr, true};
    auto wc = ggml_init(params);
    auto w = ggml_new_tensor_2d(wc, GGML_TYPE_Q8_0, k, cols);
    auto wb = ggml_backend_alloc_ctx_tensors_from_buft(wc, buffer);
    used_r8 = false;
    ggml_backend_tensor_set(w, weights, 0, ggml_nbytes(w));
    GGML_ASSERT(used_r8 == (cols % 8 == 0));

    // R8 读带间距的视图，原版读连续副本。偶数行再分成两层。
    auto ctx = ggml_init(params);
    const int pitch = used_r8 ? k + 1 : k;
    const int planes = used_r8 && rows % 2 == 0 ? 2 : 1;
    auto storage = ggml_new_tensor_2d(ctx, GGML_TYPE_F32, pitch, rows);
    auto x = ggml_view_3d(ctx, storage, k, rows / planes, planes, storage->nb[1], storage->nb[1] * (rows / planes), 0);
    auto y = ggml_mul_mat(ctx, w, x);
    auto graph = ggml_new_graph(ctx);
    ggml_build_forward_expand(graph, y);
    auto data = ggml_backend_alloc_ctx_tensors(ctx, cpu);
    std::vector<float> input(pitch * rows);
    for (int r = 0; r < rows; ++r) {
        if (r == 3) continue;
        for (int j = 0; j < k; ++j) input[r * pitch + j] = std::sin(float(r * k + j) * 0.17f);
    }
    ggml_backend_tensor_set(storage, input.data(), 0, ggml_nbytes(storage));
    GGML_ASSERT(ggml_backend_graph_compute(cpu, graph) == GGML_STATUS_SUCCESS);
    std::vector<float> result(cols * rows);
    ggml_backend_tensor_get(y, result.data(), 0, ggml_nbytes(y));
    ggml_backend_buffer_free(data);
    ggml_backend_buffer_free(wb);
    ggml_free(ctx);
    ggml_free(wc);
    return result;
}
} // namespace

int main(int argc, char ** argv) {
    GGML_ASSERT(argc == 2);
    test_memory(argv[1]);
    ggml_log_set([](ggml_log_level, const char * msg, void *) {
        if (std::strstr(msg, "with suzu_q8_r8")) used_r8 = true;
    }, nullptr);
    auto cpu = ggml_backend_cpu_init();
    auto buffer = repack_buffer(cpu);
    GGML_ASSERT(buffer);
    for (int k : {32, 768, 3072}) {
        const int cols = k == 32 ? 8 : 40;
        std::vector<float> w(k * (cols + 4));
        for (size_t i = 0; i < w.size(); ++i) w[i] = std::cos(float(i) * 0.013f);
        std::vector<uint8_t> packed(ggml_row_size(GGML_TYPE_Q8_0, k) * (cols + 4));
        ggml_quantize_chunk(GGML_TYPE_Q8_0, w.data(), packed.data(), 0, cols + 4, k, nullptr);
        for (int rows : {1, 2, 3, 4, 5, 6, 7, 8, 17, 32}) {
            ggml_backend_cpu_set_n_threads(cpu, rows == 1 ? 1 : 3);
            const auto got = multiply(cpu, buffer, k, cols, rows, packed.data());
            const auto ref = multiply(cpu, buffer, k, cols + 4, rows, packed.data());
            for (int r = 0; r < rows; ++r) {
                if (!std::equal(got.begin() + r * cols, got.begin() + (r + 1) * cols, ref.begin() + r * (cols + 4))) {
                    std::fprintf(stderr, "Q8 mismatch: k=%d cols=%d rows=%d row=%d\n", k, cols, rows, r);
                    return 1;
                }
            }
        }
    }
    ggml_backend_free(cpu);
}
