// 展平的方案配置：每行一个“路径=值”，列表项的路径以 /@序号 结尾，按原来的顺序排列。
// 由部署产物导出，运行时不需要 YAML 解析器。
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "logic/host.h"

namespace suzu::session {

class FlatConfig : public logic::ConfigReader {
public:
    static std::optional<FlatConfig> load(const std::string & path);
    static FlatConfig parse(std::string text);

    std::optional<bool> get_bool(const std::string & key) const override;
    std::optional<int> get_int(const std::string & key) const override;
    std::optional<double> get_double(const std::string & key) const override;
    std::optional<std::string> get_string(const std::string & key) const override;
    std::vector<std::string> get_list(const std::string & key) const override;
    std::vector<std::string> get_keys(const std::string & key) const override;
    std::vector<std::string> list_paths(const std::string & key) const;      // 列表各项的完整路径，项本身可以是一组键值

private:
    struct Line { uint32_t at, path, size; };   // 在 text_ 里的位置、路径长度、整行长度。先后次序就是 at 的大小
    std::string_view path(const Line & l) const { return std::string_view(text_).substr(l.at, l.path); }
    std::optional<std::string> value(std::string_view key) const;
    std::vector<std::string_view> children(const std::string & key) const;   // 下一级的名字，按出现次序

    std::string text_;
    std::vector<Line> lines_;                   // 按路径排序
};

}  // namespace suzu::session
