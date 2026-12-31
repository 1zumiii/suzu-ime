// Suzu 原生权重格式（.suzuw v1.0）只读内存映射加载器。
// 仅解析固定二进制头、数字索引张量表与内嵌词表。
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "infer/native/mapped_file.h"

namespace suzu::nn {

class Suzuw {
public:
    static constexpr uint16_t kFormatMajor = 1;
    static constexpr uint16_t kFormatMinor = 0;
    static constexpr uint32_t kAlignment = 64;
    static constexpr uint32_t kGroupSize = 128;
    static constexpr uint32_t kVocabCount = 8192;
    static constexpr uint64_t kMaxFileSize = 256ull << 20;

    enum class Arch : uint16_t {
        kArch1 = 1,
        kArch2 = 2,
    };

    enum class Profile : uint16_t {
        kPack4 = 1,
        kPack8 = 2,
        kFull16 = 3,
    };

    enum class DType : uint8_t {
        kFp16 = 1,
        kQ8G128 = 2,
        kQ4G128 = 3,
    };

    // 指向只读映射区域的张量视图，生命周期与所属 Suzuw 对象绑定。
    struct TensorView {
        uint32_t id = 0;
        DType dtype = DType::kFp16;
        uint8_t ndim = 0;
        uint32_t shape[4] = {0, 0, 0, 0};
        uint64_t numel = 0;
        uint64_t data_offset = 0;
        const uint8_t * data = nullptr;
        size_t bytes = 0;

        size_t group_count() const {
            return dtype == DType::kFp16 ? 0 : static_cast<size_t>(numel / kGroupSize);
        }
        size_t scale_bytes() const {
            return group_count() * sizeof(uint16_t);
        }
        const uint8_t * scales() const {
            return dtype == DType::kFp16 ? nullptr : data;
        }
        const uint8_t * quantized() const {
            return dtype == DType::kFp16 ? nullptr : data + scale_bytes();
        }
    };

    // 不接管 file 所有权；映射建立后调用方可以关闭 file。
    static std::unique_ptr<Suzuw> open(FILE * file, std::string * err);
    static std::unique_ptr<Suzuw> open_path(const char * path, std::string * err);

    ~Suzuw() = default;
    Suzuw(const Suzuw &) = delete;
    Suzuw & operator=(const Suzuw &) = delete;

    uint16_t major() const { return major_; }
    uint16_t minor() const { return minor_; }
    Arch arch() const { return arch_; }
    Profile profile() const { return profile_; }
    size_t file_size() const { return mapping_.size(); }
    const std::array<uint8_t, 32> & sha256() const { return sha256_; }

    size_t tensor_count() const { return tensors_.size(); }
    const TensorView * tensor(uint32_t id) const {
        return id < tensors_.size() ? &tensors_[id] : nullptr;
    }

    size_t vocab_size() const { return vocab_offsets_.empty() ? 0 : vocab_offsets_.size() - 1; }
    std::string_view token(uint32_t id) const;

    // IEEE binary16 -> binary32 精确转换（含 subnormal）。
    static float fp16_to_f32(uint16_t h);

    // 将单个张量解码为 FP32（不修改映射内存）。
    static bool decode_to_f32(const TensorView & view, float * out, size_t out_count, std::string * err);

private:
    Suzuw() = default;
    bool parse(std::string * err);

    MappedFile mapping_;
    uint16_t major_ = 0;
    uint16_t minor_ = 0;
    Arch arch_ = Arch::kArch1;
    Profile profile_ = Profile::kPack4;
    std::array<uint8_t, 32> sha256_{};
    std::vector<TensorView> tensors_;
    std::vector<uint32_t> vocab_offsets_;
    const char * vocab_strings_ = nullptr;
    size_t vocab_strings_bytes_ = 0;
};

}  // namespace suzu::nn
