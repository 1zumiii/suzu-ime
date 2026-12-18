// 小黑屋表与设备同步：同步线程改写文件并重载时，输入线程照常过滤（不读到半清空的表）；
// 快捷键改表先重读文件，不用旧表覆盖同步刚合并的规则
#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "addons/addon_util.h"
#include "addons/cold_word_drop.h"
#include "harness.h"

namespace {

void write_raw(const std::string & p, const std::string & content) {
    std::filesystem::create_directories(std::filesystem::u8path(p).parent_path());
    std::ofstream ofs(std::filesystem::u8path(p), std::ios::binary | std::ios::trunc);
    ofs << content;
}

std::string read_raw(const std::string & p) {
    std::ifstream in(std::filesystem::u8path(p), std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

}  // namespace

TCASE("cold_word_drop 同步重载与输入线程并发") {
    t::FakeToolHost h;
    h.s.ud = t::fresh_dir("cwd_sync_race").string();
    const std::string tsv = h.s.ud + "/suzu/cold_word_drop.tsv";
    // 两版规则都删「删我」、置顶「顶我」，只在另一条规则上不同：任何一刻过滤结果都应一致
    const std::string v1 = "drop\t删我\npin\t顶我\tnihao\nhide\t甲\tnihao\n";
    const std::string v2 = "drop\t删我\npin\t顶我\tnihao\nreduce\t乙\tother\n";
    write_raw(tsv, v1);
    auto f = suzu::addons::make_filter("cold_word_drop.filter");
    f->configure(h);

    std::atomic<bool> stop{false};
    std::thread sync([&] {
        for (int i = 0; !stop.load(); i++) {
            suzu::addons::update_cold_word_file(h.s.ud, [&] {
                write_raw(tsv, i % 2 ? v1 : v2);
                return true;
            });
            suzu::addons::reload_cold_word_store(h.s.ud);
        }
    });
    t::Input in("ni hao");
    bool ok = true;
    for (int round = 0; round < 3000 && ok; round++) {
        std::vector<t::Item> src = {t::item("删我", "phrase", "ni hao"), t::item("丙", "phrase", "ni hao"),
                                    t::item("顶我", "phrase", "ni hao"), t::item("丁", "phrase", "ni hao")};
        auto out = t::run_filter(*f, in, std::move(src), 10);
        ok = t::join(t::texts(out)) == "顶我,丙,丁" && out[0].cand.pinned;
    }
    stop = true;
    sync.join();
    CHECK(ok);
}

TCASE("cold_word_drop 快捷键改表不覆盖同步刚合并的规则") {
    t::FakeToolHost h;
    h.s.ud = t::fresh_dir("cwd_sync_merge").string();
    const std::string tsv = h.s.ud + "/suzu/cold_word_drop.tsv";
    write_raw(tsv, "drop\t旧词\n");
    auto p = suzu::addons::make_processor("cold_word_drop.processor");
    p->configure(h);
    // 同步在别的线程直接改写了文件，还没来得及重载共享表
    write_raw(tsv, "drop\t旧词\ndrop\t对方删的\n");
    t::Input in("ni hao");
    t::Item hl = t::item("本机删的", "phrase", "ni hao");
    h.hl = &hl;
    CHECK(p->action("drop", in.view(), h) == suzu::pipeline::KeyResult::Accepted);
    const std::string after = read_raw(tsv);
    CHECK(after.find("drop\t对方删的\n") != std::string::npos);
    CHECK(after.find("drop\t本机删的\n") != std::string::npos);
    CHECK(after.find("drop\t旧词\n") != std::string::npos);
    const auto dropped = suzu::addons::list_cold_dropped_words(h.s.ud);
    CHECK_EQ(dropped.size(), static_cast<size_t>(3));
    // 恢复同样基于文件
    CHECK(suzu::addons::restore_cold_dropped_word(h.s.ud, "对方删的") == suzu::addons::ColdDropRestoreStatus::Ok);
    CHECK(suzu::addons::restore_cold_dropped_word(h.s.ud, "对方删的") ==
          suzu::addons::ColdDropRestoreStatus::AlreadyRestored);
    CHECK(read_raw(tsv).find("对方删的") == std::string::npos);
}
