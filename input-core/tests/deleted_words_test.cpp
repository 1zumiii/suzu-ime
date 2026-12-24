// 无窗口回归测试：用户词库误删词（commits < 0）查询与恢复（ime-199）。
// 覆盖：空态、默认 Control+Delete 新删词、旧记录（重启前已删）、同词异码、
// 中文/空格拼音/连续拼音搜索与无匹配、重复恢复幂等、恢复后当会话立即召回与继续学习、
// 重启持久化、其他词条及独立屏蔽规则（cold_word_drop.tsv）不变、只读词库边界。
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "suzu_core.h"

namespace fs = std::filesystem;

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            std::fprintf(stderr, "%s:%d: 检查失败：%s\n", __FILE__, __LINE__, #cond);     \
            ++g_failures;                                                                \
        }                                                                                \
    } while (0)

constexpr int32_t kRimeControlMask = 1 << 2;
constexpr int32_t kKeySpace = 0x0020;
constexpr int32_t kKeyDelete = 0xFFFF;
constexpr int32_t kKeyEscape = 0xFF1B;
constexpr int32_t kKeyBackSpace = 0xFF08;

void write_text(const fs::path & p, const std::string & content) {
    fs::create_directories(p.parent_path());
    std::ofstream ofs(p, std::ios::binary);
    ofs << content;
}

std::string read_text(const fs::path & p) {
    std::ifstream ifs(p, std::ios::binary);
    std::ostringstream ss;
    ss << ifs.rdbuf();
    return ss.str();
}

void wait_deploy_done(SuzuCore * core) {
    for (int i = 0; i < 300; ++i) {
        if (!suzu_core_is_maintaining(core) && suzu_core_deploy_state(core) != SUZU_DEPLOY_RUNNING) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

void setup_test_rime_data(const fs::path & shared_dir, const fs::path & user_dir) {
    write_text(shared_dir / "default.yaml", R"(config_version: '1.0'
schema_list:
  - schema: mini_del
menu:
  page_size: 5
key_binder:
  bindings: []
recognizer:
  patterns: {}
)");

    write_text(shared_dir / "mini_del.dict.yaml", R"(---
name: mini_del
version: "1.0"
sort: by_weight
...
行	xing	300
星	xing	100
和	he	300
河	he	100
栏	lan	300
蓝	lan	100
京	jing	300
鲸	jing	100
运	yun	300
云	yun	100
反	fan	300
帆	fan	100
充	chong	300
重	chong	100
中	zhong	300
重	zhong	100
药	yao	300
要	yao	100
)");

    write_text(shared_dir / "mini_del.schema.yaml", R"(schema:
  schema_id: mini_del
  name: "删词测试方案"
  version: "1.0"

switches:
  - name: ascii_mode
    reset: 0

menu:
  page_size: 5

engine:
  processors:
    - ascii_composer
    - speller
    - selector
    - navigator
    - express_editor
  segmentors:
    - ascii_segmentor
    - abc_segmentor
    - fallback_segmentor
  translators:
    - script_translator

speller:
  alphabet: zyxwvutsrqponmlkjihgfedcba

editor:
  bindings:
    Control+Delete: delete_candidate

translator:
  dictionary: mini_del
  user_dict: mini_del
  enable_user_dict: true
  enable_sentence: true
)");

    // 放置独立的 cold_word_drop.tsv（hide/reduce 规则不进入已删除列表，且恢复用户词时原文件字节级不变）
    write_text(user_dir / "suzu" / "cold_word_drop.tsv", "hide\t隐藏样本\tyincang\nreduce\t降频样本\tjiangpin\n");
}

SuzuCore * create_core(const fs::path & shared_dir, const fs::path & user_dir) {
    SuzuCoreConfig cfg;
    SUZU_STRUCT_INIT(SuzuCoreConfig, cfg);
    const std::string shared_s = shared_dir.u8string();
    const std::string user_s = user_dir.u8string();
    const std::string log_s = (user_dir / "logs").u8string();
    cfg.shared_data_dir = shared_s.c_str();
    cfg.user_data_dir = user_s.c_str();
    cfg.log_dir = log_s.c_str();
    cfg.app_name = "rime.suzu.test.deleted";
    cfg.distribution_name = "SuzuTest";
    cfg.distribution_code_name = "SuzuTest";
    cfg.distribution_version = "0.1.0";

    SuzuCore * core = nullptr;
    CHECK(suzu_core_create(&cfg, &core) == SUZU_OK);
    CHECK(core != nullptr);
    if (core) wait_deploy_done(core);
    return core;
}

const SuzuSnapshot * send_key(SuzuSession * sess, int32_t key, int32_t mods = 0) {
    const SuzuSnapshot * snap = nullptr;
    CHECK(suzu_session_process_key(sess, key, mods, &snap) == SUZU_OK);
    CHECK(snap != nullptr);
    return snap;
}

// 逐字母输入拼音，返回最后一次按键后的快照（调用方释放）
const SuzuSnapshot * type_pinyin(SuzuSession * sess, const std::string & letters) {
    const SuzuSnapshot * last = nullptr;
    for (char ch : letters) {
        if (last) suzu_snapshot_release(last);
        last = send_key(sess, static_cast<int32_t>(ch), 0);
    }
    return last;
}

int find_candidate(const SuzuSnapshot * snap, const std::string & text) {
    if (!snap) return -1;
    for (uint32_t i = 0; i < snap->candidate_count; ++i) {
        if (snap->candidates[i].text && text == snap->candidates[i].text) return static_cast<int>(i);
    }
    return -1;
}

// 逐字选出目标二字词并上屏，让 Rime 自动造词并写入用户词库
void teach_two_char_word(SuzuSession * sess, const std::string & pinyin,
                         const std::string & char1, const std::string & char2,
                         const std::string & full_word) {
    const SuzuSnapshot * snap = type_pinyin(sess, pinyin);
    int idx = find_candidate(snap, full_word);
    if (idx >= 0) {
        suzu_snapshot_release(snap);
        const SuzuSnapshot * sel = nullptr;
        CHECK(suzu_session_command(sess, SUZU_CMD_SELECT, idx, &sel) == SUZU_OK);
        CHECK(sel && sel->commit_text && full_word == sel->commit_text);
        suzu_snapshot_release(sel);
        return;
    }
    int i1 = find_candidate(snap, char1);
    CHECK(i1 >= 0);
    suzu_snapshot_release(snap);
    if (i1 < 0) return;

    const SuzuSnapshot * after1 = nullptr;
    CHECK(suzu_session_command(sess, SUZU_CMD_SELECT, i1, &after1) == SUZU_OK);
    int i2 = find_candidate(after1, char2);
    CHECK(i2 >= 0);
    suzu_snapshot_release(after1);
    if (i2 < 0) return;

    const SuzuSnapshot * after2 = nullptr;
    CHECK(suzu_session_command(sess, SUZU_CMD_SELECT, i2, &after2) == SUZU_OK);
    CHECK(after2 && after2->commit_text && full_word == after2->commit_text);
    suzu_snapshot_release(after2);
}

// 直接从候选中选出已学/已恢复的词并上屏
void learn_word(SuzuSession * sess, const std::string & pinyin, const std::string & expected_text) {
    const SuzuSnapshot * snap = type_pinyin(sess, pinyin);
    int idx = find_candidate(snap, expected_text);
    CHECK(idx >= 0);
    suzu_snapshot_release(snap);
    if (idx < 0) {
        const SuzuSnapshot * esc = send_key(sess, kKeyEscape, 0);
        suzu_snapshot_release(esc);
        return;
    }
    const SuzuSnapshot * sel = nullptr;
    CHECK(suzu_session_command(sess, SUZU_CMD_SELECT, idx, &sel) == SUZU_OK);
    CHECK(sel != nullptr);
    if (sel) {
        CHECK(sel->commit_text != nullptr && expected_text == sel->commit_text);
        suzu_snapshot_release(sel);
    }
}

// 在运行中会话输入拼音，高亮目标词，按 Windows/桌面默认 Control+Delete 删除
void delete_word_via_ctrl_delete(SuzuSession * sess, const std::string & pinyin, const std::string & target_text) {
    const SuzuSnapshot * snap = type_pinyin(sess, pinyin);
    int idx = find_candidate(snap, target_text);
    CHECK(idx >= 0);
    suzu_snapshot_release(snap);
    if (idx < 0) return;

    if (idx > 0) {
        const SuzuSnapshot * hl = nullptr;
        CHECK(suzu_session_command(sess, SUZU_CMD_HIGHLIGHT, idx, &hl) == SUZU_OK);
        if (hl) suzu_snapshot_release(hl);
    }
    const SuzuSnapshot * del = send_key(sess, kKeyDelete, kRimeControlMask);
    CHECK(del && del->handled);
    // 删掉后目标词不应再出现在候选中
    CHECK(find_candidate(del, target_text) < 0);
    suzu_snapshot_release(del);

    const SuzuSnapshot * esc = send_key(sess, kKeyEscape, 0);
    suzu_snapshot_release(esc);
}

std::string list_deleted(SuzuCore * core, const char * query = "") {
    char * out = nullptr;
    CHECK(suzu_core_deleted_words_list_json(core, query, 0, 200, &out) == SUZU_OK);
    std::string s = out ? out : "";
    suzu_string_free(out);
    return s;
}

SuzuPhraseFilter phrase_filter(const char * query, int from = 0, int to = 0, int sort = SUZU_PHRASE_SORT_RECENT) {
    SuzuPhraseFilter f;
    SUZU_STRUCT_INIT(SuzuPhraseFilter, f);
    f.query = query; f.day_from = from; f.day_to = to; f.sort = sort;
    return f;
}

std::string list_phrases(SuzuCore * core, const char * query = "", int offset = 0, int limit = 200, int from = 0, int to = 0, int sort = SUZU_PHRASE_SORT_RECENT) {
    char * out = nullptr;
    const SuzuPhraseFilter f = phrase_filter(query, from, to, sort);
    CHECK(suzu_core_phrases_list_json(core, &f, offset, limit, &out) == SUZU_OK);
    std::string s = out ? out : "";
    suzu_string_free(out);
    return s;
}

SuzuSession * open_session(SuzuCore * core) {
    SuzuSession * sess = nullptr;
    CHECK(suzu_session_create(core, &sess) == SUZU_OK);
    const SuzuSnapshot * act = nullptr;
    SuzuHostInfo host;
    SUZU_STRUCT_INIT(SuzuHostInfo, host);
    CHECK(suzu_session_activate(sess, &host, &act) == SUZU_OK);
    suzu_snapshot_release(act);
    return sess;
}

bool contains(const std::string & haystack, const std::string & needle) {
    return haystack.find(needle) != std::string::npos;
}

// 动态个人词汇：列表、搜索、删除、清空，以及设置里的开关
void test_phrases(const fs::path & root) {
    const fs::path shared_dir = root / "phrase-shared", user_dir = root / "phrase-user";
    setup_test_rime_data(shared_dir, user_dir);
    const auto offered = [](SuzuSession * s, const char * keys, const char * text) {
        const SuzuSnapshot * snap = type_pinyin(s, keys);
        const bool found = find_candidate(snap, text) >= 0;
        suzu_snapshot_release(snap);
        suzu_snapshot_release(send_key(s, kKeyEscape, 0));
        return found;
    };
    SuzuCore * core = create_core(shared_dir, user_dir);
    SuzuSession * sess = open_session(core);
    CHECK(contains(list_phrases(core), "\"entries\":[],\"days\":[],\"activity\":[],\"total\":0,\"all_total\":0"));
    learn_word(sess, "yun", "云"); learn_word(sess, "lan", "蓝"); learn_word(sess, "jing", "鲸");
    suzu_snapshot_release(send_key(sess, 'k', 0));
    suzu_snapshot_release(send_key(sess, 0xff0d, 0));                   // 回车原样上屏
    suzu_snapshot_release(send_key(sess, kKeyEscape, 0));
    const std::string all = list_phrases(core);
    CHECK(contains(all, R"({"code":"jing /k","pinyin":"jing k","text":"鲸k","count":1,"day":)") && contains(all, R"("text":"云蓝鲸")") && contains(all, "\"all_total\":5"));
    CHECK(all.find("鲸k") < all.find("云蓝\""));                          // 最近的在前
    CHECK(contains(list_phrases(core, "lanjing", 0, 1), "\"total\":3") && contains(list_phrases(core, "云蓝"), "\"total\":2"));
    CHECK(offered(sess, "yunlanjing", "云蓝鲸"));
    CHECK(offered(sess, "jingk", "鲸k") && offered(sess, "lanjingk", "蓝鲸k"));

    // 日期：都是今天学的
    const int today = std::atoi(all.c_str() + all.find("\"day\":") + 6);
    CHECK(today > 20260000 && contains(all, "\"days\":[{\"day\":" + std::to_string(today) + ",\"count\":5}],\"activity\":[{\"day\":" + std::to_string(today) + ",\"count\":5}]"));
    CHECK(contains(list_phrases(core, "", 0, 200, today, today), "\"total\":5") && contains(list_phrases(core, "", 0, 200, 0, today - 1), "\"total\":0"));
    learn_word(sess, "yun", "云"); learn_word(sess, "lan", "蓝");        // “云蓝”又见一次
    suzu_snapshot_release(send_key(sess, kKeyEscape, 0));               // 最后一次上屏到下一个动作才算数
    CHECK(contains(list_phrases(core, "", 0, 1, 0, 0, SUZU_PHRASE_SORT_COUNT), R"("text":"云蓝","count":2)"));

    int32_t n = 0;
    CHECK(suzu_core_phrases_remove(core, "yun lan jing\t云蓝鲸\njing /k\t鲸k\nwu\t无\n", &n) == SUZU_OK && n == 2);
    CHECK(suzu_core_phrases_remove(core, "jing /k\t鲸k", &n) == SUZU_OK && n == 0);
    CHECK(suzu_core_phrases_remove(core, nullptr, &n) == SUZU_E_INVALID_ARGUMENT);
    CHECK(!offered(sess, "jingk", "鲸k"));
    learn_word(sess, "jing", "鲸");
    suzu_snapshot_release(send_key(sess, 'k', 0));
    suzu_snapshot_release(send_key(sess, 0xff0d, 0));
    CHECK(!contains(list_phrases(core), "\"text\":\"鲸k\""));           // 删过的不再学
    // 全选后留下两条
    const SuzuPhraseFilter none = phrase_filter("", 0, today - 1), every = phrase_filter("", today, today);
    CHECK(suzu_core_phrases_remove_matching(core, &none, nullptr, &n) == SUZU_OK && n == 0);
    CHECK(suzu_core_phrases_remove_matching(core, &every, "yun lan\t云蓝\nlan jing /k\t蓝鲸k", &n) == SUZU_OK && n > 0);
    CHECK(contains(list_phrases(core), "\"all_total\":2"));

    const auto turn = [&](bool on) {
        write_text(user_dir / "mini_del.custom.yaml", std::string("patch:\n  suzu_personal/phrases: ") + (on ? "true\n" : "false\n"));
        suzu_session_destroy(sess);
        suzu_core_destroy(core);
        core = create_core(shared_dir, user_dir);
        sess = open_session(core);
    };
    turn(false);                                                         // 关掉：不再给出，学过的还在
    CHECK(!offered(sess, "lanjingk", "蓝鲸k") && contains(list_phrases(core), "\"all_total\":2"));
    learn_word(sess, "yun", "云"); learn_word(sess, "he", "河");
    CHECK(contains(list_phrases(core), "\"all_total\":2"));
    turn(true);
    CHECK(offered(sess, "lanjingk", "蓝鲸k"));
    CHECK(suzu_core_phrases_clear(core) == SUZU_OK && contains(list_phrases(core), "\"all_total\":0"));
    CHECK(!offered(sess, "lanjingk", "蓝鲸k"));
    suzu_session_destroy(sess);
    suzu_core_destroy(core);
}

}  // namespace

int main(int argc, char ** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "用法：%s <临时测试目录>\n", argv[0]);
        return 2;
    }
    const fs::path root = fs::u8path(argv[1]);
    std::error_code ec;
    fs::remove_all(root, ec);
    const fs::path shared_dir = root / "shared";
    const fs::path user_dir = root / "user";
    setup_test_rime_data(shared_dir, user_dir);
    const std::string initial_drop_tsv = read_text(user_dir / "suzu" / "cold_word_drop.tsv");

    // ---------------------------------------------------------------- 阶段 1：空态、学词、Ctrl+Delete 删除
    {
        SuzuCore * core = create_core(shared_dir, user_dir);
        SuzuSession * sess = nullptr;
        CHECK(suzu_session_create(core, &sess) == SUZU_OK);
        const SuzuSnapshot * act = nullptr;
        SuzuHostInfo host;
        SUZU_STRUCT_INIT(SuzuHostInfo, host);
        CHECK(suzu_session_activate(sess, &host, &act) == SUZU_OK);
        suzu_snapshot_release(act);

        // 1.1 空态边界
        const std::string empty_json = list_deleted(core, "");
        CHECK(contains(empty_json, "\"entries\":[]"));
        CHECK(contains(empty_json, "\"total\":0"));
        CHECK(contains(empty_json, "\"all_total\":0"));

        // 1.1b 查询列表不得提交会话里尚未提交的学习事务：上屏后查一次列表，再退格仍能撤回刚学的词
        teach_two_char_word(sess, "xingjing", "星", "鲸", "星鲸");
        (void)list_deleted(core, "");
        {
            const SuzuSnapshot * bs = send_key(sess, kKeyBackSpace, 0);
            suzu_snapshot_release(bs);
            const SuzuSnapshot * s = type_pinyin(sess, "xingjing");
            CHECK(find_candidate(s, "星鲸") < 0);
            suzu_snapshot_release(s);
            const SuzuSnapshot * esc = send_key(sess, kKeyEscape, 0);
            suzu_snapshot_release(esc);
        }

        // 1.2 学习合成词（靠逐字选词让 Rime 造词写入用户词库）：
        // - 星河 (xing he)：作为“旧记录”（本阶段删掉，重启后恢复）
        // - 蓝鲸 (lan jing)：本阶段学习，下阶段新删并当会话恢复
        // - 云帆 (yun fan)：正常保留词条，全程不删除
        // - 重要 (chong yao 与 zhong yao)：同词异码，两个编码都学并都删
        teach_two_char_word(sess, "xinghe", "星", "河", "星河");
        teach_two_char_word(sess, "lanjing", "蓝", "鲸", "蓝鲸");
        teach_two_char_word(sess, "chongyao", "重", "要", "重要");
        teach_two_char_word(sess, "yunfan", "云", "帆", "云帆");   // 隔开两次“重要”：连着上屏会记成词对，删词后仍按词对给出
        teach_two_char_word(sess, "zhongyao", "重", "要", "重要");

        // 用默认 Control+Delete 删除“星河”和两条“重要”（同词异码）
        delete_word_via_ctrl_delete(sess, "xinghe", "星河");
        delete_word_via_ctrl_delete(sess, "chongyao", "重要");
        delete_word_via_ctrl_delete(sess, "zhongyao", "重要");

        const std::string j1 = list_deleted(core, "");
        CHECK(contains(j1, "\"text\":\"星河\""));
        CHECK(contains(j1, "\"code\":\"xing he\""));
        CHECK(contains(j1, "\"code\":\"chong yao\""));
        CHECK(contains(j1, "\"code\":\"zhong yao\""));
        CHECK(!contains(j1, "\"text\":\"云帆\""));
        CHECK(!contains(j1, "\"text\":\"蓝鲸\""));
        CHECK(contains(j1, "\"all_total\":3"));

        suzu_session_destroy(sess);
        suzu_core_destroy(core);
    }

    // ---------------------------------------------------------------- 阶段 2：重启后验证旧记录、新删词、搜索、精确恢复与立即召回
    {
        SuzuCore * core = create_core(shared_dir, user_dir);
        SuzuSession * sess = nullptr;
        CHECK(suzu_session_create(core, &sess) == SUZU_OK);
        const SuzuSnapshot * act = nullptr;
        SuzuHostInfo host;
        SUZU_STRUCT_INIT(SuzuHostInfo, host);
        CHECK(suzu_session_activate(sess, &host, &act) == SUZU_OK);
        suzu_snapshot_release(act);

        // 2.1 旧记录（重启前删的“星河”和两条“重要”）依然可枚举
        const std::string before_new = list_deleted(core, "");
        CHECK(contains(before_new, "\"text\":\"星河\""));
        CHECK(contains(before_new, "\"code\":\"chong yao\""));
        CHECK(contains(before_new, "\"code\":\"zhong yao\""));
        CHECK(contains(before_new, "\"all_total\":3"));

        // 2.2 本会话新删词“蓝鲸”
        delete_word_via_ctrl_delete(sess, "lanjing", "蓝鲸");

        // 2.3 搜索：中文、空格拼音、连续拼音（大小写不敏感）、无匹配
        CHECK(contains(list_deleted(core, "星河"), "\"text\":\"星河\""));
        CHECK(contains(list_deleted(core, "lan jing"), "\"text\":\"蓝鲸\""));
        CHECK(contains(list_deleted(core, "LanJing"), "\"text\":\"蓝鲸\""));
        const std::string no_match = list_deleted(core, "完全不存在的词");
        CHECK(contains(no_match, "\"entries\":[]"));
        CHECK(contains(no_match, "\"total\":0"));
        CHECK(contains(no_match, "\"all_total\":4"));

        // 2.4 恢复旧记录“星河”与新删词“蓝鲸”，以及同词异码中的“zhong yao / 重要”（保留 chong yao / 重要）
        // 查询允许看见恢复前或恢复后的快照。两者都完成后不能重新发布旧缓存。
        SuzuStatus scan_status = SUZU_E_INTERNAL;
        std::thread reader([&] {
            char * result = nullptr;
            scan_status = suzu_core_deleted_words_list_json(core, "星河", 0, 100, &result);
            suzu_string_free(result);
        });
        char * r1 = nullptr;
        CHECK(suzu_core_deleted_word_restore_json(core, "mini_del", "xing he ", "星河", &r1) == SUZU_OK);
        CHECK(r1 && contains(r1, "\"restored\":true") && contains(r1, "\"already_restored\":false"));
        suzu_string_free(r1);
        reader.join();
        CHECK(scan_status == SUZU_OK);
        CHECK(contains(list_deleted(core, "星河"), "\"total\":0"));

        // 重复恢复幂等检查
        char * r1_dup = nullptr;
        CHECK(suzu_core_deleted_word_restore_json(core, "mini_del", "xing he ", "星河", &r1_dup) == SUZU_OK);
        CHECK(r1_dup && contains(r1_dup, "\"restored\":true") && contains(r1_dup, "\"already_restored\":true"));
        suzu_string_free(r1_dup);

        // 兼容未带尾空格的 code 恢复“蓝鲸”
        char * r2 = nullptr;
        CHECK(suzu_core_deleted_word_restore_json(core, "mini_del", "lan jing", "蓝鲸", &r2) == SUZU_OK);
        CHECK(r2 && contains(r2, "\"restored\":true") && contains(r2, "\"already_restored\":false"));
        suzu_string_free(r2);

        // 同词异码：只恢复 zhong yao，不恢复 chong yao
        char * r3 = nullptr;
        CHECK(suzu_core_deleted_word_restore_json(core, "mini_del", "zhong yao ", "重要", &r3) == SUZU_OK);
        CHECK(r3 && contains(r3, "\"restored\":true"));
        suzu_string_free(r3);

        // 恢复后重查：只剩 chong yao / 重要
        const std::string after_restore = list_deleted(core, "");
        CHECK(contains(after_restore, "\"all_total\":1"));
        CHECK(contains(after_restore, "\"code\":\"chong yao\""));
        CHECK(!contains(after_restore, "\"code\":\"zhong yao\""));
        CHECK(!contains(after_restore, "\"text\":\"星河\""));
        CHECK(!contains(after_restore, "\"text\":\"蓝鲸\""));

        // 2.5 恢复后在同一个运行中会话立即重新召回并继续学习（不重启，验证内存缓存同步）
        learn_word(sess, "xinghe", "星河");
        learn_word(sess, "lanjing", "蓝鲸");
        learn_word(sess, "zhongyao", "重要");

        // 验证未恢复的 chong yao 仍不在候选中
        {
            const SuzuSnapshot * s = type_pinyin(sess, "chongyao");
            CHECK(find_candidate(s, "重要") < 0);
            suzu_snapshot_release(s);
            const SuzuSnapshot * esc = send_key(sess, kKeyEscape, 0);
            suzu_snapshot_release(esc);
        }

        // 其他未删除词条“云帆”照常召回
        {
            const SuzuSnapshot * s = type_pinyin(sess, "yunfan");
            CHECK(find_candidate(s, "云帆") >= 0);
            suzu_snapshot_release(s);
            const SuzuSnapshot * esc = send_key(sess, kKeyEscape, 0);
            suzu_snapshot_release(esc);
        }

        // 不存在的记录返回 SUZU_E_NOT_FOUND
        char * r_nf = nullptr;
        CHECK(suzu_core_deleted_word_restore_json(core, "mini_del", "no such ", "无此词", &r_nf) == SUZU_E_NOT_FOUND);
        suzu_string_free(r_nf);

        suzu_session_destroy(sess);
        suzu_core_destroy(core);
    }

    // ---------------------------------------------------------------- 阶段 3：重启持久化验证 + 独立屏蔽规则不变
    {
        SuzuCore * core = create_core(shared_dir, user_dir);
        SuzuSession * sess = nullptr;
        CHECK(suzu_session_create(core, &sess) == SUZU_OK);
        const SuzuSnapshot * act = nullptr;
        SuzuHostInfo host;
        SUZU_STRUCT_INIT(SuzuHostInfo, host);
        CHECK(suzu_session_activate(sess, &host, &act) == SUZU_OK);
        suzu_snapshot_release(act);

        const std::string persisted = list_deleted(core, "");
        CHECK(contains(persisted, "\"all_total\":1"));
        CHECK(contains(persisted, "\"code\":\"chong yao\""));
        CHECK(!contains(persisted, "\"text\":\"星河\""));
        CHECK(!contains(persisted, "\"text\":\"蓝鲸\""));

        // 重启后已恢复的词仍可召回
        {
            const SuzuSnapshot * s = type_pinyin(sess, "xinghe");
            CHECK(find_candidate(s, "星河") >= 0);
            suzu_snapshot_release(s);
            const SuzuSnapshot * esc = send_key(sess, kKeyEscape, 0);
            suzu_snapshot_release(esc);
        }

        suzu_session_destroy(sess);
        suzu_core_destroy(core);
    }

    // 独立屏蔽规则（cold_word_drop.tsv 的 hide/reduce）字节级不变
    CHECK(read_text(user_dir / "suzu" / "cold_word_drop.tsv") == initial_drop_tsv);

    // ---------------------------------------------------------------- 阶段 3.5：Ctrl+D 强制删词（cold_word_drop.tsv drop 行）查询与恢复
    {
        write_text(user_dir / "suzu" / "cold_word_drop.tsv",
                   "drop\t专门\ndrop\t强删样本\nhide\t隐藏样本\tyincang\nreduce\t降频样本\tjiangpin\n");
        SuzuCore * core = create_core(shared_dir, user_dir);

        const std::string list_all = list_deleted(core, "");
        CHECK(contains(list_all, "\"dict\":\"强制删词\""));
        CHECK(contains(list_all, "\"text\":\"专门\""));
        CHECK(contains(list_all, "\"text\":\"强删样本\""));
        CHECK(!contains(list_all, "\"text\":\"隐藏样本\""));
        CHECK(!contains(list_all, "\"text\":\"降频样本\""));
        CHECK(contains(list_deleted(core, "专门"), "\"text\":\"专门\""));

        // 仅一个定位字段匹配时不能误恢复同文的全局强制删词。
        char * wrong = nullptr;
        CHECK(suzu_core_deleted_word_restore_json(core, "mini_del", "__cold_drop__", "专门", &wrong) != SUZU_OK);
        suzu_string_free(wrong);
        CHECK(contains(list_deleted(core, "专门"), "专门"));
        char * r_cold = nullptr;
        CHECK(suzu_core_deleted_word_restore_json(core, "强制删词", "__cold_drop__", "专门", &r_cold) == SUZU_OK);
        CHECK(r_cold && contains(r_cold, "\"restored\":true") && contains(r_cold, "\"already_restored\":false"));
        suzu_string_free(r_cold);

        // 幂等重复恢复
        char * r_cold_dup = nullptr;
        CHECK(suzu_core_deleted_word_restore_json(core, "强制删词", "__cold_drop__", "专门", &r_cold_dup) == SUZU_OK);
        CHECK(r_cold_dup && contains(r_cold_dup, "\"restored\":true") && contains(r_cold_dup, "\"already_restored\":true"));
        suzu_string_free(r_cold_dup);

        // “专门”已移除，其余 drop/hide/reduce 完好
        const std::string after_cold = list_deleted(core, "");
        CHECK(!contains(after_cold, "\"text\":\"专门\""));
        CHECK(contains(after_cold, "\"text\":\"强删样本\""));
        const std::string tsv_after = read_text(user_dir / "suzu" / "cold_word_drop.tsv");
        CHECK(!contains(tsv_after, "drop\t专门"));
        CHECK(contains(tsv_after, "drop\t强删样本"));
        CHECK(contains(tsv_after, "hide\t隐藏样本\tyincang"));
        CHECK(contains(tsv_after, "reduce\t降频样本\tjiangpin"));

        suzu_core_destroy(core);
    }

    // ---------------------------------------------------------------- 阶段 4：用户词写不进去（非 root 下生效）
#if !defined(_WIN32)
    {
        SuzuCore * core = create_core(shared_dir, user_dir);
        const fs::path db_dir = user_dir / "suzu";
        fs::permissions(db_dir, fs::perms::owner_read | fs::perms::owner_exec, fs::perm_options::replace, ec);
        for (const auto & f : fs::directory_iterator(db_dir, ec)) {
            if (f.is_regular_file()) fs::permissions(f.path(), fs::perms::owner_read, fs::perm_options::replace, ec);
        }
        char * r_ro = nullptr;
        const SuzuStatus st = suzu_core_deleted_word_restore_json(core, "mini_del", "chong yao ", "重要", &r_ro);
        CHECK(st == SUZU_E_IO);
        CHECK(r_ro && contains(r_ro, "\"readonly\":true"));
        suzu_string_free(r_ro);

        // 能写了：再恢复一次就写进去
        fs::permissions(db_dir, fs::perms::owner_all, fs::perm_options::replace, ec);
        for (const auto & f : fs::directory_iterator(db_dir, ec)) {
            fs::permissions(f.path(), fs::perms::owner_all, fs::perm_options::replace, ec);
        }
        CHECK(suzu_core_deleted_word_restore_json(core, "mini_del", "chong yao ", "重要", &r_ro) == SUZU_OK);
        CHECK(r_ro && contains(r_ro, "\"restored\":true"));
        suzu_string_free(r_ro);
        suzu_core_destroy(core);
    }
#endif

    test_phrases(root);
    fs::remove_all(root, ec);
    if (g_failures == 0) {
        std::printf("suzu_deleted_words_test: 全部通过\n");
        return 0;
    }
    std::fprintf(stderr, "suzu_deleted_words_test: %d 项失败\n", g_failures);
    return 1;
}
