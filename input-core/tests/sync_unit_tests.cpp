// 设备同步模块单元测试（ime-201）：配置同步、词典快照、加密通道、习惯合并与服务状态机。
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "settings/settings.h"
#include "sync/channel.h"
#include "sync/habits_sync.h"
#include "sync/mapping_sync.h"
#include "sync/service.h"
#include "sync/userdb_sync.h"
#include "util/json_lite.h"

namespace fs = std::filesystem;
using namespace suzu::input;

namespace {

int g_failed = 0, g_checks = 0;
const char * g_case = "";

#define CHECK(cond)                                                                       \
    do {                                                                                  \
        g_checks++;                                                                       \
        if (!(cond)) {                                                                    \
            g_failed++;                                                                   \
            std::fprintf(stderr, "FAIL [%s] %s:%d: %s\n", g_case, __FILE__, __LINE__, #cond); \
        }                                                                                 \
    } while (0)

#define CHECK_EQ(a, b)                                                                              \
    do {                                                                                            \
        g_checks++;                                                                                 \
        auto va_ = (a);                                                                             \
        auto vb_ = (b);                                                                             \
        if (!(va_ == vb_)) {                                                                        \
            g_failed++;                                                                             \
            std::ostringstream o_;                                                                  \
            o_ << va_ << " != " << vb_;                                                             \
            std::fprintf(stderr, "FAIL [%s] %s:%d: %s == %s (%s)\n", g_case, __FILE__, __LINE__, #a, #b, \
                         o_.str().c_str());                                                         \
        }                                                                                           \
    } while (0)

fs::path g_root;

fs::path fresh_dir(const char * name) {
    fs::path p = g_root / name;
    fs::remove_all(p);
    fs::create_directories(p);
    return p;
}

std::string slurp(const fs::path & p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream o;
    o << in.rdbuf();
    return o.str();
}

void spit(const fs::path & p, const std::string & s) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary);
    out << s;
}

void test_sync_settings_merge() {
    g_case = "sync_settings";
    namespace st = suzu::input::settings;
    const fs::path a = fresh_dir("sync_a"), b = fresh_dir("sync_b");
    std::string err;
    // GPU 加速跟设备走、选错修正提示只在 Android，桌面端都不导出
    std::string ea = st::export_shared(a.u8string());
    CHECK(ea.find("suzu_ai/hw_accel") == std::string::npos);
    CHECK(ea.find("suzu_fix/hint") == std::string::npos);
    CHECK(ea.find("suzu_fix/predict") == std::string::npos);
    CHECK(ea.find("key_binder/drop_cand") != std::string::npos);
    CHECK(ea.find("@t/") == std::string::npos);

    // A 的配置是很早以前改的，B 刚改过：用 A 覆盖 B，B 就变成 A 的样子，不看谁先谁后
    CHECK_EQ(st::write_json(a.u8string(), R"({"llm_rerank/typo":false,"llm_rerank/unified/top_gate":2.5})", &err), SUZU_OK);
    ea = st::export_shared(a.u8string());
    CHECK_EQ(st::write_json(b.u8string(), R"({"llm_rerank/unified/top_gate":4,"llm_rerank/unified/stick":3})", &err), SUZU_OK);
    std::vector<std::string> applied;
    CHECK_EQ(st::import_shared(b.u8string(), ea, st::kDesktop, &applied), SUZU_OK);
    std::string ra, rb;
    CHECK_EQ(st::read_json(a.u8string(), &ra), SUZU_OK);
    CHECK_EQ(st::read_json(b.u8string(), &rb), SUZU_OK);
    CHECK_EQ(ra, rb);
    CHECK(!applied.empty());
    // 再收一次同样的配置：值都没变，不算写入（前端不再每次同步都重新部署）
    CHECK_EQ(st::import_shared(b.u8string(), ea, st::kDesktop, &applied), SUZU_OK);
    CHECK(applied.empty());
    CHECK(rb.find(R"("llm_rerank/unified/top_gate":2.5)") != std::string::npos);
    CHECK(rb.find(R"("llm_rerank/unified/stick":1.5)") != std::string::npos);   // A 是默认值，同样覆盖
    // 只给出部分项时，没给出的项不动
    CHECK_EQ(st::import_shared(b.u8string(), R"({"llm_rerank/typo":true})", st::kDesktop, &applied), SUZU_OK);
    CHECK(applied == std::vector<std::string>{"llm_rerank/typo"});
    CHECK_EQ(st::read_json(b.u8string(), &rb), SUZU_OK);
    CHECK(rb.find(R"("llm_rerank/unified/top_gate":2.5)") != std::string::npos);

    // Android：快捷键、GPU 加速、中英混输、不合法的值、不认识的项都跳过
    const fs::path phone = fresh_dir("sync_phone");
    const std::string from_desktop =
        R"({"key_binder/drop_cand":"Control+k","suzu_ai/hw_accel":true,"llm_rerank/mixed_mode":2,)"
        R"("llm_rerank/long_sentence_keep":99,"no/such":1,"suzu_personal/pairs":false})";
    CHECK_EQ(st::import_shared(phone.u8string(), from_desktop, st::kAndroid, &applied), SUZU_OK);
    CHECK(applied == std::vector<std::string>{"suzu_personal/pairs"});
    CHECK(slurp(phone / "suzu_rank.yaml").find("suzu_personal/pairs") != std::string::npos);
    CHECK(!fs::exists(phone / "suzu_settings.yaml"));

    // 两个快捷键撞了：整批写不进去时逐项写，跳过撞的那一项
    const fs::path c = fresh_dir("sync_keys");
    CHECK_EQ(st::import_shared(c.u8string(),
                               R"({"key_binder/drop_cand":"Control+q","key_binder/hide_cand":"Control+q","llm_rerank/typo":false})",
                               st::kDesktop, &applied),
             SUZU_OK);
    CHECK_EQ(applied.size(), (size_t)2);
    CHECK(slurp(c / "suzu_settings.yaml").find("Control+q") != std::string::npos);
    CHECK_EQ(st::import_shared(c.u8string(), "not json", st::kDesktop, &applied), SUZU_E_INVALID_ARGUMENT);
}

void test_sync_userdb_snapshot() {
    g_case = "sync_userdb";
    namespace sy = suzu::input::sync;
    const fs::path u = fresh_dir("sync_userdb");
    const std::string sync_root = (u / "elsewhere").u8string();
    std::string sync_root_yaml;   // YAML 双引号里的反斜杠要转义（Windows 路径）
    for (char ch : sync_root) {
        if (ch == '\\') sync_root_yaml += '\\';
        sync_root_yaml += ch;
    }
    spit(u / "installation.yaml", "installation_id: \"me-1\"\nsync_dir: \"" + sync_root_yaml + "\"\n");
    CHECK_EQ(sy::installation_id(u.u8string()), std::string("me-1"));
    CHECK_EQ(sy::sync_dir(u.u8string()), sync_root);

    // 小狼毫导出的快照是 CRLF，Android 的词典名是 suzu：规范化后换成本机的 rime_ice
    const std::string phone = "# Rime user dictionary\r\n#@/db_name\tsuzu\r\n#@/db_type\tuserdb\r\n#@/tick\t42\r\n"
                              "ni hao \t你好\tc=3 d=1.2 t=40\r\n";
    std::string out, err;
    CHECK(sy::normalize_snapshot(phone, "rime_ice", &out, &err));
    CHECK(out.find('\r') == std::string::npos);
    CHECK(out.find("#@/db_name\trime_ice\n") != std::string::npos);
    CHECK(out.find("ni hao \t你好\tc=3 d=1.2 t=40\n") != std::string::npos);
    CHECK(!sy::normalize_snapshot("#@/db_name\tx\n#@/db_type\ttabledb\n", "rime_ice", &out, &err));
    CHECK(!sy::normalize_snapshot("hello", "rime_ice", &out, &err));

    CHECK_EQ(sy::stage_peer_snapshot(u.u8string(), "phone-2", "rime_ice", phone, &err), SUZU_OK);
    CHECK(slurp(fs::u8path(sync_root) / "phone-2" / "rime_ice.userdb.txt").find("#@/db_name\trime_ice") != std::string::npos);
    CHECK_EQ(sy::stage_peer_snapshot(u.u8string(), "me-1", "rime_ice", phone, &err), SUZU_E_INVALID_ARGUMENT);
    CHECK_EQ(sy::stage_peer_snapshot(u.u8string(), "../x", "rime_ice", phone, &err), SUZU_E_INVALID_ARGUMENT);
    CHECK_EQ(sy::stage_peer_snapshot(u.u8string(), "pc-3", "rime_ice", "junk", &err), SUZU_E_VALIDATION);
    CHECK(!fs::exists(fs::u8path(sync_root) / "pc-3"));
    // 解除配对后删掉对方的快照目录；本机 id 和不合法的 id 不动
    sy::remove_peer_snapshot(u.u8string(), "phone-2");
    CHECK(!fs::exists(fs::u8path(sync_root) / "phone-2"));
    sy::remove_peer_snapshot(u.u8string(), "..");
    CHECK(fs::exists(fs::u8path(sync_root)));

    std::string own;
    CHECK_EQ(sy::read_own_snapshot(u.u8string(), "rime_ice", &own), SUZU_E_NOT_FOUND);
    spit(fs::u8path(sync_root) / "me-1" / "rime_ice.userdb.txt", "#@/db_name\trime_ice\n#@/db_type\tuserdb\n");
    CHECK_EQ(sy::read_own_snapshot(u.u8string(), "rime_ice", &own), SUZU_OK);
    CHECK(own.find("rime_ice") != std::string::npos);
    // 没有 installation.yaml 时用 <用户目录>/sync，读不到本机 id
    const fs::path bare = fresh_dir("sync_bare");
    CHECK_EQ(sy::sync_dir(bare.u8string()), (bare / "sync").u8string());
    CHECK_EQ(sy::read_own_snapshot(bare.u8string(), "rime_ice", &own), SUZU_E_NOT_READY);
}


// 设备同步的传输（ime-201）：内存管道上握手与防篡改；两个服务在本机回环上配对、拒绝、同步、取消配对
namespace sync_test {
namespace sy = suzu::input::sync;

struct Pipe {
    std::mutex mu;
    std::condition_variable cv;
    std::deque<char> q;
    bool closed = false;
};
class MemStream final : public sy::Stream {
public:
    MemStream(std::shared_ptr<Pipe> in, std::shared_ptr<Pipe> out) : in_(std::move(in)), out_(std::move(out)) {}
    bool read_exact(void * buf, size_t n) override {
        std::unique_lock<std::mutex> lk(in_->mu);
        auto * p = static_cast<char *>(buf);
        while (n > 0) {
            if (!in_->cv.wait_for(lk, std::chrono::seconds(5), [&] { return !in_->q.empty() || in_->closed; })) return false;
            if (in_->q.empty()) return false;
            *p++ = in_->q.front();
            in_->q.pop_front();
            n--;
        }
        return true;
    }
    bool write_all(const void * buf, size_t n) override {
        std::lock_guard<std::mutex> lk(out_->mu);
        if (tamper_at >= 0 && written_ + n > size_t(tamper_at) && size_t(tamper_at) >= written_) {
            std::string b(static_cast<const char *>(buf), n);
            b[size_t(tamper_at) - written_] ^= 1;
            out_->q.insert(out_->q.end(), b.begin(), b.end());
            tamper_at = -1;
        } else {
            out_->q.insert(out_->q.end(), static_cast<const char *>(buf), static_cast<const char *>(buf) + n);
        }
        written_ += n;
        out_->cv.notify_all();
        return true;
    }
    void close() override {
        std::lock_guard<std::mutex> lk(out_->mu);
        out_->closed = true;
        out_->cv.notify_all();
    }
    // 从下一次写出算起的第 off 个字节翻转一位
    void tamper_next(long off) {
        std::lock_guard<std::mutex> lk(out_->mu);
        tamper_at = static_cast<long>(written_) + off;
    }
    long tamper_at = -1;

private:
    std::shared_ptr<Pipe> in_, out_;
    size_t written_ = 0;
};

class FakeHost final : public sy::Host {
public:
    explicit FakeHost(std::string snap, std::string cfg) : snap_(std::move(snap)), cfg_(std::move(cfg)) {}
    bool export_userdb(std::string * s, std::string *) override {
        std::lock_guard<std::mutex> lk(mu);
        exports++;
        *s = snap_;
        return true;
    }
    bool import_userdb(const std::string & peer, const std::string & s, std::string *) override {
        std::lock_guard<std::mutex> lk(mu);
        got_peer = peer;
        got_snap.push_back(s);
        return true;
    }
    std::string export_config() override { return cfg_; }
    std::string mapping_dir;
    bool export_mapping(std::string * out, std::string * err) override {
        if (!mapping_dir.empty()) return sy::export_mapping(mapping_dir, out, err);
        *out = "mapping-v1\n";
        return true;
    }
    bool import_mapping(const std::string & data, std::string * err) override {
        return mapping_dir.empty() || sy::merge_mapping(mapping_dir, data, err);
    }
    bool import_config(const std::string & c, std::string * applied, std::string *) override {
        std::lock_guard<std::mutex> lk(mu);
        got_cfg.push_back(c);
        *applied = "[\"llm_rerank/typo\"]";
        return true;
    }
    std::mutex mu;
    int exports = 0;
    std::string got_peer;
    std::vector<std::string> got_snap, got_cfg;

private:
    std::string snap_, cfg_;
};

struct Events {
    std::mutex mu;
    std::condition_variable cv;
    std::vector<std::pair<std::string, std::string>> list;
    sy::Service::Emit emit() {
        return [this](const std::string & e, const std::string & d) {
            std::lock_guard<std::mutex> lk(mu);
            list.emplace_back(e, d);
            cv.notify_all();
        };
    }
    // 等第 n 个名为 name 的事件（从 1 数），返回其内容；超时返回空
    std::string wait(const std::string & name, int n = 1, int ms = 10000) {
        std::unique_lock<std::mutex> lk(mu);
        std::string out;
        cv.wait_for(lk, std::chrono::milliseconds(ms), [&] {
            int k = 0;
            for (auto & e : list)
                if (e.first == name && ++k == n) {
                    out = e.second;
                    return true;
                }
            return false;
        });
        return out;
    }
    int count(const std::string & name) {
        std::lock_guard<std::mutex> lk(mu);
        int k = 0;
        for (auto & e : list) k += e.first == name;
        return k;
    }
};

std::string field(const std::string & json, const std::string & key) {
    std::vector<std::pair<std::string, suzu::input::json::Value>> kv;
    std::string err;
    if (!suzu::input::json::parse_flat_object(json, &kv, &err)) return {};
    for (auto & e : kv) {
        if (e.first != key) continue;
        if (e.second.kind == suzu::input::json::Value::String) return e.second.str;
        if (e.second.kind == suzu::input::json::Value::Bool) return e.second.b ? "true" : "false";
    }
    return {};
}

}  // namespace sync_test

void test_sync_channel() {
    g_case = "sync_channel";
    using namespace sync_test;
    sy::KeyPair a, b;
    CHECK(sy::make_keypair(&a) && sy::make_keypair(&b));
    CHECK(sy::device_id_of(a.pub) != sy::device_id_of(b.pub));
    for (int tamper = 0; tamper < 2; tamper++) {
        auto p1 = std::make_shared<Pipe>(), p2 = std::make_shared<Pipe>();
        MemStream si(p2, p1), sr(p1, p2);
        sy::Handshake hr;
        std::thread t([&] { hr = sy::handshake_responder(sr, b, {"B", "android"}); });
        sy::Handshake hi = sy::handshake_initiator(si, a, {"A", "macos"}, sy::Mode::Pair);
        t.join();
        CHECK(hi.ok && hr.ok);
        CHECK_EQ(hi.code.size(), (size_t)6);
        CHECK_EQ(hi.code, hr.code);
        CHECK_EQ(hi.peer_id, sy::device_id_of(b.pub));
        CHECK_EQ(hr.peer_id, sy::device_id_of(a.pub));
        CHECK_EQ(hr.peer.name, std::string("A"));
        CHECK(hr.mode == sy::Mode::Pair);
        if (!hi.ok || !hr.ok) return;
        // 密文改动一位：对方解不开
        if (tamper) si.tamper_next(4 + 16 + 2);
        CHECK(hi.channel->send('X', "hello"));
        char ty = 0;
        std::string body;
        const bool got = hr.channel->recv(&ty, &body);
        if (tamper) CHECK(!got);
        else CHECK(got && ty == 'X' && body == "hello");
    }
    // 承诺对不上（M3 被换掉）：应答方拒绝
    {
        auto p1 = std::make_shared<Pipe>(), p2 = std::make_shared<Pipe>();
        MemStream si(p2, p1), sr(p1, p2);
        sy::Handshake hr;
        std::thread t([&] {
            hr = sy::handshake_responder(sr, b, {"B", "android"});
            if (!hr.ok) sr.close();
        });
        si.tamper_next(4 + 37 + 4 + 10);   // M1（4+37）之后，M3 的长度头之后第 10 字节（公钥里）
        sy::Handshake hi = sy::handshake_initiator(si, a, {"A", "macos"}, sy::Mode::Sync);
        si.close();
        t.join();
        CHECK(!hr.ok);
        CHECK(!hi.ok);
    }
}

void test_sync_habits() {
    g_case = "sync_habits";
    namespace sy = suzu::input::sync;
    const fs::path da = fresh_dir("hab_a"), db = fresh_dir("hab_b");
    std::string err;

    // 1. 小黑屋：A 有 drop 坏词1、pin 好词；B 有 drop 坏词2、hide 怪词
    spit(da / "suzu" / "cold_word_drop.tsv", "drop\t坏词1\npin\t好词\thaoci\n");
    spit(db / "suzu" / "cold_word_drop.tsv", "drop\t坏词2\nhide\t怪词\tguaici\n");
    std::string sa, sb;
    bool ch_a = false, ch_b = false;
    CHECK(sy::export_cold_state(da.u8string(), &sa, &err, 1000));
    CHECK(sy::export_cold_state(db.u8string(), &sb, &err, 1000));
    CHECK(sy::merge_cold_state(da.u8string(), sb, &ch_a, &err, 1000));
    CHECK(sy::merge_cold_state(db.u8string(), sa, &ch_b, &err, 1000));
    CHECK(ch_a && ch_b);
    const std::string live_a1 = slurp(da / "suzu" / "cold_word_drop.tsv");
    const std::string live_b1 = slurp(db / "suzu" / "cold_word_drop.tsv");
    CHECK_EQ(live_a1, live_b1);
    CHECK(live_a1.find("drop\t坏词1\n") != std::string::npos);
    CHECK(live_a1.find("drop\t坏词2\n") != std::string::npos);
    CHECK(live_a1.find("pin\t好词\thaoci\n") != std::string::npos);
    CHECK(live_a1.find("hide\t怪词\tguaici\n") != std::string::npos);

    // 2. 墓碑：A 从小黑屋恢复了“坏词1”，再次同步后 B 也会移除“坏词1”，且不会把“坏词1”拉回 A
    spit(da / "suzu" / "cold_word_drop.tsv", "drop\t坏词2\nhide\t怪词\tguaici\npin\t好词\thaoci\n");
    CHECK(sy::export_cold_state(da.u8string(), &sa, &err, 2000));
    CHECK(sy::export_cold_state(db.u8string(), &sb, &err, 2000));
    CHECK(sy::merge_cold_state(da.u8string(), sb, &ch_a, &err, 2000));
    CHECK(sy::merge_cold_state(db.u8string(), sa, &ch_b, &err, 2000));
    CHECK(!ch_a && ch_b);
    const std::string live_a2 = slurp(da / "suzu" / "cold_word_drop.tsv");
    const std::string live_b2 = slurp(db / "suzu" / "cold_word_drop.tsv");
    CHECK_EQ(live_a2, live_b2);
    CHECK(live_a2.find("坏词1") == std::string::npos);
    CHECK(live_a2.find("drop\t坏词2\n") != std::string::npos);

    // 3. 最近用词：两端合并去重并按时间升序
    spit(da / "recent_words.tsv", "100\t哈基米\n200\t同步\n");
    spit(db / "recent_words.tsv", "150\t小黑屋\n200\t同步\n");
    std::string ra, rb;
    CHECK(sy::export_recent_words(da.u8string(), &ra, &err));
    CHECK(sy::export_recent_words(db.u8string(), &rb, &err));
    CHECK(sy::merge_recent_words(da.u8string(), rb, &ch_a, &err));
    CHECK(sy::merge_recent_words(db.u8string(), ra, &ch_b, &err));
    CHECK(ch_a && ch_b);
    CHECK_EQ(slurp(da / "recent_words.tsv"), std::string("100\t哈基米\n150\t小黑屋\n200\t同步\n"));
    CHECK_EQ(slurp(db / "recent_words.tsv"), std::string("100\t哈基米\n150\t小黑屋\n200\t同步\n"));

    // 4. 同一分钟用了两次同一个词：两行都留着；对方发回本机的记录不重复计数
    spit(da / "recent_words.tsv", "300\t再见\n300\t再见\n");
    spit(db / "recent_words.tsv", "300\t再见\n");
    CHECK(sy::export_recent_words(da.u8string(), &ra, &err));
    CHECK_EQ(ra, std::string("300\t再见\n300\t再见\n"));
    CHECK(sy::merge_recent_words(db.u8string(), ra, &ch_b, &err));
    CHECK(ch_b);
    CHECK_EQ(slurp(db / "recent_words.tsv"), std::string("300\t再见\n300\t再见\n"));
    CHECK(sy::merge_recent_words(da.u8string(), slurp(db / "recent_words.tsv"), &ch_a, &err));
    CHECK(!ch_a);
    CHECK_EQ(slurp(da / "recent_words.tsv"), std::string("300\t再见\n300\t再见\n"));

    // 4b. 本机已满 3000 行：对方更新的行照样并入，本机行不丢（超出部分由 RecentWords::init 归档）
    {
        std::string full, full2998, newer;
        for (int i = 0; i < 3000; i++) full += std::to_string(1000 + i) + "\t旧" + std::to_string(i) + "\n";
        for (int i = 2; i < 3000; i++) full2998 += std::to_string(1000 + i) + "\t旧" + std::to_string(i) + "\n";
        for (int i = 0; i < 5; i++) newer += std::to_string(9000 + i) + "\t新" + std::to_string(i) + "\n";
        spit(da / "recent_words.tsv", full);
        CHECK(sy::merge_recent_words(da.u8string(), full + newer, &ch_a, &err));
        CHECK(ch_a);
        CHECK_EQ(slurp(da / "recent_words.tsv"), full + newer);
        // 接近 3000 行时被挡掉的应是对方最老的行，不是最新的
        spit(da / "recent_words.tsv", full2998);
        CHECK(sy::merge_recent_words(da.u8string(), full + newer, &ch_a, &err));
        CHECK(ch_a);
        CHECK_EQ(slurp(da / "recent_words.tsv"), full2998 + newer);
    }

    // 5. 置顶顺序：同一编码下 A 先置顶“甲”后置顶“乙”（乙在前），收到 B 新置顶的“丙”后，丙排最前，乙、甲的先后不变
    const fs::path pa = fresh_dir("pin_a"), pb = fresh_dir("pin_b");
    spit(pa / "suzu" / "cold_word_drop.tsv", "pin\t乙\tjia\npin\t甲\tjia\n");
    spit(pb / "suzu" / "cold_word_drop.tsv", "pin\t丙\tjia\n");
    CHECK(sy::export_cold_state(pa.u8string(), &sa, &err, 1000));
    CHECK(sy::export_cold_state(pb.u8string(), &sb, &err, 3000));
    CHECK(sy::merge_cold_state(pa.u8string(), sb, &ch_a, &err, 4000));
    CHECK(ch_a);
    CHECK_EQ(slurp(pa / "suzu" / "cold_word_drop.tsv"), std::string("pin\t丙\tjia\npin\t乙\tjia\npin\t甲\tjia\n"));
    // 改动的时间按文件的修改时间算：A 先恢复、B 后来又删，A 晚一点才同步，不能盖掉 B 的
    {
        std::string sa, sb;
        const fs::path x = fresh_dir("when_a"), y = fresh_dir("when_b");
        for (const auto & d : {x, y}) spit(d / "suzu" / "cold_word_drop.tsv", "drop\t某词\n");
        const auto file_now = fs::file_time_type::clock::now();
        for (const auto & d : {x, y}) fs::last_write_time(d / "suzu" / "cold_word_drop.tsv", file_now - std::chrono::hours(5));
        CHECK(sy::export_cold_state(x.u8string(), &sa, &err) && sy::export_cold_state(y.u8string(), &sb, &err));
        CHECK(sy::merge_cold_state(x.u8string(), sb, &ch_a, &err) && sy::merge_cold_state(y.u8string(), sa, &ch_b, &err));
        spit(x / "suzu" / "cold_word_drop.tsv", "");                       // 3 小时前在 A 恢复
        fs::last_write_time(x / "suzu" / "cold_word_drop.tsv", file_now - std::chrono::hours(3));
        spit(y / "suzu" / "cold_word_drop.tsv", "");                       // B 也恢复过，1 小时前又删掉
        fs::last_write_time(y / "suzu" / "cold_word_drop.tsv", file_now - std::chrono::hours(4));
        CHECK(sy::export_cold_state(y.u8string(), &sb, &err));
        spit(y / "suzu" / "cold_word_drop.tsv", "drop\t某词\n");
        fs::last_write_time(y / "suzu" / "cold_word_drop.tsv", file_now - std::chrono::hours(1));
        CHECK(sy::export_cold_state(y.u8string(), &sb, &err) && sy::export_cold_state(x.u8string(), &sa, &err));
        CHECK(sy::merge_cold_state(x.u8string(), sb, &ch_a, &err) && sy::merge_cold_state(y.u8string(), sa, &ch_b, &err));
        CHECK_EQ(slurp(x / "suzu" / "cold_word_drop.tsv"), std::string("drop\t某词\n"));
        CHECK_EQ(slurp(y / "suzu" / "cold_word_drop.tsv"), std::string("drop\t某词\n"));
    }
    // 没有新规则时不重写文件，本机顺序原样保留
    CHECK(sy::export_cold_state(pa.u8string(), &sa, &err, 5000));
    CHECK(sy::merge_cold_state(pa.u8string(), sb, &ch_a, &err, 5000));
    CHECK(!ch_a);
}

void test_sync_interruption() {
    g_case = "sync_interruption";
    using namespace sync_test;
    for (bool partial : {true, false}) {
        auto a = std::make_shared<Pipe>(), b = std::make_shared<Pipe>();
        MemStream local(a, b), old(b, a);
        sy::Key32 key{};
        sy::SecureChannel sender(old, key, key), receiver(local, key, key);
        // 旧版的意愿帧没有主机名。分别在传输期间和发完数据、尚未确认时断开。
        CHECK(sender.send('H', R"({"port":12345,"userdb":true})"));
        if (!partial) CHECK(sender.send('E', ""));
        old.close();
        FakeHost host("snapshot", "");
        sy::SessionPrefs prefs;
        std::vector<std::string> stages;
        prefs.progress = [&](const char * stage) { stages.emplace_back(stage); };
        const auto r = sy::run_session(receiver, true, host, "old", prefs);
        CHECK(!r.ok && r.peer_hostname.empty() && r.peer_port == 12345);
        CHECK(!r.mapping_sent && !r.mapping_received);
        CHECK(!stages.empty() && stages.back() == (partial ? "transfer" : "wait"));
        CHECK(r.error.find(partial ? "传输" : "等待") != std::string::npos);
    }
}

void test_sync_mapping() {
    using namespace sync_test;
    g_case = "sync_mapping";
    const auto a = fresh_dir("map_a"), b = fresh_dir("map_b"), c = fresh_dir("map_c");
    const auto file = "emoji_custom.txt";
    std::string x, y, stale, err;
    spit(a / file, "# local\r\nmao\t猫 喵\r\nmao\t猫\r\n");
    spit(b / file, "mao\t🐱\n开心\t😄\n");
    CHECK(sy::export_mapping(a.u8string(), &x, &err));
    CHECK(x.find("local") == std::string::npos);
    CHECK(sy::export_mapping(b.u8string(), &y, &err));
    CHECK(sy::merge_mapping(a.u8string(), y, &err));
    CHECK(sy::merge_mapping(b.u8string(), x, &err));
    CHECK_EQ(slurp(a / file), std::string("# local\nmao\t猫 🐱 喵\n开心\t😄\n"));
    CHECK(sy::export_mapping(a.u8string(), &x, &err));
    CHECK(sy::export_mapping(b.u8string(), &y, &err));
    CHECK_EQ(x, y);
    CHECK(sy::merge_mapping(c.u8string(), x, &err));
    CHECK(sy::export_mapping(c.u8string(), &stale, &err));
    spit(a / file, "mao\t喵 猫\n");
    spit(b / file, "mao\t猫 🐱 喵 新\n开心\t😄\n");
    CHECK(sy::export_mapping(a.u8string(), &x, &err));
    CHECK(sy::export_mapping(b.u8string(), &y, &err));
    CHECK(sy::merge_mapping(a.u8string(), y, &err));
    CHECK(sy::merge_mapping(b.u8string(), x, &err));
    CHECK(sy::merge_mapping(b.u8string(), stale, &err));
    CHECK_EQ(slurp(b / file), std::string("mao\t喵 猫 新\n"));
    CHECK(sy::export_mapping(b.u8string(), &y, &err));
    CHECK(sy::merge_mapping(c.u8string(), y, &err));
    CHECK_EQ(slurp(c / file), slurp(b / file));
    spit(c / file, "mao\t🐱\n");
    CHECK(sy::export_mapping(c.u8string(), &x, &err));
    CHECK(sy::merge_mapping(a.u8string(), x, &err));
    CHECK_EQ(slurp(a / file), std::string("mao\t🐱\n"));
    CHECK(!sy::merge_mapping(a.u8string(), "mapping-v1\n1\t2\t0\tkey\tbad value\n", &err));
    CHECK_EQ(slurp(a / file), std::string("mao\t🐱\n"));
    const auto bad = fresh_dir("map_bad");
    fs::create_directory(bad / file);
    CHECK(!sy::export_mapping(bad.u8string(), &x, &err));
    // 写完映射但未提交版本记录就退出，重启后仍须记住删除。
    const auto recovered = fresh_dir("map_recover");
    const auto journal = recovered / "suzu_sync" / "mapping_pending.tsv";
    const auto live = slurp(b / file);
    spit(recovered / file, live);
    spit(journal, sy::to_hex(sy::blake2b(live, 32)) + "\n" + y);
    CHECK(sy::merge_mapping(recovered.u8string(), stale, &err));
    CHECK(!fs::exists(journal));
    CHECK_EQ(slurp(recovered / file), live);
}

void test_sync_service() {
    g_case = "sync_service";
    using namespace sync_test;
    CHECK(sy::valid_local_hostname("work-station1.local"));
    for (const char * bad : {"", ".local", "-pc.local", "pc-.local", "pc.local.example", "a.b.local", "a/b.local", "127.0.0.1"})
        CHECK(!sy::valid_local_hostname(bad));
    CHECK(!sy::valid_local_hostname(std::string(64, 'x') + ".local"));
    const fs::path da = fresh_dir("svc_a"), db = fresh_dir("svc_b");
    FakeHost ha("snapshot-of-A", R"({"llm_rerank/typo":false})"), hb("snapshot-of-B", R"({"llm_rerank/typo":true})");
    ha.mapping_dir = da.u8string();
    hb.mapping_dir = db.u8string();
    spit(da / "emoji_custom.txt", "a\t甲\n");
    spit(db / "emoji_custom.txt", "b\t乙\n");
    Events ea, eb;
    sy::Service a(da.u8string(), {"Mac", "macos"}, ha, ea.emit());
    sy::Service b(db.u8string(), {"Phone", "android"}, hb, eb.emit());
    int port = 0;
    std::string err;
    CHECK(a.start(0, &port, &err));
    CHECK(port > 0);
    {
        // 想要的端口被占用时由系统另挑一个
        FakeHost hx("", "");
        sy::Service other(fresh_dir("svc_port").u8string(), {"X", "macos"}, hx, [](const std::string &, const std::string &) {});
        int got = 0;
        CHECK(other.start(port, &got, &err));
        CHECK(got > 0 && got != port);
        other.stop();
    }
    const std::string id_a = field(a.identity_json(), "id"), id_b = field(b.identity_json(), "id");
    CHECK(!id_a.empty() && id_a != id_b);
    // 同一用户目录再开一次，身份不变
    {
        FakeHost hx("", "");
        sy::Service again(da.u8string(), {"Mac", "macos"}, hx, [](const std::string &, const std::string &) {});
        CHECK_EQ(field(again.identity_json(), "id"), id_a);
    }

    // 1. 拒绝：B 发起（选对方 A 做主机），A 拒绝，双方都没加入信任列表，也没传任何内容
    CHECK(b.pair("127.0.0.1", port, false, &err));
    std::string ca = ea.wait("pair_code"), cb = eb.wait("pair_code");
    CHECK(!ca.empty() && field(ca, "code") == field(cb, "code"));
    CHECK_EQ(field(ca, "incoming"), std::string("true"));
    CHECK_EQ(field(ca, "name"), std::string("Phone"));
    CHECK_EQ(field(ca, "role"), std::string("host"));     // 角色由发起方定，两端看到的相反
    CHECK_EQ(field(cb, "role"), std::string("client"));
    CHECK(b.confirm(id_a, true));
    CHECK(a.confirm(id_b, false));
    CHECK(!ea.wait("pair_failed").empty());
    CHECK(!eb.wait("pair_failed").empty());
    CHECK_EQ(a.peers_json(), std::string("[]"));
    CHECK_EQ(b.peers_json(), std::string("[]"));
    CHECK(hb.got_snap.empty() && ha.got_snap.empty());
    CHECK(!a.confirm(id_b, true));   // 已经没有等待确认的配对

    // 2. 两端都确认：配对成功但不自动同步（等用户调完同步项后再手动同步）；同时记住对方地址
    CHECK(b.pair("127.0.0.1", port, false, &err));
    CHECK(!ea.wait("pair_code", 2).empty() && !eb.wait("pair_code", 2).empty());
    CHECK(a.confirm(id_b, true));
    CHECK(b.confirm(id_a, true));
    CHECK(!ea.wait("paired").empty() && !eb.wait("paired").empty());
    CHECK(ha.got_snap.empty() && hb.got_snap.empty() && hb.got_cfg.empty());
    CHECK(b.peers_json().find("\"addr\":\"127.0.0.1:" + std::to_string(port) + "\"") != std::string::npos);
    CHECK(a.peers_json().find("\"name\":\"Phone\"") != std::string::npos);
    CHECK(a.peers_json().find("\"role\":\"host\"") != std::string::npos);
    CHECK(b.peers_json().find("\"role\":\"client\"") != std::string::npos);

    // 首次手动同步（不给地址直接用配对记住的地址）：词频双向；配置从主机 A 单向覆盖连接方 B
    CHECK(b.sync_now(id_a, "", 0, &err));
    std::string sa = ea.wait("synced"), sb = eb.wait("synced");
    CHECK_EQ(field(sa, "ok"), std::string("true"));
    CHECK_EQ(field(sb, "ok"), std::string("true"));
    CHECK(ha.got_snap == std::vector<std::string>{"snapshot-of-B"});
    CHECK(hb.got_snap == std::vector<std::string>{"snapshot-of-A"});
    CHECK_EQ(ha.got_peer, id_b);
    CHECK(hb.got_cfg == std::vector<std::string>{R"({"llm_rerank/typo":false})"});
    CHECK(ha.got_cfg.empty());
    CHECK_EQ(field(sb, "config_applied"), std::string("[\"llm_rerank/typo\"]"));
    CHECK_EQ(field(sb, "mapping_received"), std::string("true"));
    CHECK_EQ(slurp(da / "emoji_custom.txt"), std::string("a\t甲\nb\t乙\n"));
    CHECK_EQ(slurp(db / "emoji_custom.txt"), std::string("b\t乙\na\t甲\n"));
    CHECK(b.set_peer(id_a, R"({"mapping":false})", &err));
    spit(da / "emoji_custom.txt", "");
    for (auto * events : {&ea, &eb}) {
        int i = 0;
        for (const char * stage : {"prepare", "transfer", "merge", "wait"}) {
            const auto msg = events->wait("sync_progress", ++i, 100);
            CHECK_EQ(field(msg, "stage"), std::string(stage));
            CHECK_EQ(field(msg, "peer"), events == &ea ? id_b : id_a);
        }
    }
    auto phone = sy::Store(da.u8string()).find(id_b);
    CHECK(phone && phone->hostname.empty());

    // 3. 配置开关只在主机上：连接方改不了；主机关掉后不再同步配置，快照没变也不再发
    CHECK(!b.set_peer(id_a, R"({"config":false})", &err));
    CHECK(a.set_peer(id_b, R"({"config":false})", &err));
    // 发现记录指向错误的设备，必须校验公钥后回退到上次地址，只发一次最终结果。
    FakeHost wrong_host("", "");
    Events wrong_events;
    sy::Service wrong(fresh_dir("svc_wrong").u8string(), {"Wrong", "macos"}, wrong_host, wrong_events.emit());
    int wrong_port = 0;
    CHECK(wrong.start(0, &wrong_port, &err));
    CHECK(b.sync_now(id_a, "127.0.0.1", wrong_port, &err));
    sa = ea.wait("synced", 2);
    sb = eb.wait("synced", 2);
    wrong.stop();
    CHECK(wrong_host.exports == 0 && wrong_host.got_snap.empty());
    CHECK(eb.count("synced") == 2);
    CHECK_EQ(field(sb, "ok"), std::string("true"));
    CHECK_EQ(field(sb, "config_received"), std::string("false"));
    CHECK_EQ(field(sa, "config_sent"), std::string("false"));
    CHECK_EQ(field(sa, "mapping_sent"), std::string("false"));
    CHECK_EQ(slurp(db / "emoji_custom.txt"), std::string("b\t乙\na\t甲\n"));
    CHECK(b.set_peer(id_a, R"({"mapping":true})", &err));
    CHECK_EQ(hb.got_cfg.size(), (size_t)1);
    CHECK_EQ(field(sb, "userdb_received"), std::string("false"));   // A 的快照没变

    // 4. 关掉词频：不交换快照。不给地址时用上次连通的地址
    CHECK(b.peers_json().find("\"addr\":\"127.0.0.1:" + std::to_string(port) + "\"") != std::string::npos);
    CHECK(b.set_peer(id_a, R"({"userdb":false})", &err));
    // 可选的本机 mDNS 集成测试：替换缓存地址，保留真实监听端口，只靠系统解析 .local。
    if (std::getenv("SUZU_TEST_LOCAL_MDNS")) {
        sy::Store store(db.u8string());
        auto saved = store.find(id_a);
        CHECK(saved && sy::valid_local_hostname(saved->hostname));
        if (saved) {
            saved->addr = "[::1%invalid-interface]:" + std::to_string(port);
            CHECK(store.put(*saved));
        }
    }
    const int exports_before = ha.exports;
    CHECK(b.sync_now(id_a, "", 0, &err));
    sb = eb.wait("synced", 3);
    CHECK_EQ(field(sb, "ok"), std::string("true"));
    CHECK_EQ(ha.exports, exports_before);
    CHECK_EQ(field(sb, "mapping_received"), std::string("true"));
    CHECK_EQ(slurp(db / "emoji_custom.txt"), std::string(""));
    CHECK(b.peers_json().find("invalid-interface") == std::string::npos);

    // 5. 离线单方解除配对：A 取消配对时 B 未监听，B 再点同步收到 'X' 帧，自动清除配对且什么都不传
    CHECK(a.forget(id_b));
    CHECK_EQ(a.peers_json(), std::string("[]"));
    CHECK(b.set_peer(id_a, R"({"userdb":true})", &err));
    const size_t got_before = ha.got_snap.size();
    CHECK(b.sync_now(id_a, "127.0.0.1", port, &err));
    sb = eb.wait("synced", 4);
    CHECK_EQ(field(sb, "ok"), std::string("false"));
    CHECK_EQ(field(sb, "unpaired"), std::string("true"));
    CHECK_EQ(ha.got_snap.size(), got_before);
    CHECK_EQ(b.peers_json(), std::string("[]"));
    CHECK(!b.sync_now("sz-unknown", "127.0.0.1", port, &err));

    // 5b. 解除配对后重配：保留历史同步状态（last_ms > 0、last_ok=true）与偏好（A 的 config=false）
    int port_b = 0;
    CHECK(b.start(0, &port_b, &err));
    CHECK(b.pair("127.0.0.1", port, false, &err));
    CHECK(!ea.wait("pair_code", 3).empty() && !eb.wait("pair_code", 3).empty());
    CHECK(a.confirm(id_b, true));
    CHECK(b.confirm(id_a, true));
    CHECK(!ea.wait("paired", 2).empty() && !eb.wait("paired", 2).empty());
    CHECK(a.peers_json().find("\"config\":false") != std::string::npos);
    CHECK(a.peers_json().find("\"last_ms\":0") == std::string::npos);
    CHECK(b.peers_json().find("\"last_ok\":true") != std::string::npos);

    // 5c. 在线单方解除配对：A 解除配对顺手知会在线的 B，B 自动收到 unpaired 并清掉列表
    CHECK(a.forget(id_b));
    CHECK_EQ(a.peers_json(), std::string("[]"));
    CHECK(!eb.wait("unpaired", 1, 5000).empty());
    CHECK_EQ(b.peers_json(), std::string("[]"));
    a.stop();
    b.stop();

    // 6. 前端在 pair_code 回调里立刻确认（不等）也要算数
    {
        const fs::path dc = fresh_dir("svc_c"), dd = fresh_dir("svc_d");
        FakeHost hc("c", "{}"), hd("d", "{}");
        Events ec, ed;
        sy::Service * pc = nullptr;
        sy::Service * pd = nullptr;
        auto instant = [](Events & ev, sy::Service *& self) {
            return [&ev, &self](const std::string & e, const std::string & d) {
                if (e == "pair_code" && self) self->confirm(field(d, "peer"), true);
                ev.emit()(e, d);
            };
        };
        sy::Service c(dc.u8string(), {"C", "macos"}, hc, instant(ec, pc));
        sy::Service d(dd.u8string(), {"D", "android"}, hd, instant(ed, pd));
        pc = &c;
        pd = &d;
        int pport = 0;
        CHECK(c.start(0, &pport, &err));
        CHECK(d.pair("127.0.0.1", pport, true, &err));
        CHECK(!ec.wait("paired", 1, 5000).empty());
        CHECK(!ed.wait("paired", 1, 5000).empty());
        c.stop();
        d.stop();
    }
}


// Store::update 在锁内读改写：已解除配对或公钥不符时不写回（防止同步收尾用旧副本撤销“解除配对”）
void test_store_update() {
    using namespace sync_test;
    const fs::path d = fresh_dir("store_update");
    sy::Store store(d.u8string());
    sy::Peer p;
    p.pub.fill(7);
    p.id = sy::device_id_of(p.pub);   // 读回时按公钥校验 id
    const std::string id = p.id;
    p.name = "手机";
    CHECK(store.put(p));
    sy::Key32 same{}, other{};
    same.fill(7);
    other.fill(9);
    CHECK(store.update(id, [](sy::Peer & q) { q.last_error = "x"; return true; }, &same));
    CHECK_EQ(store.find(id)->last_error, std::string("x"));
    CHECK(!store.update(id, [](sy::Peer & q) { q.last_error = "y"; return true; }, &other));
    CHECK(!store.update(id, [](sy::Peer & q) { q.last_error = "z"; return false; }));
    CHECK_EQ(store.find(id)->last_error, std::string("x"));
    CHECK(store.remove(id));
    CHECK(!store.update(id, [](sy::Peer & q) { q.paired = true; return true; }));
    CHECK(!store.find(id));
    auto any = store.find_any(id);
    CHECK(any && !any->paired);
    CHECK(!store.update("nobody", [](sy::Peer &) { return true; }));
}

}  // namespace

// .local 主机名解析出对方所有网卡：只把链路本地、代理虚拟网段、Teredo 挪后，其余保持系统顺序
void test_address_rank() {
    using sync::address_rank;
    CHECK(address_rank("192.168.2.15") == address_rank("10.0.0.5"));
    CHECK(address_rank("10.0.0.5") == address_rank("172.30.48.1"));
    CHECK(address_rank("172.30.48.1") < address_rank("169.254.99.147"));
    CHECK(address_rank("169.254.99.147") < address_rank("198.18.0.1"));
    CHECK(address_rank("198.19.255.1") == address_rank("198.18.0.1"));
    CHECK(address_rank("198.20.0.1") < address_rank("198.18.0.1"));
    CHECK(address_rank("::ffff:192.168.2.15") == address_rank("192.168.2.15"));
    CHECK(address_rank("2408:8207::1") < address_rank("fe80::1"));
    CHECK(address_rank("fe80::1") < address_rank("2001:0:14c9:d502::1"));
    CHECK(address_rank("192.168.2.15") == address_rank("2408:8207::1"));
}

int main(int argc, char ** argv) {
    g_root = argc > 1 ? fs::u8path(argv[1]) : (fs::temp_directory_path() / "suzu_sync_unit_tests");
    fs::create_directories(g_root);
    test_sync_settings_merge();
    test_sync_userdb_snapshot();
    test_sync_channel();
    test_sync_habits();
    test_sync_mapping();
    test_sync_interruption();
    test_sync_service();
    test_store_update();
    test_address_rank();
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
