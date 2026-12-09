// 运行时设置覆盖层（三端共用）：监听用户目录下的 suzu_settings.yaml（桌面）与 suzu_rank.yaml（Android），
// 以及组合推理的 suzu_pleroma.yaml（只取 pleroma/ 开头的键）。
// 组件按版本号检查变化，无需重新部署即可热更新排序与输入参数。
#pragma once
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

#include "logic/host.h"

namespace suzu::logic {

class RuntimeOverrides {
public:
    struct Snapshot {
        uint64_t version = 0;
        std::unordered_map<std::string, std::string> values;
    };

    // 进程内写入设置或收到跨进程通知后调用：让下一次 refresh() 立即重读，无须等轮询间隔。
    static void notify_changed();

    // 检查覆盖文件是否有变化，返回单调递增的版本号。
    // 无通知且距上次检查不足轮询间隔时直接返回缓存版本号，零磁盘 I/O。
    uint64_t refresh(const std::string & user_dir, bool force = false);

    // 取当前覆盖快照（线程安全拷贝）
    Snapshot snapshot() const;

    // 查单个键的 JSON 标量表示（供 input-core suzu_core_config_get_json 叠加用）；未覆盖返回空
    std::optional<std::string> get_json(const std::string & user_dir, const std::string & key, bool force = false);

    // 解析 patch: 下扁平路径键（如 "llm_rerank/unified/top_gate": 1.5）为 {路径: 标量字符串}。
    // 仅识别设置页/脚本写出的扁平标量条目；嵌套映射、列表与流式写法会被忽略（公开给单测）。
    static std::unordered_map<std::string, std::string> parse_patch_yaml(const std::string & text);

    // 测试用：清空缓存状态
    void reset();

private:
    struct FileSig {
        bool exists = false;
        uintmax_t size = 0;
        int64_t mtime = 0;
        bool operator==(const FileSig & o) const {
            return exists == o.exists && size == o.size && mtime == o.mtime;
        }
        bool operator!=(const FileSig & o) const { return !(*this == o); }
    };

    mutable std::mutex mu_;
    std::string user_dir_;
    uint64_t version_ = 0;
    uint64_t seen_notify_ = 0;
    int64_t last_check_ms_ = 0;
    bool has_checked_ = false;
    FileSig sig_settings_;
    FileSig sig_rank_;
    FileSig sig_pleroma_;
    std::unordered_map<std::string, std::string> values_;
};

// 将 RuntimeOverrides 快照叠在基础 ConfigReader 之上的只读视图。
class OverlayConfigReader final : public ConfigReader {
public:
    OverlayConfigReader(const ConfigReader & base, RuntimeOverrides::Snapshot over)
        : base_(base), over_(std::move(over)) {}

    std::optional<bool> get_bool(const std::string & key) const override;
    std::optional<int> get_int(const std::string & key) const override;
    std::optional<double> get_double(const std::string & key) const override;
    std::optional<std::string> get_string(const std::string & key) const override;
    // 覆盖层只放标量；列表与映射照读方案
    std::vector<std::string> get_list(const std::string & key) const override { return base_.get_list(key); }
    std::vector<std::string> get_keys(const std::string & key) const override { return base_.get_keys(key); }

private:
    const ConfigReader & base_;
    RuntimeOverrides::Snapshot over_;
};

}  // namespace suzu::logic
