// 离线同步（ime-303）：同步码、同步包、目录同步与搬运流程。
#include <cstring>
#include <numeric>
#include <thread>

#include "offline_sync_fixture.h"
#include "sync/pack.h"
#include "sync/space_code.h"

using namespace offline_test;
using Status = sy::FolderSync::Status;
using Task = sy::Task;

namespace {

constexpr char kDigits[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

std::string u32(uint32_t v) {
    std::string s;
    for (int i = 0; i < 4; i++) s += static_cast<char>(v >> (8 * i));
    return s;
}
std::string item(const std::string & tag, const std::string & data) { return tag + u32(static_cast<uint32_t>(data.size())) + data; }

// 照文件格式另写一遍外层，用来造出本版本写不出的包
std::string wrap(const sy::SpaceKey & k, const std::string & slot, const std::string & packed) {
    const std::string head = std::string("SZSYNC\n") + '\1', nonce(24, 'n');
    return head + nonce + sy::seal(k.key, reinterpret_cast<const uint8_t *>(nonce.data()), head + k.id + "/" + slot, packed);
}

void test_codes() {
    g_case = "codes";
    const std::string code = sy::make_space_code();
    std::string got;
    CHECK_EQ(code.size(), size_t(25));
    CHECK(code != sy::make_space_code());
    CHECK(sy::normalize_space_code(code, &got) && got == code);
    // 25 个位置各换成其余 31 个字符，一个也不能放过
    int missed = 0;
    for (size_t i = 0; i < code.size(); i++)
        for (const char * c = kDigits; *c; c++) {
            std::string bad = code;
            if (bad[i] == *c) continue;
            bad[i] = *c;
            if (sy::normalize_space_code(bad, &got)) missed++;
        }
    CHECK_EQ(missed, 0);
    // 相邻两个抄反
    for (size_t i = 0; i + 1 < code.size(); i++) {
        std::string bad = code;
        std::swap(bad[i], bad[i + 1]);
        CHECK(sy::normalize_space_code(bad, &got) == (code[i] == code[i + 1]));
    }
    CHECK(!sy::normalize_space_code(code.substr(1), &got));
    CHECK(!sy::normalize_space_code(code + "0", &got));
    for (const char * c : {"I", "l", "O", "u", "*"}) CHECK(!sy::normalize_space_code(c + code.substr(1), &got));

    const std::string shown = sy::display_space_code(code);
    CHECK_EQ(shown.size(), size_t(29));
    CHECK(shown[5] == '-' && shown[23] == '-');
    std::string messy = " ";
    for (char c : shown) { messy += c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; messy += ' '; }
    CHECK(sy::normalize_space_code(messy + "\n", &got) && got == code);

    sy::SpaceKey a, b, c;
    CHECK(sy::derive_space(code, &a) && sy::derive_space(messy, &b) && sy::derive_space(sy::make_space_code(), &c));
    CHECK(a.key == b.key && a.id == b.id && a.key != c.key && a.id != c.id);
    CHECK_EQ(a.id.size(), size_t(16));
    CHECK(!sy::derive_space("nope", &c));
}

void test_invite() {
    g_case = "invite";
    const std::string code = sy::make_space_code();
    const std::string text = sy::encode_invite({"webdav", "https://dav.example.com/dav/我的", "alice@example.com", code});
    sy::Invite v;
    CHECK(sy::parse_invite(text, &v));
    CHECK(v.service == "webdav" && v.address == "https://dav.example.com/dav/我的" && v.account == "alice@example.com" && v.code == code);
    // 聊天软件折行、前后带着别的话
    std::string folded = "加入信息：\n";
    for (size_t i = 0; i < text.size(); i++) { folded += text[i]; if (i % 40 == 6) folded += "\r\n "; }
    v = {};
    CHECK(sy::parse_invite(folded + " 收到请回复", &v) && v.code == code && v.account == "alice@example.com");
    // 少了一截，或改了一个字符
    CHECK(!sy::parse_invite(text.substr(0, text.size() - 6), &v));
    std::string bad = text;
    bad[40] = bad[40] == 'A' ? 'B' : 'A';
    CHECK(!sy::parse_invite(bad, &v));
    CHECK(!sy::parse_invite(code, &v));
    // 地址里不能夹着密码
    CHECK(sy::encode_invite({"webdav", "https://alice:secret@dav.example.com/", "alice", code}).empty());
    CHECK(sy::encode_invite({"webdav", "https://dav.example.com/", "alice", "nope"}).empty());
}

// 固定样本：格式变了，或哪一端的压缩、加密、字节序不同，这里就对不上
constexpr char kSampleCode[] = "K7M2Q9XPTD4HWRAB6N3EY8CF";
constexpr char kSampleSlot[] = "00112233445566aa";
constexpr char kSampleHex[] =
    "535a53594e430a016162636465666768696a6b6c6d6e6f7071727374757677788aa1af77b396c138506dc584ea0431e6d7b479bf9d53e5f430e7e5f1"
    "9155d2524c4308771e2f78a5e31095860d2bc3088a2e9f2cc018919c3b64ebe1b9c107b7291ff3f90f896b3fc584ccb35de82de82a2a9efc3f953526"
    "2af3236b552529c2acf831accb8b54dbb607374ee9a83c24f732d6da06718ff3f04fd4cdc05c6cc78903ad505ab8f93a57c9e293357eb42d9c54bf22"
    "8bb07191602c82f5f70c52dc3fe0192699e30169dc021e057b2d0deca7f2ff4d29507bdc5f25b9aa99fee3af7d9e7d375190019484148403d9975883"
    "aec9d529a4e29c30806c39c26e7a0df9096f39b9fd";

sy::Bundle sample() {
    sy::Bundle b;
    b.device = "sz0011223344556677";
    b.name = "书房的 Mac";
    b.platform = "macos";
    b.seq = 7;
    b.marker = "0123456789abcdef";
    b.time_ms = 1798000000123;
    b.parts[sy::kWords] = "# Rime user dictionary\n#@/db_type\tuserdb\n#@/tick\t3\nni hao \t你好\tc=2 d=1.5 t=3\n";
    b.parts[sy::kMapping] = "mapping-v1\n1\t1\t0\tniao\t🐦\n";
    return b;
}

void test_bundle() {
    g_case = "bundle";
    sy::SpaceKey k, other;
    CHECK(sy::derive_space(sy::make_space_code(), &k) && sy::derive_space(sy::make_space_code(), &other));
    const std::string slot = "00112233445566aa";
    const sy::Bundle b = sample();
    const std::string data = sy::seal_bundle(k, slot, b);
    sy::Bundle got;
    CHECK(sy::open_bundle(k, slot, data, &got) == sy::Opened::Ok);
    CHECK(got.device == b.device && got.name == b.name && got.platform == b.platform && got.seq == b.seq && got.marker == b.marker &&
          got.time_ms == b.time_ms && got.parts == b.parts);
    CHECK(data != sy::seal_bundle(k, slot, b));               // nonce 每次不同
    CHECK(data.find("Mac") == std::string::npos);
    // 截断在任何位置、改动任何一个字节
    for (size_t n = 0; n < data.size(); n += n < 60 ? 1 : 13) CHECK(sy::open_bundle(k, slot, data.substr(0, n), &got) != sy::Opened::Ok);
    for (size_t i = 0; i < data.size(); i++) {
        std::string bad = data;
        bad[i] = static_cast<char>(bad[i] ^ 1);
        CHECK(sy::open_bundle(k, slot, bad, &got) != sy::Opened::Ok && got.parts == decltype(got.parts){});
    }
    CHECK(sy::open_bundle(k, "00112233445566ab", data, &got) == sy::Opened::Damaged);   // 改名
    CHECK(sy::open_bundle(other, slot, data, &got) == sy::Opened::Damaged);             // 别的同步码
    sy::SpaceKey moved = k;
    moved.id = other.id;
    CHECK(sy::open_bundle(moved, slot, data, &got) == sy::Opened::Damaged);             // 搬到别的空间

    // 不认识的内容段跳过，更高的格式版本不合并但说得出是哪台，残缺的内容段不接受
    const std::string base = item("name", "新设备") + item("seqn", "3") + item("mark", "m") + item("word", "w");
    CHECK(sy::open_bundle(k, slot, wrap(k, slot, sy::pack(u32(1) + base + item("zzzz", "later"))), &got) == sy::Opened::Ok);
    CHECK(got.parts[sy::kWords] == "w" && got.seq == 3);
    CHECK(sy::open_bundle(k, slot, wrap(k, slot, sy::pack(u32(2) + base)), &got) == sy::Opened::Newer && got.name == "新设备");
    CHECK(got.parts[sy::kWords].empty());
    CHECK(sy::open_bundle(k, slot, wrap(k, slot, sy::pack(u32(1) + base + "cold" + u32(100) + "short")), &got) == sy::Opened::Damaged);
    CHECK(sy::open_bundle(k, slot, wrap(k, slot, sy::pack(u32(1) + base + item("word", "again"))), &got) == sy::Opened::Damaged);
    CHECK(sy::open_bundle(k, slot, wrap(k, slot, sy::pack(u32(1) + item("name", "x"))), &got) == sy::Opened::Damaged);
    std::string outer = data;
    outer[7] = 2;
    CHECK(sy::open_bundle(k, slot, outer, &got) == sy::Opened::Newer);
    // 过大的不写。解压按声明的长度先判断，不会先解出来再说
    sy::Bundle huge = b;
    huge.parts[sy::kWords].assign(sy::kMaxBundle, 'x');
    CHECK(sy::seal_bundle(k, slot, huge).empty());
    std::string plain;
    CHECK(sy::unpack(sy::pack("0123456789"), 10, &plain) && !sy::unpack(sy::pack("0123456789"), 9, &plain) && plain.empty());

    std::string who;
    const std::string mark = sy::seal_moved(k, "书房的 Mac");
    CHECK(sy::open_moved(k, mark, &who) && who == "书房的 Mac");
    CHECK(!sy::open_moved(other, mark, &who) && !sy::open_moved(k, mark.substr(0, 50), &who) && !sy::open_moved(k, data, &who));

    std::string space, s;
    CHECK(sy::parse_bundle_name(sy::bundle_name(k.id, slot), &space, &s) && space == k.id && s == slot);
    const std::string stem = k.id + "-" + slot;
    for (const std::string & name : {stem + " (1).szsync", stem + "(冲突文件_alice_2026-12-28).szsync", stem + ".szsync.part", stem + ".szsync.tmp",
                                     stem, "x" + stem + ".szsync", k.id + "-00112233445566AA.szsync", k.id + ".moved", std::string("../") + stem + ".szsync"})
        CHECK(!sy::parse_bundle_name(name, nullptr, nullptr));
}

void test_fixed_sample() {
    g_case = "sample";
    sy::SpaceKey k;
    std::string code;
    for (const char * c = kDigits; *c && code.empty(); c++) (void)sy::normalize_space_code(std::string(kSampleCode) + *c, &code);
    CHECK(sy::derive_space(code, &k));
    std::string want;
    CHECK(sy::from_hex(kSampleHex, &want));
    const std::string nonce = "abcdefghijklmnopqrstuvwx";
    const std::string made = sy::seal_bundle(k, kSampleSlot, sample(), reinterpret_cast<const uint8_t *>(nonce.data()));
    CHECK_EQ(k.id + ":" + sy::to_hex(made), "22994fcb92d5c2a5:" + std::string(kSampleHex));
    sy::Bundle got;
    CHECK(sy::open_bundle(k, kSampleSlot, want, &got) == sy::Opened::Ok && got.parts == sample().parts && got.name == sample().name && got.seq == 7);
}

// 几台设备加入同一个空间
void join_all(Device & first, const std::vector<Device *> & rest) {
    CHECK(first.sync().create() == Status::Ok);
    for (Device * d : rest) CHECK(d->sync().join(first.sync().code()) == Status::Ok);
}

void settle(Memory & cloud, const std::vector<Device *> & all, int rounds = 2) {
    for (int i = 0; i < rounds; i++) for (Device * d : all) CHECK(d->run(cloud).ok);
}

void test_three_devices() {
    g_case = "three";
    std::vector<int> order{0, 1, 2};
    int n = 0;
    do {
        const std::string tag = "three" + std::to_string(n++);
        Memory cloud;
        Device a(tag + "a"), b(tag + "b"), c(tag + "c");
        const std::vector<Device *> all{&a, &b, &c};
        join_all(a, {&b, &c});
        const auto go = [&](int rounds) { for (int r = 0; r < rounds; r++) for (int i : order) CHECK(all[static_cast<size_t>(i)]->run(cloud).ok); };

        a.type("ni hao", "你好", 3);
        b.type("ni hao", "你好", 5);
        b.type("shi jie", "世界", 2);
        c.type("wan an", "晚安", 1);
        a.cold("drop\t坏词\n");
        c.cold("hide\t藏\tcang\n");
        a.recent("1700000000\t你好");
        b.recent("1700000060\t世界");
        a.mapping("niao\t🐦\n");
        b.mapping("mao\t🐱\n");
        go(2);
        CHECK_EQ(a.count("ni hao", "你好"), 5);
        CHECK_EQ(a.count("wan an", "晚安"), 1);
        CHECK(a.cold().find("drop\t坏词") != std::string::npos && a.cold().find("hide\t藏\tcang") != std::string::npos);
        CHECK_EQ(a.recent(), "1700000000\t你好\n1700000060\t世界\n");
        CHECK(c.mapping().find("niao\t🐦") != std::string::npos && c.mapping().find("mao\t🐱") != std::string::npos);
        CHECK_EQ(a.all(), b.all());

        // 删除传到
        b.forget("ni hao", "你好");
        c.cold("hide\t藏\tcang\n");               // 放出“坏词”
        c.mapping("mao\t🐱\n");                    // 删掉“鸟”
        go(2);
        for (Device * d : all) {
            CHECK_EQ(d->count("ni hao", "你好"), -6);
            CHECK_EQ(d->cold(), "hide\t藏\tcang\n");
            CHECK(d->mapping().find("niao") == std::string::npos);
        }
        // 恢复传到
        a.restore("ni hao", "你好");
        b.cold("drop\t坏词\nhide\t藏\tcang\n");
        a.mapping("mao\t🐱\nniao\t🐦\n");
        go(2);
        for (Device * d : all) {
            CHECK_EQ(d->count("ni hao", "你好"), 7);
            CHECK(d->cold().find("drop\t坏词") != std::string::npos);
            CHECK(d->mapping().find("niao\t🐦") != std::string::npos);
        }
        const auto words_of = [](Device & d) { std::string s = d.all(); return s.substr(0, s.find('|')); };
        CHECK(words_of(a) == words_of(b) && words_of(b) == words_of(c));
    } while (std::next_permutation(order.begin(), order.end()));
}

void test_only_own_changes() {
    g_case = "own_changes";
    Memory cloud;
    Device a("own_a"), b("own_b"), c("own_c");
    join_all(a, {&b, &c});
    a.type("a", "啊", 2);
    b.type("bo", "波", 2);
    b.recent("1700000000\t波");
    settle(cloud, {&a, &b, &c});

    // 只有 a 打了字，只有 a 上传
    a.type("xin ci", "新词", 1);
    cloud.log.clear();
    settle(cloud, {&a, &b, &c}, 1);
    CHECK_EQ(cloud.count("put"), 1);
    CHECK(std::count(cloud.log.begin(), cloud.log.end(), "put " + a.own()) == 1);
    CHECK(b.count("xin ci", "新词") == 1 && c.count("xin ci", "新词") == 1);
    cloud.log.clear();
    settle(cloud, {&a, &b, &c}, 2);
    CHECK_EQ(cloud.count("put"), 0);
    // 重启后也不会凭空多出改动
    for (Device * d : {&a, &b, &c}) d->reopen();
    settle(cloud, {&a, &b, &c}, 1);
    CHECK_EQ(cloud.count("put"), 0);

    // b 经蓝牙收到了 phone 的词：算 b 的新改动，经 b 传到别的设备
    Device phone("own_phone");
    phone.type("shou ji", "手机", 4);
    std::vector<UserWords::Entry> got;
    phone.words().each([&](const WordKey & k, const UserWords::Record & r) { got.push_back({k, r}); });
    b.words().merge(got, phone.words().tick());
    cloud.log.clear();
    settle(cloud, {&b, &a, &c}, 1);
    CHECK_EQ(cloud.count("put"), 1);
    CHECK(a.count("shou ji", "手机") == 4 && c.count("shou ji", "手机") == 4);

    // 别的设备的内容不变时不重复并入
    const int merges = a.merges;
    settle(cloud, {&a}, 2);
    CHECK_EQ(a.merges, merges);
    // 其余三类单独改动也会上传
    for (int i = 0; i < 3; i++) {
        if (i == 0) a.cold("drop\t坏词\n");
        else if (i == 1) a.recent("1700000120\t新词");
        else a.mapping("niao\t🐦\n");
        cloud.log.clear();
        settle(cloud, {&a, &b}, 1);
        CHECK_EQ(cloud.count("put"), 1);
        CHECK(i == 0 ? b.cold() == a.cold() : i == 1 ? b.recent() == a.recent() : b.mapping() == a.mapping());
    }
}

void test_typed_during_sync() {
    g_case = "typing";
    Memory cloud;
    Device a("typing_a"), b("typing_b");
    join_all(a, {&b});
    b.type("bo", "波");
    CHECK(b.run(cloud).ok);
    a.type("a", "啊");
    // 每次取完内容、放开锁之后都接着打一个字：这次的包里可以没有，但下一轮必须传上去
    int typed = 0;
    a.on_exchanged = [&] { a.type("bian da", "边打", 1); typed++; };
    CHECK(a.run(cloud).ok);
    CHECK(typed > 0);
    CHECK_EQ(cloud.count("put"), 2);                          // b 一次，a 一次：一直在打字也不会反复上传
    a.on_exchanged = nullptr;
    const auto in_cloud = peek(a, a.own(), cloud.files[a.own()].data).parts[sy::kWords];
    CHECK(in_cloud.find("\t边打\tc=" + std::to_string(typed) + " ") == std::string::npos);
    CHECK(a.run(cloud).ok);
    CHECK(b.run(cloud).ok);
    CHECK_EQ(b.count("bian da", "边打"), typed);
    cloud.log.clear();
    settle(cloud, {&a, &b}, 2);
    CHECK_EQ(cloud.count("put"), 0);
}

void test_damaged() {
    g_case = "damaged";
    Memory cloud;
    Device a("damaged_a"), b("damaged_b"), c("damaged_c");
    join_all(a, {&b, &c});
    b.type("bo", "波", 2);
    c.type("ci", "词", 2);
    settle(cloud, {&c, &b}, 1);                              // c 的包里没有 b 的内容
    const std::string good = cloud.files[b.own()].data, space = a.state().cur->key.id;
    const std::string before = a.all();
    std::string flipped = good;
    flipped[good.size() / 2] = static_cast<char>(flipped[good.size() / 2] ^ 0x40);
    Device stranger("damaged_x");
    CHECK(stranger.sync().create() == Status::Ok);
    sy::Bundle foreign;
    foreign.seq = 1;
    foreign.marker = "x";
    foreign.parts[sy::kWords] = "#@/db_type\tuserdb\nhuai \t坏\tc=9 d=1 t=9\n";
    const std::string slot = b.state().cur->slot;
    for (const std::string & bad : {good.substr(0, good.size() / 2), std::string(), flipped, cloud.files[c.own()].data,
                                    sy::seal_bundle(stranger.state().cur->key, slot, foreign)}) {
        const auto keep = cloud.files;
        cloud.files.erase(c.own());
        cloud.set(b.own(), bad);
        Device d("damaged_d");
        CHECK(d.sync().join(a.sync().code()) == Status::Ok);
        CHECK(d.run(cloud).ok);
        CHECK_EQ(d.all(), before);                            // 什么都没并进来
        CHECK(d.status_has("\"state\":\"partial\"") && d.status_has("\"trouble\":\"damaged\""));
        cloud.set(c.own(), keep.at(c.own()).data);
        CHECK(d.run(cloud).ok);
        CHECK(d.count("ci", "词") == 2 && d.count("bo", "波") == 0);   // 别的设备的照常合并
        // 那台重新传好后就恢复
        cloud.set(b.own(), good);
        CHECK(d.run(cloud).ok);
        CHECK(d.count("bo", "波") == 2 && d.status_has("\"state\":\"ok\""));
        cloud.files = keep;
    }
    // 服务器一直不变的坏包，每次同步最多多下载一次，不会没完没了
    cloud.set(b.own(), flipped);
    CHECK(a.run(cloud).ok);
    cloud.log.clear();
    CHECK(a.run(cloud).ok);
    CHECK(std::count(cloud.log.begin(), cloud.log.end(), "get " + b.own()) <= 2);
    // 冲突副本、别的空间、别的文件都不碰
    cloud.set(b.own(), good);
    cloud.set(space + "-" + slot + " (冲突文件).szsync", good);
    cloud.set("notes.txt", "x");
    cloud.set(sy::bundle_name("ffffffffffffffff", slot), good);
    cloud.log.clear();
    CHECK(a.run(cloud).ok);
    for (const auto & l : cloud.log) CHECK(l.find("冲突") == std::string::npos && l.find("notes") == std::string::npos && l.find("ffffffffffffffff") == std::string::npos);
    CHECK(a.status_has("\"state\":\"ok\""));
}

void test_newer_and_rollback() {
    g_case = "newer";
    Memory cloud;
    Device a("newer_a"), b("newer_b");
    join_all(a, {&b});
    b.type("bo", "波", 2);
    settle(cloud, {&b, &a}, 1);
    const std::string old = cloud.files[b.own()].data;
    b.type("bo", "波", 3);
    settle(cloud, {&b, &a}, 1);
    CHECK_EQ(a.count("bo", "波"), 5);
    // 服务器退回旧包：跳过并提示
    a.forget("bo", "波");
    CHECK(a.run(cloud).ok);
    const std::string before = a.all(), fine = cloud.files[b.own()].data;
    cloud.set(b.own(), old);
    CHECK(a.run(cloud).ok);
    CHECK_EQ(a.all(), before);
    CHECK(a.status_has("\"trouble\":\"rollback\""));
    cloud.set(b.own(), fine);
    CHECK(a.run(cloud).ok);
    CHECK(a.status_has("\"state\":\"ok\""));
    // 更高的格式版本：不合并，说得出是哪台
    const auto s = b.state();
    cloud.set(b.own(), wrap(s.cur->key, s.cur->slot, sy::pack(u32(9) + item("name", "新版设备") + item("word", "?"))));
    CHECK(a.run(cloud).ok);
    CHECK_EQ(a.all(), before);
    CHECK(a.status_has("\"trouble\":\"newer\"") && a.status_has("新版设备") && a.status_has("\"state\":\"partial\""));
}

void test_clone() {
    g_case = "clone";
    Memory cloud;
    Device a("clone_a"), b("clone_b");
    join_all(a, {&b});
    a.type("a", "啊", 2);
    settle(cloud, {&a, &b}, 1);
    // 整台克隆：词库与同步记录都一样
    const fs::path twin_dir = g_root / "clone_twin";
    fs::remove_all(twin_dir);
    fs::copy(a.dir(), twin_dir, fs::copy_options::recursive);
    Device twin("clone_twin", twin_dir);
    const std::string shared = a.own();
    CHECK_EQ(twin.own(), shared);
    a.type("jia", "甲", 1);
    twin.type("yi", "乙", 1);
    CHECK(a.run(cloud).ok);
    CHECK_EQ(a.own(), shared);                                // 自己写的不会误判
    CHECK(twin.run(cloud).ok);
    CHECK(twin.own() != shared);                              // 发现后换了槽位，没有盖掉 a 的包
    CHECK_EQ(twin.count("jia", "甲"), 1);
    settle(cloud, {&a, &twin, &b}, 2);
    CHECK_EQ(a.own(), shared);
    for (Device * d : {&a, &b, &twin}) CHECK(d->count("jia", "甲") == 1 && d->count("yi", "乙") == 1);

    // 平时同步只在开头读一次本机的包，上传前不再下载
    a.type("bing", "丙", 1);
    fs::remove(a.dir() / "suzu_sync" / "offline" / "remote.tsv");
    cloud.log.clear();
    CHECK(a.run(cloud).ok);
    CHECK_EQ(std::count(cloud.log.begin(), cloud.log.end(), "get " + shared), 1);
    CHECK_EQ(std::count(cloud.log.begin(), cloud.log.end(), "put " + shared), 1);
}

void test_written_but_failed() {
    g_case = "written";
    for (const bool reread : {true, false}) {
        Memory cloud;
        Device a("written_a"), b("written_b");
        join_all(a, {&b});
        a.type("a", "啊", 1);
        CHECK(a.run(cloud).ok);
        const std::string own = a.own();
        // 已经写进去，却返回错误。读回也不通时（reread 为 false）只能报失败
        bool down = false;
        cloud.after_put = [&](const std::string &) { down = !reread; return rm::Error::Other; };
        cloud.before = [&](const std::string &, const std::string &) { return down ? rm::Error::Network : rm::Error::None; };
        a.type("a", "啊", 1);
        const auto r = a.run(cloud);
        CHECK_EQ(r.ok, reread);
        if (!reread) CHECK(a.status_has("\"state\":\"waiting\"") && a.status_has("\"error\":\"other\""));
        cloud.after_put = nullptr;
        cloud.before = nullptr;
        a.reopen();
        a.type("a", "啊", 1);
        CHECK(a.run(cloud).ok);
        CHECK(a.status_has("\"state\":\"ok\""));
        CHECK_EQ(a.own(), own);                               // 没有误认成克隆机
        CHECK_EQ(cloud.files.size(), size_t(1));
        CHECK(b.run(cloud).ok);
        CHECK_EQ(b.count("a", "啊"), 3);
    }
    // 写了好几份都没传上去，之后才发现其中较早的一份其实到了
    Memory cloud;
    Device a("written_late");
    CHECK(a.sync().create() == Status::Ok);
    CHECK(a.run(cloud).ok);
    const std::string own = a.own();
    std::string late;
    for (int i = 0; i < 4; i++) {
        a.type("a", "啊", 1);
        cloud.before = [&](const std::string & op, const std::string &) { return op == "put" ? rm::Error::Full : rm::Error::None; };
        CHECK(a.run(cloud).failure.error == rm::Error::Full);
        if (i == 1) late = slurp(a.dir() / "suzu_sync" / "offline" / "out" / own);
    }
    CHECK(a.status_has("\"error\":\"full\"") && a.status_has("\"pending\":true"));
    cloud.before = nullptr;
    cloud.set(own, late);
    CHECK(a.run(cloud).ok);
    CHECK_EQ(a.own(), own);
    CHECK(peek(a, own, cloud.files[own].data).parts[sy::kWords].find("c=4 ") != std::string::npos);
}

void test_own_damaged() {
    g_case = "own_damaged";
    Memory cloud;
    Device a("own_damaged_a");
    CHECK(a.sync().create() == Status::Ok);
    a.type("a", "啊", 1);
    CHECK(a.run(cloud).ok);
    const std::string own = a.own(), good = cloud.files[own].data;
    cloud.set(own, good.substr(0, 40));
    cloud.log.clear();
    CHECK(a.run(cloud).ok);
    CHECK_EQ(cloud.count("put"), 1);
    CHECK_EQ(a.own(), own);
    CHECK_EQ(cloud.files[own].data, good);
    // 只是下载时坏了一次，远端是好的：重新下载就行，不重传
    fs::remove(a.dir() / "suzu_sync" / "offline" / "remote.tsv");
    CHECK(a.run(cloud).ok);
    struct Flaky final : rm::Store {
        Memory & m;
        std::string name;
        int left = 1;
        Flaky(Memory & m, std::string n) : m(m), name(std::move(n)) {}
        rm::Result list(std::vector<rm::Entry> * out) override { return m.list(out); }
        rm::Result get(const std::string & n, std::string * d) override {
            const auto r = m.get(n, d);
            if (n == name && left-- > 0) d->resize(d->size() / 2);
            return r;
        }
        rm::Result put(const std::string & n, const std::string & d) override { return m.put(n, d); }
        rm::Result remove(const std::string & n) override { return m.remove(n); }
    } flaky(cloud, own);
    fs::remove(a.dir() / "suzu_sync" / "offline" / "remote.tsv");
    cloud.log.clear();
    CHECK(a.run(flaky).ok);
    CHECK_EQ(cloud.count("put"), 0);
    // 远端没有了：照常传上去
    cloud.files.clear();
    CHECK(a.run(cloud).ok);
    CHECK_EQ(cloud.files.count(own), size_t(1));
}

void test_list_hides() {
    g_case = "list_hides";
    Memory cloud;
    Device a("hides_a"), b("hides_b");
    join_all(a, {&b});
    b.type("bo", "波", 1);
    settle(cloud, {&b, &a}, 1);
    cloud.hidden = {b.own(), a.own()};
    b.type("bo", "波", 1);
    cloud.log.clear();
    CHECK(b.run(cloud).ok && a.run(cloud).ok);
    CHECK_EQ(a.count("bo", "波"), 2);                          // 按文件名直接读到了
    CHECK_EQ(cloud.count("put"), 1);                          // a 自己的包也没被当成丢了
    CHECK_EQ(a.state().cur->slots.size(), size_t(1));
    // 读不到不等于没有；确实没有了才忘掉
    cloud.before = [&](const std::string & op, const std::string & name) { return op == "get" && name == b.own() ? rm::Error::Other : rm::Error::None; };
    CHECK(!a.run(cloud).ok);
    CHECK_EQ(a.state().cur->slots.size(), size_t(1));
    CHECK(a.run(cloud, {Task::Rotate, "", true}).error.size() > 0);   // 没读全，哪怕用户坚持也不更换
    CHECK(!a.state().next);
    CHECK(!a.run(cloud, {Task::RemoveDevice, b.state().cur->slot, true}).ok);
    CHECK_EQ(cloud.count("remove"), 0);
    cloud.before = nullptr;
    cloud.files.erase(b.own());
    CHECK(a.run(cloud).ok);
    CHECK_EQ(a.state().cur->slots.size(), size_t(0));
}

void test_parts() {
    g_case = "parts";
    for (int part = 0; part < sy::kParts; part++) {
        Memory cloud;
        Device a("parts_a"), b("parts_b");
        join_all(a, {&b});
        const auto edit = [](Device & d, const std::string & w) {
            d.type("ci", w, 1);
            d.cold(d.cold() + "drop\t" + w + "\n");
            d.recent("1700000000\t" + w);
            d.mapping(d.mapping() + "k\t" + w + "\n");
        };
        const auto has = [&](Device & d, const std::string & w) {
            return part == sy::kWords ? d.count("ci", w) != 0 : (part == sy::kCold ? d.cold() : part == sy::kRecent ? d.recent() : d.mapping()).find(w) != std::string::npos;
        };
        const auto carried = [&](Device & d) { return !peek(d, d.own(), cloud.files[d.own()].data).parts[static_cast<size_t>(part)].empty(); };
        edit(a, "甲");
        settle(cloud, {&a, &b}, 1);
        CHECK(carried(a) && has(b, "甲"));

        // 关掉：远端本机的包里立即没有这一类，别的类还在
        const std::string key = std::string("{\"") + sy::kPartNames[part] + "\":";
        CHECK(a.sync().set_parts(key + "false}") == Status::Ok);
        CHECK(a.run(cloud).ok);
        const auto now = peek(a, a.own(), cloud.files[a.own()].data).parts;
        for (int i = 0; i < sy::kParts; i++) CHECK_EQ(now[static_cast<size_t>(i)].empty(), i == part);
        CHECK(has(b, "甲"));                                   // 已经传到的留着
        // 不收也不发
        edit(b, "乙");
        edit(a, "丙");
        settle(cloud, {&b, &a, &b}, 1);
        CHECK(!has(a, "乙") && !has(b, "丙"));
        // 重新打开：b 的包没有变，也要补上
        const std::string same = cloud.files[b.own()].data;
        CHECK(a.sync().set_parts(key + "true}") == Status::Ok);
        cloud.log.clear();
        CHECK(a.run(cloud).ok);
        CHECK_EQ(cloud.files[b.own()].data, same);
        CHECK(has(a, "乙") && carried(a));
        CHECK(b.run(cloud).ok);
        CHECK(has(b, "丙"));
        cloud.log.clear();
        settle(cloud, {&a, &b}, 2);
        CHECK_EQ(cloud.count("put"), 0);
    }
}

void test_remove_device() {
    g_case = "remove_device";
    Memory cloud;
    Device a("remove_a"), b("remove_b"), c("remove_c");
    join_all(a, {&b, &c});
    b.type("bo", "波", 2);
    b.mapping("niao\t🐦\n");
    settle(cloud, {&b, &a}, 1);
    const std::string theirs = b.own(), slot = b.state().cur->slot;
    // 本机关掉的类别没有合并：先说明，不删
    CHECK(a.sync().set_parts("{\"mapping\":false}") == Status::Ok);
    b.mapping("niao\t🐦\nmao\t🐱\n");
    CHECK(b.run(cloud).ok);
    auto r = a.run(cloud, {Task::RemoveDevice, slot, false});
    CHECK(!r.ok && r.blocked == std::vector<std::string>{slot});
    CHECK(a.status_has("\"unmerged\":[\"mapping\"]"));
    CHECK_EQ(cloud.files.count(theirs), size_t(1));
    // 打开后能合并，就可以删了。删之前 a 的包里要已经有 b 的内容，没见过 b 的 c 才拿得到
    CHECK(a.sync().set_parts("{\"mapping\":true}") == Status::Ok);
    std::vector<std::string> order;
    cloud.before = [&](const std::string & op, const std::string &) {
        if (op == "remove") CHECK(peek(a, a.own(), cloud.files[a.own()].data).parts[sy::kWords].find("波") != std::string::npos);
        return rm::Error::None;
    };
    CHECK(a.run(cloud, {Task::RemoveDevice, slot, false}).ok);
    cloud.before = nullptr;
    CHECK_EQ(cloud.files.count(theirs), size_t(0));
    CHECK_EQ(cloud.count("remove"), 1);
    CHECK(!a.status_has(slot));
    CHECK(c.run(cloud).ok);
    CHECK(c.count("bo", "波") == 2 && c.mapping().find("mao") != std::string::npos);
    CHECK(!a.run(cloud, {Task::RemoveDevice, "0000000000000000", false}).ok);
    CHECK(!a.run(cloud, {Task::RemoveDevice, a.state().cur->slot, true}).ok);
    CHECK_EQ(cloud.files.count(a.own()), size_t(1));

    // 读不了的默认不删，用户坚持才删
    const std::string bad_slot = c.state().cur->slot;
    cloud.set(c.own(), "broken");
    r = a.run(cloud, {Task::RemoveDevice, bad_slot, false});
    CHECK(!r.ok && r.blocked.size() == 1 && cloud.files.count(c.own()));
    CHECK(a.run(cloud, {Task::RemoveDevice, bad_slot, true}).ok);
    CHECK(!cloud.files.count(c.own()));

    // 删之前那台又传了新内容：先合并再删
    CHECK(b.run(cloud).ok && a.run(cloud).ok);
    b.type("wan", "晚", 1);
    const std::string kept = cloud.files[b.own()].data;
    CHECK(b.run(cloud).ok);
    const std::string newer = cloud.files[b.own()].data;
    cloud.set(b.own(), kept);
    int gets = 0;
    cloud.before = [&](const std::string & op, const std::string & name) {
        if (op == "get" && name == b.own() && ++gets == 2) cloud.set(b.own(), newer);
        return rm::Error::None;
    };
    CHECK(a.run(cloud, {Task::RemoveDevice, b.state().cur->slot, false}).ok);
    cloud.before = nullptr;
    CHECK(!cloud.files.count(b.own()));
    CHECK_EQ(a.count("wan", "晚"), 1);
    CHECK(peek(a, a.own(), cloud.files[a.own()].data).parts[sy::kWords].find("晚") != std::string::npos);
}

void test_rotate() {
    g_case = "rotate";
    Memory cloud;
    Device a("rotate_a"), b("rotate_b"), c("rotate_c"), d("rotate_d");
    join_all(a, {&b, &c, &d});
    a.type("a", "啊", 1);
    settle(cloud, {&a, &b, &c, &d}, 1);
    const std::string old_code = a.sync().code(), old_space = a.state().cur->key.id;
    b.type("bo", "波", 2);                                    // 还没被 a 合并
    CHECK(b.run(cloud).ok);
    c.type("li xian", "离线", 3);                              // 一直没传
    CHECK(a.run(cloud, {Task::Rotate, "", false}).ok);
    const std::string code = a.sync().code();
    CHECK(code != old_code);
    CHECK_EQ(a.count("bo", "波"), 2);
    CHECK(cloud.files.count(old_space + ".moved"));
    CHECK(peek(a, a.own(), cloud.files[a.own()].data).parts[sy::kWords].find("波") != std::string::npos);
    CHECK(a.status_has("\"old_spaces\":1"));
    for (const auto & [name, f] : cloud.files) CHECK(f.data.find(code) == std::string::npos);

    // 别的设备停下来，不再上传，也不能在旧码上再换一次
    b.type("bo", "波", 1);
    cloud.log.clear();
    CHECK(b.run(cloud).moved);
    CHECK(b.status_has("\"state\":\"moved\"") && b.status_has("\"moved_by\":\"rotate_a\""));
    CHECK(b.run(cloud, {Task::Rotate, "", true}).busy);
    CHECK_EQ(cloud.count("put"), 0);
    CHECK(b.sync().join(old_code) == Status::Invalid);
    // 重新加入，这期间打的词一起传上去
    CHECK(b.sync().join(code) == Status::Ok);
    settle(cloud, {&b, &a}, 2);
    CHECK_EQ(a.count("bo", "波"), 3);
    CHECK_EQ(a.all(), b.all());

    // 换码后才传进旧空间的内容（那台没看到标记），清理时先合并再删
    const std::string mark = cloud.files[old_space + ".moved"].data;
    cloud.files.erase(old_space + ".moved");
    d.type("wan dao", "晚到", 2);
    CHECK(d.run(cloud).ok);
    cloud.set(old_space + ".moved", mark);
    cloud.before = [&](const std::string & op, const std::string &) {
        if (op == "remove") CHECK(peek(a, a.own(), cloud.files[a.own()].data).parts[sy::kWords].find("晚到") != std::string::npos);
        return rm::Error::None;
    };
    CHECK(a.run(cloud, {Task::CleanOld, "", false}).ok);
    cloud.before = nullptr;
    CHECK_EQ(a.count("wan dao", "晚到"), 2);
    for (const auto & [name, f] : cloud.files) CHECK(name.compare(0, 16, old_space) != 0 || name == old_space + ".moved");
    CHECK(cloud.files.count(old_space + ".moved"));
    CHECK(a.status_has("\"old_spaces\":0"));
    CHECK(slurp(a.state_file()).find(old_code) == std::string::npos);

    // 很久没开机的设备回来：停在提示上，不把旧文件传回去
    const size_t files = cloud.files.size();
    CHECK(c.run(cloud).moved);
    CHECK_EQ(cloud.files.size(), files);
    CHECK(c.sync().join(code) == Status::Ok);
    settle(cloud, {&c, &a, &b}, 2);
    CHECK_EQ(b.count("li xian", "离线"), 3);
    CHECK_EQ(a.all(), c.all());

    // 有包读不了：说明是哪台，由用户决定
    cloud.set(c.own(), "broken");
    const auto r = a.run(cloud, {Task::Rotate, "", false});
    CHECK(!r.ok && r.blocked == std::vector<std::string>{c.state().cur->slot});
    CHECK_EQ(a.sync().code(), code);
    CHECK(a.run(cloud, {Task::Rotate, "", true}).ok);
    CHECK(a.sync().code() != code);
    CHECK(cloud.files.count(c.own()));                         // 旧文件留到用户清理
    CHECK(a.run(cloud, {Task::CleanOld, "", false}).blocked.size() == 1);
    CHECK(cloud.files.count(c.own()));
    CHECK(a.run(cloud, {Task::CleanOld, "", true}).ok);
    CHECK(!cloud.files.count(c.own()));
}

void test_rotate_offline() {
    g_case = "rotate_offline";
    Memory cloud;
    Device a("rotoff_a"), b("rotoff_b");
    join_all(a, {&b});
    b.type("bo", "波", 1);
    settle(cloud, {&a, &b}, 1);
    const std::string code = a.sync().code(), old_own = a.own();
    // 连不上时不更换
    cloud.before = [](const std::string &, const std::string &) { return rm::Error::Network; };
    CHECK(!a.run(cloud, {Task::Rotate, "", false}).ok);
    CHECK(!a.state().next && a.sync().code() == code);
    // 新包传不上去：仍用旧码，新码先存着
    cloud.before = [&](const std::string & op, const std::string & name) {
        return op == "put" && name.compare(0, 16, old_own.substr(0, 16)) != 0 ? rm::Error::Full : rm::Error::None;
    };
    CHECK(!a.run(cloud, {Task::Rotate, "", false}).ok);
    CHECK(a.sync().code() == code && a.state().next);
    const std::string next = a.state().next->code;
    CHECK(!cloud.files.count(old_own.substr(0, 16) + ".moved"));
    a.type("a", "啊", 1);
    CHECK(!a.run(cloud).ok);
    CHECK(b.run(cloud).ok && b.count("a", "啊") == 1);         // 旧空间照常同步
    a.reopen();
    cloud.before = nullptr;
    CHECK(a.run(cloud).ok);                                   // 平时的同步就会接着做完，用的是同一个新码
    CHECK_EQ(a.sync().code(), next);
    CHECK(b.run(cloud).moved);

    // 两台同时更换：各有一个新空间，其中一台重新加入另一台即可
    CHECK(b.sync().join(next) == Status::Ok);
    settle(cloud, {&a, &b}, 2);
    bool once = false;
    cloud.before = [&](const std::string & op, const std::string & name) {
        if (op == "put" && name.find(".moved") != std::string::npos && !once) {
            once = true;
            cloud.before = nullptr;
            CHECK(b.run(cloud, {Task::Rotate, "", false}).ok);
        }
        return rm::Error::None;
    };
    CHECK(a.run(cloud, {Task::Rotate, "", false}).ok);
    CHECK(once && a.sync().code() != b.sync().code());
    CHECK(b.sync().join(a.sync().code()) == Status::Ok);
    b.type("he", "合", 1);
    settle(cloud, {&b, &a}, 2);
    CHECK_EQ(a.count("he", "合"), 1);
}

// 在每一次落盘之前中断一次，重启后再同步，结果都要与没有中断过一样
void test_interrupted() {
    g_case = "interrupted";
    enum { kSync, kClean, kRotate, kRemove, kScenes };
    for (int scene = 0; scene < kScenes; scene++) {
        int points = 0;
        for (int stop = 1; stop < 200; stop++) {
            Memory cloud;
            Device a("cut_a"), b("cut_b"), c("cut_c");
            join_all(a, {&b, &c});
            a.type("a", "啊", 1);
            a.cold("drop\t甲\n");
            settle(cloud, {&a, &b, &c}, 1);
            if (scene == kClean) CHECK(a.run(cloud, {Task::Rotate, "", false}).ok);
            b.type("bo", "波", 2);
            b.cold("drop\t乙\ndrop\t甲\n");
            b.mapping("niao\t🐦\n");
            if (scene != kClean) CHECK(b.run(cloud).ok);
            a.type("xin", "新", 3);
            a.cold("hide\t丙\tbing\n");                        // 放出“甲”
            const std::string code = a.sync().code();
            Task task;
            if (scene == kRotate) task.kind = Task::Rotate;
            if (scene == kClean) task.kind = Task::CleanOld;
            if (scene == kRemove) task = {Task::RemoveDevice, c.state().cur->slot, false};
            int n = 0;
            std::string next;
            a.sync().before_write = [&](const char *) { return ++n != stop; };
            (void)a.run(cloud, task);
            a.sync().before_write = nullptr;
            const bool cut = n >= stop;
            if (scene == kRotate && a.state().next) next = a.state().next->code;
            a.reopen();
            // 已经做完、只差记一笔的，不用再要求一次
            if (scene == kRemove && !a.state().cur->slots.count(task.slot)) task = {};
            CHECK(a.run(cloud, a.sync().code() != code ? Task{} : task).ok);
            if (scene == kRotate) {
                if (!next.empty()) CHECK_EQ(a.sync().code(), next);
                CHECK(a.sync().code() != code);
                CHECK(b.run(cloud).moved);
                CHECK(b.sync().join(a.sync().code()) == Status::Ok);
            }
            if (scene == kClean) {
                CHECK(a.status_has("\"old_spaces\":0"));
                CHECK(b.run(cloud).moved);
                CHECK(b.sync().join(a.sync().code()) == Status::Ok);
            }
            settle(cloud, {&a, &b}, 2);
            CHECK(a.count("a", "啊") == 1 && a.count("bo", "波") == 2 && a.count("xin", "新") == 3);
            CHECK_EQ(a.cold(), "drop\t乙\nhide\t丙\tbing\n");
            CHECK_EQ(a.all(), b.all());
            CHECK(a.status_has("\"state\":\"ok\""));
            cloud.log.clear();
            settle(cloud, {&a, &b}, 2);
            CHECK_EQ(cloud.count("put"), 0);
            if (!cut) break;
            points++;
        }
        CHECK(points > 4 && points < 199);
    }
    // 小黑屋词表换好、状态表还没写就断了：下次不能把刚收到的规则当成本机删掉的
    Memory cloud;
    Device a("cut_cold_a"), b("cut_cold_b");
    join_all(a, {&b});
    settle(cloud, {&a, &b}, 1);
    const fs::path table = a.dir() / "suzu_sync" / "cold_state.tsv";
    const std::string before = slurp(table);
    b.cold("drop\t乙\n");
    settle(cloud, {&b, &a}, 1);
    if (before.empty()) fs::remove(table); else spit(table, before);
    a.reopen();
    settle(cloud, {&a, &b}, 2);
    CHECK(a.cold() == "drop\t乙\n" && b.cold() == "drop\t乙\n");
}

void test_transfer_errors() {
    g_case = "transfer";
    using rm::Error;
    Memory cloud;
    Device a("transfer_a"), b("transfer_b"), c("transfer_c");
    join_all(a, {&b, &c});
    b.type("bo", "波", 1);
    c.type("ci", "词", 1);
    settle(cloud, {&c, &b}, 1);                              // c 的包里没有 b 的内容
    // 密码不对：第一个请求之后就停，不重试
    cloud.before = [](const std::string &, const std::string &) { return Error::Auth; };
    cloud.log.clear();
    auto r = a.run(cloud);
    CHECK(!r.ok && r.failure.error == Error::Auth);
    CHECK_EQ(cloud.log.size(), size_t(1));
    CHECK(a.status_has("\"error\":\"auth\"") && a.status_has("\"last_check_ms\":0"));
    // 一个包读不到，其余照常合并；本机改动也照常上传
    a.type("a", "啊", 1);
    cloud.before = [&](const std::string & op, const std::string & name) { return op == "get" && name == b.own() ? Error::Other : Error::None; };
    r = a.run(cloud);
    CHECK(!r.ok && a.count("ci", "词") == 1 && a.count("bo", "波") == 0);
    CHECK_EQ(cloud.files.count(a.own()), size_t(1));
    // 半路断网：不再逐个等超时，也不上传，已经下载好的先合并
    Device d("transfer_d");
    CHECK(d.sync().join(a.sync().code()) == Status::Ok);
    int gets = 0;
    cloud.before = [&](const std::string & op, const std::string & name) { return op == "get" && name.find(".szsync") != std::string::npos && ++gets > 2 ? Error::Network : Error::None; };
    cloud.log.clear();
    r = d.run(cloud);
    CHECK(r.failure.error == Error::Network && cloud.count("put") == 0);
    CHECK_EQ(gets, 3);
    CHECK(d.status_has("\"state\":\"waiting\""));
    cloud.before = nullptr;
    settle(cloud, {&a, &d}, 1);
    CHECK(d.count("bo", "波") == 1 && d.count("ci", "词") == 1 && a.status_has("\"state\":\"ok\"") && a.status_has("\"error\":\"\""));
    // 内容没变时只看列表和换码标记，不重复下载
    CHECK(a.run(cloud).ok && a.run(cloud).ok);
    cloud.log.clear();
    CHECK(a.run(cloud).ok);
    CHECK_EQ(cloud.log.size(), size_t(2));
    // 换了服务器：那边没有本机的包，要重新传；别的包哪怕版本标识碰巧相同，也要重新下载
    Memory other;
    b.type("bo", "波", 1);
    CHECK(rm::run(other, b, {}, "another").ok);
    other.files[b.own()].version = cloud.files[b.own()].version;
    CHECK(rm::run(other, a, {}, "another").ok);
    CHECK_EQ(other.files.count(a.own()), size_t(1));
    CHECK_EQ(a.count("bo", "波"), 2);
    // 取消
    const auto stopped = rm::run(cloud, a, {}, "server", [] { return true; });
    CHECK(stopped.failure.error == Error::Cancelled);

    CHECK(!rm::retry_after({Error::Auth, "", 0}, 1).allowed);
    CHECK_EQ(rm::retry_after({Error::Busy, "", 120}, 3).wait_s, 120);
    CHECK_EQ(rm::retry_after({Error::Busy, "", 0}, 1).wait_s, 1800);
    CHECK(rm::retry_after({Error::Busy, "", 0}, 2).wait_s > 1800);
    CHECK(rm::retry_after({Error::Network, "", 0}, 3).wait_s > rm::retry_after({Error::Network, "", 0}, 1).wait_s);
    CHECK(rm::retry_after({Error::Network, "", 0}, 1000000).wait_s <= 86400);

    const std::string s1(16, 'a'), s2(16, 'b');
    CHECK(rm::spaces_in({{s1 + "-" + s2 + ".szsync", ""}, {s2 + ".moved", ""}, {"notes.txt", ""}}) == std::vector<std::string>{s1});
}

void test_locks_and_runs() {
    g_case = "locks";
    Memory cloud;
    Device a("locks_a");
    sy::Plan p, q;
    CHECK(a.sync().begin({}, &p) == Status::NotJoined);
    CHECK(a.run(cloud).busy && cloud.log.empty());
    CHECK(a.sync().create() == Status::Ok && a.sync().create() == Status::Already);
    CHECK(a.sync().join(a.sync().code()) == Status::Already && a.sync().join("nope") == Status::Invalid);
    // 蓝牙同步占着：不排队，也没有动过任何东西
    CHECK(a.sync().begin({}, &p) == Status::Ok);
    {
        const auto bluetooth = a.gate->try_enter();
        CHECK(static_cast<bool>(bluetooth));
        CHECK(a.sync().advance(p.run, {}).busy);
        CHECK(a.sync().start_advance(p.run, {}) == Status::Busy);
        CHECK(!fs::exists(a.dir() / "suzu_sync" / "offline" / "out" / a.own()));
    }
    // 后台做一步：进行中时蓝牙拿不到，结果经事件给出
    std::mutex mu;
    std::condition_variable cv;
    std::string event;
    bool inside = false, held = false, refused = false;
    a.on_exchanged = [&] {
        inside = true;
        held = !a.gate->try_enter();
        refused = a.sync().set_parts("{\"cold\":false}") == Status::Busy && a.sync().leave() == Status::Busy && a.status_has("\"busy\":true");
    };
    a.on_event = [&](const std::string & e, const std::string & j) {
        if (e != "offline_step") return;
        std::lock_guard<std::mutex> lk(mu);
        event = j;
        cv.notify_all();
    };
    CHECK(a.sync().start_advance(p.run, {}) == Status::Ok);
    {
        std::unique_lock<std::mutex> lk(mu);
        CHECK(cv.wait_for(lk, std::chrono::seconds(20), [&] { return !event.empty(); }));
    }
    CHECK(inside && held && refused);
    sy::Step s;
    CHECK(sy::from_json(event, &s) && s.upload == std::vector<std::string>{a.own()});
    CHECK(static_cast<bool>(a.gate->try_enter()));            // 收到事件时已经放开
    a.on_exchanged = nullptr;
    a.on_event = nullptr;
    // 新任务开始后，旧任务的后续不再生效
    CHECK(a.sync().begin({}, &q) == Status::Ok && q.run != p.run);
    CHECK(!a.sync().advance(p.run, {}).error.empty());
    a.sync().end(p.run, "network");
    CHECK(!a.status_has("network"));
    CHECK(a.sync().advance(q.run, {}).error.empty());
}

void test_privacy() {
    g_case = "privacy";
    Memory cloud;
    Device a("privacy_a"), b("privacy_b");
    join_all(a, {&b});
    std::string events;
    a.on_event = [&](const std::string & e, const std::string & j) { events += e + j; };
    a.type("mi mi", "秘密词", 1);
    a.cold("drop\t秘密词\n");
    settle(cloud, {&a, &b}, 2);
    const std::string code = a.sync().code(), shown = sy::display_space_code(code);
    for (const std::string & text : {events, a.sync().status_json()}) CHECK(text.find(code) == std::string::npos && text.find(shown) == std::string::npos);
    for (const auto & [name, f] : cloud.files)
        CHECK(f.data.find("秘密词") == std::string::npos && f.data.find("privacy_a") == std::string::npos && f.data.find(code) == std::string::npos &&
              name.find("privacy") == std::string::npos);
    // 本机的同步目录里也没有明文
    for (const auto & e : fs::recursive_directory_iterator(a.dir() / "suzu_sync" / "offline"))
        if (e.is_regular_file()) CHECK(slurp(e.path()).find("秘密词") == std::string::npos);
#ifndef _WIN32
    CHECK(fs::status(a.state_file()).permissions() == (fs::perms::owner_read | fs::perms::owner_write));
#endif
    // 设备列表
    CHECK(a.status_has("\"self\":true,\"id\":\"sz-privacy_a\"") && a.status_has("\"name\":\"privacy_b\""));
    // 退出：同步码没了，词库还在
    CHECK(a.sync().leave() == Status::Ok);
    CHECK(!fs::exists(a.state_file()) && a.sync().code().empty() && a.status_has("\"joined\":false"));
    CHECK_EQ(a.count("mi mi", "秘密词"), 1);
    // 记录坏了：不当成没开启过去覆盖，也不同步
    const std::string saved = slurp(b.state_file());
    spit(b.state_file(), saved.substr(0, saved.size() / 2));
    b.reopen();
    CHECK(b.status_has("\"broken\":true") && b.run(cloud).busy);
    CHECK_EQ(slurp(b.state_file()), saved.substr(0, saved.size() / 2));
    CHECK(b.sync().join(code) == Status::Ok && b.run(cloud).ok);
}

// 停用后再加入同一个同步，还是原来那台设备
void test_rejoin() {
    g_case = "rejoin";
    Memory cloud;
    Device a("rejoin_a"), b("rejoin_b");
    join_all(a, {&b});
    a.type("jia", "甲", 1);
    settle(cloud, {&a, &b}, 2);
    const std::string code = a.sync().code(), own = b.own();
    b.type("yi", "乙", 1);
    CHECK(b.run(cloud).ok);
    CHECK(b.sync().leave() == Status::Ok);
    for (const auto & e : fs::recursive_directory_iterator(b.dir() / "suzu_sync" / "offline"))
        if (e.is_regular_file()) CHECK(slurp(e.path()).find(code) == std::string::npos);   // 同步码不留下
    b.type("bing", "丙", 1);
    b.reopen();
    CHECK(b.sync().join(code) == Status::Ok);
    CHECK_EQ(b.own(), own);
    settle(cloud, {&b, &a}, 2);
    CHECK_EQ(b.own(), own);                                   // 认得出远端那份是自己写的
    CHECK_EQ(cloud.files.size(), size_t{2});
    CHECK(a.count("yi", "乙") == 1 && a.count("bing", "丙") == 1 && b.count("jia", "甲") == 1);
    CHECK(a.status_has("\"state\":\"ok\""));

    // 停用期间别的设备清理了它的文件，加入后照常上传
    CHECK(b.sync().leave() == Status::Ok);
    cloud.files.erase(own);
    CHECK(b.sync().join(code) == Status::Ok && b.run(cloud).ok);
    CHECK(b.own() == own && cloud.files.count(own) == 1);

    // 停用期间那个包换成了别人写的（克隆机），不能盖掉
    CHECK(b.sync().leave() == Status::Ok);
    const fs::path twin_dir = g_root / "rejoin_twin";
    fs::remove_all(twin_dir);
    fs::copy(b.dir(), twin_dir, fs::copy_options::recursive);
    Device twin("rejoin_twin", twin_dir);
    CHECK(twin.sync().join(code) == Status::Ok);
    twin.type("ding", "丁", 1);
    CHECK(twin.run(cloud).ok);
    CHECK(b.sync().join(code) == Status::Ok && b.run(cloud).ok);
    CHECK(b.own() != own && twin.own() == own && b.count("ding", "丁") == 1);

    // 加入别的同步时用新编号
    Device c("rejoin_c");
    CHECK(c.sync().create() == Status::Ok);
    CHECK(b.sync().leave() == Status::Ok && b.sync().join(c.sync().code()) == Status::Ok);
    CHECK(b.own().find(b.state().cur->key.id) == 0 && b.own().find(own.substr(17)) == std::string::npos);
}

void test_words_rewound() {
    g_case = "rewound";
    Memory cloud;
    Device a("rewound_a"), b("rewound_b");
    join_all(a, {&b});
    b.type("bo", "波", 5);
    settle(cloud, {&b, &a}, 1);
    CHECK_EQ(a.count("bo", "波"), 5);
    // a 的词库换回了旧的：同一个包要重新并入，否则再也收不到
    a.words().clear();
    std::string err;
    const fs::path file = a.dir() / "suzu" / "user_words.tsv";
    CHECK(a.words().open("", &err));
    fs::remove(file);
    CHECK(a.words().open(file.u8string(), &err) && a.words().size() == 0);
    CHECK(a.run(cloud).ok);
    CHECK_EQ(a.count("bo", "波"), 5);
}

}  // namespace

int main(int argc, char ** argv) {
    g_root = argc > 1 ? fs::u8path(argv[1]) : fs::temp_directory_path() / "suzu_offline_sync_test";
    fs::create_directories(g_root);
    test_codes();
    test_invite();
    test_bundle();
    test_fixed_sample();
    test_three_devices();
    test_only_own_changes();
    test_typed_during_sync();
    test_damaged();
    test_newer_and_rollback();
    test_clone();
    test_written_but_failed();
    test_own_damaged();
    test_list_hides();
    test_parts();
    test_remove_device();
    test_rotate();
    test_rotate_offline();
    test_interrupted();
    test_transfer_errors();
    test_locks_and_runs();
    test_privacy();
    test_rejoin();
    test_words_rewound();
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
