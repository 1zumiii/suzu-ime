// 分段选词取已选段（ime-229）：真实 librime 会话里，confirmed_text_of 取当前段之前已选定的文字。
// 无界面：最小方案、临时目录，不碰真实用户目录。librime 的 C++ 符号在官方 Windows 版里不全，只在 POSIX 上跑。
#include "logic/candidate.h"
#include "native/rime_convert.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

#include <rime/service.h>
#include <rime_api.h>

namespace fs = std::filesystem;

namespace {
int g_failures = 0;
#define CHECK_EQ(a, b)                                                                                   \
    do {                                                                                                 \
        const std::string x_ = (a), y_ = (b);                                                            \
        if (x_ != y_) {                                                                                  \
            std::fprintf(stderr, "%s:%d: %s == %s（%s != %s）\n", __FILE__, __LINE__, #a, #b, x_.c_str(), y_.c_str()); \
            ++g_failures;                                                                                \
        }                                                                                                \
    } while (0)

void write_text(const fs::path & p, const std::string & s) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << s;
}

rime::Context * ctx_of(RimeSessionId sid) {
    auto s = rime::Service::instance().GetSession(sid);
    return s ? s->context() : nullptr;
}

// 在当前页找文字为 text 的候选并选中；找不到返回 false
bool select_text(RimeApi * api, RimeSessionId sid, const std::string & text) {
    RIME_STRUCT(RimeContext, c);
    if (!api->get_context(sid, &c)) return false;
    int idx = -1;
    for (int i = 0; i < c.menu.num_candidates; i++)
        if (text == c.menu.candidates[i].text) { idx = i; break; }
    api->free_context(&c);
    return idx >= 0 && api->select_candidate_on_current_page(sid, idx);
}
}  // namespace

int main(int argc, char ** argv) {
    const fs::path root = argc > 1 ? fs::path(argv[1]) : fs::temp_directory_path() / "suzu-confirmed-test";
    fs::remove_all(root);
    const fs::path shared = root / "shared", user = root / "user";
    write_text(shared / "default.yaml", "config_version: '1.0'\nschema_list:\n  - schema: mini\nmenu:\n  page_size: 9\n");
    write_text(shared / "mini.dict.yaml", "---\nname: mini\nversion: \"1.0\"\nsort: by_weight\n...\n你好\tnihao\t100\n好\thao\t100\n你\tni\t50\n");
    write_text(shared / "mini.schema.yaml", R"(schema:
  schema_id: mini
  name: mini
  version: "1.0"
menu:
  page_size: 9
engine:
  processors: [speller, selector, express_editor]
  segmentors: [abc_segmentor]
  translators: [script_translator]
speller:
  alphabet: zyxwvutsrqponmlkjihgfedcba
translator:
  dictionary: mini
)");
    fs::create_directories(user);
    RimeApi * api = rime_get_api();
    const std::string sd = shared.string(), ud = user.string();
    RIME_STRUCT(RimeTraits, traits);
    traits.shared_data_dir = sd.c_str();
    traits.user_data_dir = ud.c_str();
    traits.app_name = "rime.suzu.confirmed_test";
    traits.min_log_level = 3;
    api->setup(&traits);
    api->initialize(&traits);
    if (api->start_maintenance(True)) api->join_maintenance_thread();
    const RimeSessionId sid = api->create_session();
    api->select_schema(sid, "mini");

    api->simulate_key_sequence(sid, "nihaonihaohao");
    CHECK_EQ(suzu::input::native::confirmed_text_of(ctx_of(sid)), "");   // 还没分段
    if (!select_text(api, sid, "你好")) { std::fprintf(stderr, "第一段找不到“你好”\n"); ++g_failures; }
    CHECK_EQ(suzu::input::native::confirmed_text_of(ctx_of(sid)), "你好");
    if (!select_text(api, sid, "你好")) { std::fprintf(stderr, "第二段找不到“你好”\n"); ++g_failures; }
    CHECK_EQ(suzu::input::native::confirmed_text_of(ctx_of(sid)), "你好你好");   // 连选：两段都在
    if (auto * c = ctx_of(sid)) c->ReopenPreviousSelection();                     // 撤销最近一段
    CHECK_EQ(suzu::input::native::confirmed_text_of(ctx_of(sid)), "你好");
    api->clear_composition(sid);
    CHECK_EQ(suzu::input::native::confirmed_text_of(ctx_of(sid)), "");           // 组合清空后没有已选段
    CHECK_EQ(suzu::input::native::confirmed_text_of(nullptr), "");

    api->destroy_session(sid);
    api->finalize();
    std::printf("confirmed_text_test: %s\n", g_failures ? "FAILED" : "OK");
    return g_failures ? 1 : 0;
}
