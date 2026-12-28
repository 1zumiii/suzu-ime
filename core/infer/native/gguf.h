// 只读地映射一个 GGUF 文件，解析键值与张量表。只认 Suzu 模型用到的类型，越界与溢出一律报错。
#pragma once

#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <string>

namespace suzu::nn {

class Gguf {
public:
    struct Tensor {
        int type = 0;            // 0 = F32，8 = Q8_0
        int64_t cols = 0;        // ne[0]
        int64_t rows = 1;        // ne[1]
        const void * data = nullptr;
        size_t bytes = 0;
    };
    static constexpr int kF32 = 0, kQ8 = 8;

    // 不接管 file 的所有权；映射建立后句柄可以关闭
    static std::unique_ptr<Gguf> open(FILE * file, std::string * err);
    ~Gguf();
    Gguf(const Gguf &) = delete;
    Gguf & operator=(const Gguf &) = delete;

    std::string str(const std::string & key) const;                    // 没有返回空串
    int64_t integer(const std::string & key, int64_t fallback) const;
    double real(const std::string & key, double fallback) const;
    const Tensor * tensor(const std::string & name) const;             // 没有返回空

private:
    Gguf() = default;
    bool parse(std::string * err);
    const unsigned char * data_ = nullptr;
    size_t size_ = 0;
    std::map<std::string, std::string> strs_;
    std::map<std::string, int64_t> ints_;
    std::map<std::string, double> reals_;
    std::map<std::string, Tensor> tensors_;
};

}  // namespace suzu::nn
