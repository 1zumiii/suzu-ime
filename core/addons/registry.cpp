// 工具注册表：按名字创建。每移植一个工具，在这里加一行。
#include "addons/cold_word_drop.h"
#include "pipeline/stage.h"

namespace suzu::addons {

std::unique_ptr<pipeline::Filter> make_filter(std::string_view name) {
    if (name == "cold_word_drop.filter" || name == "cold_word_drop") return make_cold_word_drop_filter();
    return nullptr;
}

std::unique_ptr<pipeline::Translator> make_translator(std::string_view name) {
    (void)name;
    return nullptr;
}

std::unique_ptr<pipeline::Processor> make_processor(std::string_view name) {
    if (name == "cold_word_drop.processor" || name == "cold_word_drop") return make_cold_word_drop_processor();
    return nullptr;
}

}  // namespace suzu::addons
