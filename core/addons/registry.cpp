// 工具注册表：按名字创建。每移植一个工具，在这里加一行。
#include "pipeline/stage.h"

namespace suzu::addons {

std::unique_ptr<pipeline::Filter> make_filter(std::string_view name) {
    (void)name;
    return nullptr;
}

std::unique_ptr<pipeline::Translator> make_translator(std::string_view name) {
    (void)name;
    return nullptr;
}

std::unique_ptr<pipeline::Processor> make_processor(std::string_view name) {
    (void)name;
    return nullptr;
}

}  // namespace suzu::addons
