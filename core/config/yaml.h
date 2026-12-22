// 方案配置用到的 YAML：块与流式的映射、列表，各种标量，锚点与别名。只读第一个文档。
// 不支持复杂键（“? ”），遇到时报错，不猜。
#pragma once
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace suzu::config {

struct Yaml;
using YamlPtr = std::shared_ptr<const Yaml>;
struct Yaml {
    enum Kind { Null, Scalar, List, Map } kind = Null;
    std::string text;
    std::vector<YamlPtr> list;
    std::vector<std::pair<std::string, YamlPtr>> map;   // 按出现次序；重复的键都保留
};

// 失败时返回空指针，*err 是“第 N 行：原因”。空文档是 Null
YamlPtr parse_yaml(std::string_view text, std::string * err);

}  // namespace suzu::config
