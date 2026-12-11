// 模糊音研究用的 Rime 探针：逐行读输入，输出 Rime 菜单前 N 个候选（JSON 行），带每个候选的起止位置、类型、quality 与注释。
// 只做离线评测，不进产品。用 librime 的内部 C++ 接口取候选的 start/end/quality（C 接口里没有）。
//
// 编译（librime 1.18 源码树 + 已编译的 librime.so/.dylib）：
//   c++ -std=c++17 -O2 -I<librime>/src -I<librime>/build/src -I<librime>/include tools/fuzzy/rime_probe.cpp \
//       -L<librime 库目录> -lrime -o rime_probe
// 用法：rime_probe <shared_dir> <user_dir> <schema_id> <每个输入取几个候选> < inputs.txt > out.jsonl
//   stderr 输出部署信息。每行输出：{"in":..., "us":微秒, "n":菜单里已准备好的候选数, "c":[[文字,注释,start,end,类型,quality],…]}
#include <rime_api.h>

#include <rime/candidate.h>
#include <rime/composition.h>
#include <rime/context.h>
#include <rime/menu.h>
#include <rime/segmentation.h>
#include <rime/service.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>

namespace {

std::string json_escape(const std::string & s) {
    std::string o;
    o.reserve(s.size() + 2);
    for (unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\t': o += "\\t"; break;
            default:
                if (c < 0x20) {
                    char b[8];
                    std::snprintf(b, sizeof b, "\\u%04x", c);
                    o += b;
                } else {
                    o.push_back((char)c);
                }
        }
    }
    return o;
}

}  // namespace

int main(int argc, char ** argv) {
    if (argc < 5) {
        std::fprintf(stderr, "用法：%s <shared_dir> <user_dir> <schema_id> <limit>\n", argv[0]);
        return 64;
    }
    const char * shared = argv[1];
    const char * user = argv[2];
    const char * schema = argv[3];
    const size_t limit = (size_t)std::atoi(argv[4]);

    RimeApi * api = rime_get_api();
    RIME_STRUCT(RimeTraits, traits);
    traits.shared_data_dir = shared;
    traits.user_data_dir = user;
    traits.distribution_name = "fuzzy-probe";
    traits.distribution_code_name = "fuzzy-probe";
    traits.distribution_version = "0";
    traits.app_name = "rime.fuzzy_probe";
    traits.min_log_level = 3;
    api->setup(&traits);
    api->initialize(&traits);
    if (api->start_maintenance(True)) api->join_maintenance_thread();
    RimeSessionId sid = api->create_session();
    if (!sid || !api->select_schema(sid, schema)) {
        std::fprintf(stderr, "无法选择方案 %s\n", schema);
        return 1;
    }
    auto session = rime::Service::instance().GetSession(sid);
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        api->clear_composition(sid);
        const auto t0 = std::chrono::steady_clock::now();
        api->simulate_key_sequence(sid, line.c_str());
        rime::Context * ctx = session->context();
        std::string out = "{\"in\":\"" + json_escape(line) + "\",\"c\":[";
        size_t prepared = 0;
        if (ctx && ctx->HasMenu()) {
            const rime::Segment & seg = ctx->composition().back();
            if (seg.menu) {
                prepared = seg.menu->Prepare(limit);
                const size_t n = std::min(prepared, limit);
                for (size_t i = 0; i < n; i++) {
                    auto c = seg.menu->GetCandidateAt(i);
                    if (!c) break;
                    char q[64];
                    std::snprintf(q, sizeof q, "%.6g", c->quality());
                    if (i) out += ",";
                    out += "[\"" + json_escape(c->text()) + "\",\"" + json_escape(c->comment()) + "\"," +
                           std::to_string(c->start()) + "," + std::to_string(c->end()) + ",\"" +
                           json_escape(c->type()) + "\"," + q + "]";
                }
            }
        }
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                            std::chrono::steady_clock::now() - t0).count();
        out += "],\"n\":" + std::to_string(prepared) + ",\"us\":" + std::to_string(us) + "}";
        std::cout << out << "\n";
    }
    api->destroy_session(sid);
    api->finalize();
    return 0;
}
