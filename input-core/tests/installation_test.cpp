// installation.yaml 与配置备份（settings/installation）。只写参数给出的临时目录
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "settings/installation.h"
#include "sync/userdb_sync.h"

namespace fs = std::filesystem;
using namespace suzu::input;

namespace {

int g_failures = 0;
#define CHECK(cond)                                                                            \
    do {                                                                                       \
        if (!(cond)) { std::fprintf(stderr, "%s:%d: 检查失败：%s\n", __FILE__, __LINE__, #cond); g_failures++; } \
    } while (0)

void write_text(const fs::path & p, const std::string & s) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << s;
}
std::string read_text(const fs::path & p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
bool has(const std::string & s, const std::string & t) { return s.find(t) != std::string::npos; }

}  // namespace

int main(int argc, char ** argv) {
    if (argc < 2) return 2;
    const fs::path root = fs::u8path(argv[1]);
    std::error_code ec;
    fs::remove_all(root, ec);

    // 新装
#ifdef _WIN32
    const fs::path a = root / fs::u8path("新装 '引号'");                  // Windows 的文件名里不能有双引号，反斜杠则每个路径都有
#else
    const fs::path a = root / "新装 \"引号\"";
#endif
    const std::string ua = a.u8string();
    CHECK(settings::ensure_installation(ua, "铃", "Suzu", "2.4"));
    const std::string id = sync::installation_id(ua), first = read_text(a / "installation.yaml");
    CHECK(id.size() == 36 && id[8] == '-' && id[14] == '4' && id[23] == '-');
    CHECK(fs::u8path(sync::sync_dir(ua)) == a / "sync");                // 路径里的引号、反斜杠读回来不变
    CHECK(settings::ensure_installation(ua, "铃", "Suzu", "2.4") && read_text(a / "installation.yaml") == first);
    CHECK(settings::ensure_installation(ua, "铃", "Suzu", "2.5"));
    CHECK(sync::installation_id(ua) == id && sync::installation_value(ua, "distribution_version") == "2.5");
    CHECK(sync::installation_value(ua, "install_time") == [&] { const size_t i = first.find("install_time: \"") + 15; return first.substr(i, first.find('"', i) - i); }());

    // 旧引擎写的文件：id、同步目录和用户自己加的项都留着
    const fs::path b = root / "old";
    const std::string ub = b.u8string(), away = (root / "网盘").u8string();
    write_text(b / "installation.yaml", "backup_config_files: false\r\ndistribution_code_name: Suzu\r\ndistribution_version: 2.3.0\r\n"
               "installation_id: \"my-mac\"\r\nrime_version: 1.18.0\r\nsync_dir: '" + away + "'\r\n# 备注\r\nmine: 1\r\n");
    CHECK(settings::ensure_installation(ub, "铃", "Suzu", "2.4"));
    const std::string t = read_text(b / "installation.yaml");
    CHECK(sync::installation_id(ub) == "my-mac" && sync::sync_dir(ub) == away);
    CHECK(has(t, "backup_config_files: false\n") && has(t, "rime_version: 1.18.0\n") && has(t, "# 备注\n") && has(t, "mine: 1\n") && has(t, "update_time: "));
    write_text(b / "x.custom.yaml", "patch: {}\n");
    settings::backup_config_files(ub);
    CHECK(!fs::exists(fs::u8path(away)));                               // 关掉了备份

    // 没有 id 的坏文件重建
    const fs::path c = root / "bad";
    write_text(c / "installation.yaml", "%%% [\n");
    CHECK(settings::ensure_installation(c.u8string(), "铃", "Suzu", "2.4"));
    CHECK(!sync::installation_id(c.u8string()).empty() && !has(read_text(c / "installation.yaml"), "%%%"));

    // 备份：顶层的 yaml 与 txt，内容变了才写，不带生成的方案副本
    write_text(a / "rime_ice.custom.yaml", "customization: 1\npatch: {}\n");
    write_text(a / "custom_phrase.txt", "一");
    write_text(a / "gen.schema.yaml", "a: 1\ncustomization: 123\n");
    write_text(a / "user.bin", "x");
    write_text(a / "sub" / "in.yaml", "x: 1\n");
    settings::backup_config_files(ua);
    const fs::path to = a / "sync" / id;
    CHECK(read_text(to / "custom_phrase.txt") == "一" && fs::exists(to / "rime_ice.custom.yaml") && fs::exists(to / "installation.yaml"));
    CHECK(!fs::exists(to / "gen.schema.yaml") && !fs::exists(to / "user.bin") && !fs::exists(to / "in.yaml"));
    const auto before = fs::last_write_time(to / "rime_ice.custom.yaml");
    write_text(a / "custom_phrase.txt", "二");
    settings::backup_config_files(ua);
    CHECK(read_text(to / "custom_phrase.txt") == "二" && fs::last_write_time(to / "rime_ice.custom.yaml") == before);

    if (!g_failures) fs::remove_all(root, ec);
    std::printf("%s\n", g_failures ? "失败" : "通过");
    return g_failures ? 1 : 0;
}
