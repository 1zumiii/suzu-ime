// 方案配置的合并：读 <用户目录>、<共享目录> 里的 *.yaml，处理 __include、__patch、__append、__merge、列表位置记号、
// import_preset 和 *.custom.yaml，规则与 librime 1.18 的部署一致。结果展平成 session::FlatConfig 的写法。
// 几毫秒算完，不写任何文件；读过（以及找过但没有）的文件都记下来，供调用方发现变化。
#pragma once
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace suzu::config {

struct Source {
    std::string path;
    int64_t size = -1, time = 0;          // 不存在时 size 为 -1
    bool operator==(const Source & o) const { return path == o.path && size == o.size && time == o.time; }
};
Source stat_source(const std::string & path);
bool changed(const std::vector<Source> & sources);

class Loader {
public:
    explicit Loader(std::vector<std::string> dirs);   // 先找排在前面的目录
    ~Loader();

    // id 是不带 .yaml 的文件名，例如 rime_ice.schema、default。主文件读不了时为空，*err 为原因。
    // 引用的其他文件读不了、补丁套不上时跳过那一处继续，原因记在 problems() 里
    // yaml 非空时另给一份合并后的 YAML
    std::optional<std::string> flat(const std::string & id, std::string * err, std::string * yaml = nullptr);

    const std::vector<Source> & sources() const { return sources_; }
    const std::vector<std::string> & problems() const { return problems_; }

private:
    friend class Compiler;
    std::vector<std::string> dirs_;
    std::vector<Source> sources_;
    std::vector<std::string> problems_;
};

}  // namespace suzu::config
