// 移植自 rime-ice lua/uuid.lua（GPL-3.0）
#include "addons/uuid_translator.h"

#include <cstdint>
#include <cstdio>
#include <random>
#include <string>
#include <string_view>

#include "logic/input_tools.h"

namespace suzu::addons {
namespace {

class UuidTranslator final : public pipeline::Translator {
public:
    explicit UuidTranslator(std::string_view ns)
        : ns_(ns.empty() ? "uuid" : ns), rng_(std::random_device{}()) {}

    const char * name() const override { return "uuid"; }

    void configure(pipeline::ToolHost & host) override {
        const auto & cfg = host.session().config();
        kw_ = logic::tools::on(cfg, logic::tools::kUuid) ? cfg.get_string(ns_).value_or("uuid") : std::string();
    }

    bool accepts(const pipeline::InputView & in) const override {
        return !kw_.empty() && in.input == kw_;
    }

    void translate(const pipeline::InputView & in, std::vector<pipeline::Item> & out) override {
        if (!accepts(in)) return;
        uint64_t a = rng_();
        uint64_t b = rng_();
        uint8_t bytes[16];
        for (int i = 0; i < 8; ++i) bytes[i] = static_cast<uint8_t>((a >> (i * 8)) & 0xFFu);
        for (int i = 0; i < 8; ++i) bytes[8 + i] = static_cast<uint8_t>((b >> (i * 8)) & 0xFFu);
        bytes[6] = static_cast<uint8_t>((bytes[6] & 0x0Fu) | 0x40u);  // version 4
        bytes[8] = static_cast<uint8_t>((bytes[8] & 0x3Fu) | 0x80u);  // variant RFC 4122

        char buf[40];
        std::snprintf(buf, sizeof(buf),
                      "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                      bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6], bytes[7],
                      bytes[8], bytes[9], bytes[10], bytes[11], bytes[12], bytes[13], bytes[14], bytes[15]);

        pipeline::Item it;
        it.cand.text = buf;
        it.cand.start = 0;
        it.cand.end = in.input.size();
        it.cand.quality = 100.0;
        it.origin = pipeline::Origin::Tool;
        out.push_back(std::move(it));
    }

private:
    std::string ns_;
    std::string kw_ = "uuid";
    std::mt19937_64 rng_;
};

}  // namespace

std::unique_ptr<pipeline::Translator> make_uuid_translator(std::string_view ns) {
    return std::make_unique<UuidTranslator>(ns);
}

}  // namespace suzu::addons
