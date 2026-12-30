// 设备同步模块单元测试（ime-201）：配置同步、词典快照、加密通道、习惯合并与服务状态机。
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "hollow/legacy_words.h"
#include "input/user_words.h"
#include "settings/settings.h"
#include "sync/channel.h"
#include "sync/habits_sync.h"
#include "sync/mapping_sync.h"
#include "sync/pack.h"
#include "sync/service.h"
#include "sync/snapshot_patch.h"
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
        if (cut_at >= 0 && written_ + n > size_t(cut_at)) {   // 发到这里断线：两个方向都断
            out_->closed = true;
            out_->cv.notify_all();
            return false;
        }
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
    long tamper_at = -1, cut_at = -1;
    size_t written() const { return written_; }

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
    void set(std::string s) { snap_ = std::move(s); }   // 调用方持 mu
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
    // 合并后两边导出的内容相同，下次同步才能跳过
    CHECK(sy::export_cold_state(da.u8string(), &sa, &err, 9000) && sy::export_cold_state(db.u8string(), &sb, &err, 9500) && sa == sb);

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

// 合并小黑屋要写词表和状态表两个文件。任何一次没写成，重试后都要与一次写成的结果相同，
// 不能把对方新加的规则当成本机删掉的，也不能让对方恢复的词又回来
void test_cold_interrupted() {
    g_case = "cold_interrupted";
    namespace sy = suzu::input::sync;
    const std::string remote = "1\t2000\tdrop\t新词\n0\t2000\tdrop\t旧词\n";
    for (const char * blocked : {"suzu/cold_word_drop.tsv", "suzu_sync/cold_state.tsv"}) {
        const fs::path d = fresh_dir("cold_interrupted"), live = d / "suzu" / "cold_word_drop.tsv";
        std::string out, err;
        bool changed = false;
        spit(live, "drop\t旧词\n");
        CHECK(sy::export_cold_state(d.u8string(), &out, &err, 1000));
        // 临时文件的位置被目录占住，这个文件就写不进去
        const fs::path tmp = d / (std::string(blocked) + ".tmp");
        fs::create_directories(tmp);
        CHECK(!sy::merge_cold_state(d.u8string(), remote, &changed, &err, 3000));
        CHECK_EQ(changed, slurp(live) != "drop\t旧词\n");   // 词表已经换了就要通知调用方重新读，哪怕状态表没写成
        fs::remove(tmp);
        CHECK(sy::export_cold_state(d.u8string(), &out, &err, 4000));
        CHECK(sy::merge_cold_state(d.u8string(), remote, &changed, &err, 5000));
        CHECK_EQ(slurp(live), std::string("drop\t新词\n"));
        CHECK(sy::export_cold_state(d.u8string(), &out, &err, 6000));
        CHECK(out.rfind("1\t", out.find("\tdrop\t新词\n")) != std::string::npos);
    }
}

void test_sync_interruption() {
    g_case = "sync_interruption";
    using namespace sync_test;
    for (bool partial : {true, false}) {
        auto a = std::make_shared<Pipe>(), b = std::make_shared<Pipe>();
        MemStream local(a, b), old(b, a);
        sy::Key32 key{};
        sy::SecureChannel sender(old, key, key), receiver(local, key, key);
        // 旧版的意愿帧里还有不再使用的 port。分别在传输期间和发完数据、尚未确认时断开。
        CHECK(sender.send('H', R"({"port":12345,"userdb":true})"));
        if (!partial) CHECK(sender.send('E', ""));
        old.close();
        FakeHost host("snapshot", "");
        sy::SessionPrefs prefs;
        std::vector<std::string> stages;
        prefs.progress = [&](const char * stage) { stages.emplace_back(stage); };
        const auto r = sy::run_session(receiver, true, host, "old", prefs);
        CHECK(!r.ok);
        CHECK(!r.mapping_sent && !r.mapping_received);
        CHECK(!stages.empty() && stages.back() == (partial ? "transfer" : "wait"));
        CHECK(r.error.find(partial ? "传输" : "等待") != std::string::npos);
    }
}

void test_sync_pack() {
    g_case = "sync_pack";
    namespace sy = suzu::input::sync;
    std::mt19937 rnd(1);
    std::string noise, text;
    for (int i = 0; i < 5000; i++) noise += static_cast<char>(rnd());
    for (int i = 0; i < 3000; i++) text += "ni hao \t词" + std::to_string(rnd() % 500) + "\tc=" + std::to_string(i % 7) + " d=1.5 t=" + std::to_string(9000 + i) + "\n";
    std::string back;
    for (const std::string & s : {std::string(), std::string("a"), std::string(1, '\0'), std::string(4000, '\xff'), noise, text})
        CHECK(sy::unpack(sy::pack(s), s.size(), &back) && back == s);
    const std::string p = sy::pack(text);
    CHECK(p.size() * 5 < text.size() && sy::pack(noise).size() < noise.size() + 200);
    // 各平台必须逐字节一致：换了算法要同时改协议版本
    CHECK_EQ(sy::snapshot_hash(p).substr(0, 16), std::string("e28ec3a6099eb4f6"));
    CHECK(!sy::unpack(p, text.size() - 1, &back));
    for (size_t n : {size_t(0), size_t(5), size_t(11), p.size() / 2, p.size() - 6}) CHECK(!sy::unpack(p.substr(0, n), text.size(), &back));
    for (int i = 0; i < 40; i++) {
        std::string bad = p;
        bad[rnd() % (p.size() - 8)] ^= static_cast<char>(1 + rnd() % 255);
        CHECK(!sy::unpack(bad, text.size(), &back));
    }
}

void test_sync_patch() {
    g_case = "sync_patch";
    namespace sy = suzu::input::sync;
    const std::string head = "# Rime user dictionary\n#@/db_name\tmini\n#@/db_type\tuserdb\n#@/tick\t100\n";
    const std::string base = head + "ni hao \t你好\tc=3 d=1.5 t=90\nni hao \t拟好\tc=1 d=1 t=40\nshi jie \t世界\tc=2 d=0.25 t=100\n";
    std::string head2 = head;
    head2.replace(head2.find("100"), 3, "1100");
    // 全部后移 1000，“世界”又用了一次，“拟好”没了，多了“天气”和同音的“倪浩”
    const std::string now = head2 + "ni hao \t你好\tc=3 d=1.5 t=1090\nni hao \t倪浩\tc=1 d=1 t=1100\nshi jie \t世界\tc=3 d=1.2 t=1099\ntian qi \t天气\tc=1 d=1 t=1098\n";
    const std::string patch = sy::make_patch(base, now);
    CHECK(!patch.empty() && patch.find("你好") == std::string::npos && patch.find("-ni hao \t拟好\n") != std::string::npos);
    std::string out;
    CHECK(sy::apply_patch(base, patch, &out) && out == now);
    // 对方存下来时换成自己的词典名、带回车也认得
    std::string stored;
    for (char c : base) stored += c == '\n' ? std::string("\r\n") : std::string(1, c);
    std::string err, normal;
    CHECK(sy::normalize_snapshot(stored, "suzu", &normal, &err) && normal != base && sy::snapshot_id(normal) == sy::snapshot_id(base));
    CHECK(sy::snapshot_id(stored) == sy::snapshot_id(base));
    CHECK(sy::apply_patch(normal, patch, &out) && out == now);
    CHECK(!sy::apply_patch(now, patch, &out) && !sy::apply_patch("", patch, &out) && !sy::apply_patch(base, "", &out));
    CHECK(!sy::apply_patch(base, patch.substr(0, patch.size() - 5), &out));
    CHECK(sy::apply_patch(now, sy::make_patch(now, base), &out) && out == base);          // 往回移也可以
    CHECK(sy::apply_patch(base, sy::make_patch(base, base), &out) && out == base);
    // 读音有长有短、同音多词：行的先后与用户词写出的一致
    UserWords words;
    for (const char * code : {"ni", "ni hao", "ni hao a", "nih", "n", "a", "zhong", "zhong guo"})
        for (const char * text : {"甲", "甲乙", "a", "Z"}) words.learn({code, text}, {});
    const std::string before = hollow::write_snapshot(words, "suzu", "id", "");
    words.learn({"ni hao", "甲乙"}, {});
    words.learn({"ni ha", "新"}, {});
    const std::string after = hollow::write_snapshot(words, "suzu", "id", ""), step = sy::make_patch(before, after);
    CHECK(!step.empty() && step.size() < after.size() / 2 && sy::apply_patch(before, step, &out) && out == after);
    CHECK(sy::make_patch(base, "看不懂的内容\n").empty() && sy::make_patch("x", now).empty());
}

// 一台设备：真的用户词加真的快照读写
class WordHost final : public sync_test::sy::Host {
public:
    WordHost(std::string name, std::string dir) : name_(std::move(name)), dir_(std::move(dir)) {}
    bool export_userdb(std::string * s, std::string *) override {
        *s = words.size() ? hollow::write_snapshot(words, name_, name_, "") : std::string();
        return true;
    }
    bool import_userdb(const std::string & peer, const std::string & s, std::string * err) override {
        std::string text;
        if (!sync::normalize_snapshot(s, name_, &text, err)) return false;
        held[peer] = text;
        const auto w = hollow::parse_snapshot(text, "");
        words.merge(w.entries, w.tick);
        return !w.damaged;
    }
    bool peer_snapshot(const std::string & peer, std::string * out) override { *out = held[peer]; return true; }
    bool export_cold(std::string * out, std::string *) override { *out = cold; return true; }
    bool import_cold(const std::string &, std::string *) override { cold_received++; return true; }
    std::string export_config() override { return "{}"; }
    bool import_config(const std::string &, std::string *, std::string *) override { return true; }
    bool export_mapping(std::string * out, std::string *) override { *out = mapping; return true; }
    bool import_mapping(const std::string &, std::string *) override { mapping_received++; return true; }
    void type(const std::string & word, int n = 1) { for (int i = 0; i < n; i++) words.learn({"ci", word}, {}); }
    std::map<std::string, int> counts() const {
        std::map<std::string, int> m;
        words.each([&](const WordKey & k, const UserWords::Record & r) { m[k.text] = r.c; });
        return m;
    }
    const std::string & name() const { return name_; }
    const std::string & dir() const { return dir_; }

    UserWords words;
    std::map<std::string, std::string> held;
    std::string cold = "cold", mapping = "mapping-v1\n";
    int cold_received = 0, mapping_received = 0, version = 2;

private:
    std::string name_, dir_;
};

struct Pairing { sync_test::sy::SessionResult a, b; size_t bytes = 0; };
// a 发起。cut：a 或 b 发到第几个字节时断线
Pairing sync_words(WordHost & a, WordHost & b, long cut_a = -1, long cut_b = -1) {
    using namespace sync_test;
    auto ab = std::make_shared<Pipe>(), ba = std::make_shared<Pipe>();
    MemStream sa(ba, ab), sb(ab, ba);
    sa.cut_at = cut_a;
    sb.cut_at = cut_b;
    sy::Key32 k1{}, k2{};
    k2[0] = 1;
    sy::SecureChannel ca(sa, k1, k2), cb(sb, k2, k1);
    const auto run = [](sy::SecureChannel & ch, MemStream & s, bool first, WordHost & me, WordHost & peer) {
        sy::SessionPrefs p;
        p.recent = false;
        p.host = first;
        p.version = me.version;
        p.sent_dir = me.dir();
        const auto r = sy::run_session(ch, first, me, peer.name(), p);
        s.close();
        return r;
    };
    Pairing r;
    std::thread t([&] { r.b = run(cb, sb, false, b, a); });
    r.a = run(ca, sa, true, a, b);
    t.join();
    r.bytes = sa.written() + sb.written();
    return r;
}

void test_sync_delta() {
    g_case = "sync_delta";
    WordHost a("a", fresh_dir("delta_a").u8string()), b("b", fresh_dir("delta_b").u8string()), c("c", fresh_dir("delta_c").u8string());
    for (int i = 0; i < 3000; i++) a.type("甲" + std::to_string(i));
    for (int i = 0; i < 500; i++) b.type("乙" + std::to_string(i));
    auto r = sync_words(a, b);
    const size_t first = r.bytes;
    CHECK(r.a.ok && r.b.ok && r.a.userdb_sent && r.b.userdb_sent && !r.a.userdb_partial && !r.b.userdb_partial);
    CHECK(a.counts() == b.counts() && a.counts().size() == 3500);
    CHECK(a.cold_received == 0 && b.cold_received == 0 && a.mapping_received == 0);   // 两边一样，不传
    // 第二次：互相转来的词各传一次，之后什么都没有
    r = sync_words(b, a);
    CHECK(r.a.ok && r.b.ok && r.b.userdb_partial);
    sync_words(a, b);
    r = sync_words(a, b);
    CHECK(r.a.ok && r.b.ok && r.bytes < 2500);
    // 各打几个字：只传变化，结果与整份相同
    a.type("新词", 3);
    a.cold = "cold2";
    b.type("甲7", 2);
    b.words.forget(WordKey{"ci", "乙3"});
    r = sync_words(a, b);
    CHECK(r.a.ok && r.b.ok && r.a.userdb_partial && r.b.userdb_partial && r.bytes < 2500 && r.bytes * 4 < first);
    CHECK(a.counts() == b.counts() && a.counts()["乙3"] == -2 && b.counts()["新词"] == 3 && a.counts()["甲7"] == 3);
    CHECK(a.cold_received == 1 && b.cold_received == 1);
    // 经 b 转给 c
    CHECK(sync_words(b, c).a.ok && c.counts() == b.counts());
    a.type("转发", 1);
    CHECK(sync_words(a, b).a.ok && sync_words(b, c).a.userdb_partial && c.counts()["转发"] == 1);

    int cuts = 0;
    // 对方发完、确认没送到：对方可能已经收下，也可能没有，下次都接得上
    a.type("断线", 1);
    r = sync_words(a, b, -1, 1);                                  // b 一开口就断
    CHECK(!r.a.ok && !r.b.ok);
    r = sync_words(a, b);
    CHECK(r.a.ok && b.counts()["断线"] == 1);
    for (long at = 380; at < 760; at += 10) {                     // 断在意愿、内容、确认的各个位置，之后都不必重发整份
        a.type("断线甲", 1);
        b.type("断线乙", 1);
        cuts += !sync_words(a, b, at, -1).a.ok;
        cuts += !sync_words(a, b, -1, at).b.ok;
        r = sync_words(a, b);
        CHECK(r.a.ok && r.b.ok && r.bytes < 3000 && a.counts() == b.counts());
    }
    CHECK(cuts > 30);

    // 手上那份丢了、被改过：退回整份
    b.held.clear();
    a.type("重来", 1);
    r = sync_words(a, b);
    CHECK(r.a.ok && r.a.userdb_sent && !r.a.userdb_partial && b.counts()["重来"] == 1);
    b.held["a"] += "ci \t多余\tc=1 d=1 t=1\n";
    a.type("重来", 1);
    r = sync_words(a, b);
    CHECK(r.a.ok && !r.a.userdb_partial && b.counts()["重来"] == 2);

    // 与旧版混用，两个方向
    for (WordHost * old : {&a, &b}) {
        old->version = 1;
        a.type("旧版", 1);
        b.type("旧版乙", 1);
        r = sync_words(a, b);
        CHECK(r.a.ok && r.b.ok && !r.a.userdb_partial && !r.b.userdb_partial && a.counts() == b.counts());
        old->version = 2;
        r = sync_words(b, a);
        CHECK(r.a.ok && r.b.ok && a.counts() == b.counts());
    }
}

void test_sync_random() {       // 三台设备随意打字、删除、恢复，随时断线，最后仍然一致
    g_case = "sync_random";
    std::mt19937 rnd(11);
    std::vector<std::unique_ptr<WordHost>> d;
    for (const char * name : {"a", "b", "c"}) d.push_back(std::make_unique<WordHost>(name, fresh_dir(("random_" + std::string(name)).c_str()).u8string()));
    for (auto & x : d) for (int i = 0; i < 100; i++) x->type("词" + std::to_string(rnd() % 200));
    int partial = 0, cut = 0;
    for (int round = 0; round < 120; round++) {
        for (auto & x : d) for (unsigned n = rnd() % 12; n > 0; n--) {
            const WordKey k{"ci", "词" + std::to_string(rnd() % 200)};
            const unsigned what = rnd() % 10;
            if (what == 0) x->words.forget(k); else if (what == 1) x->words.restore(k); else x->words.learn(k, {});
        }
        if (rnd() % 40 == 0) d[rnd() % 3]->held.clear();
        const size_t i = rnd() % 3, j = (i + 1 + rnd() % 2) % 3;
        const long at = static_cast<long>(rnd() % 1500);
        const unsigned which = rnd() % 4;
        const auto r = sync_words(*d[i], *d[j], which == 0 ? at : -1, which == 1 ? at : -1);
        partial += r.a.userdb_partial;
        cut += !r.a.ok;
    }
    for (int n = 0; n < 2; n++) for (auto [i, j] : {std::pair<size_t, size_t>{0, 1}, {1, 2}, {0, 2}}) {
        const auto r = sync_words(*d[i], *d[j]);
        CHECK(r.a.ok && r.b.ok);
    }
    CHECK(d[0]->counts() == d[1]->counts() && d[1]->counts() == d[2]->counts());
    CHECK(partial > 40 && cut > 10);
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

// Store::update 在锁内读改写：已解除配对或公钥不符时不写回（防止同步收尾用旧副本撤销“解除配对”）
namespace sync_test {

// 假的蓝牙链路，一个方向一条。像系统那样一次只收一个包，送到对方后才在自己的线程上回调“可以再发”
class Wire {
public:
    explicit Wire(std::function<void(const uint8_t *, size_t)> deliver, std::function<void()> ready)
        : deliver_(std::move(deliver)), ready_(std::move(ready)), th_([this] { run(); }) {}
    ~Wire() { stop(); }
    void stop() {
        {
            std::lock_guard<std::mutex> lk(mu_);
            quit_ = true;
        }
        cv_.notify_all();
        if (th_.joinable()) th_.join();
    }
    int send(const uint8_t * p, size_t n) {
        std::lock_guard<std::mutex> lk(mu_);
        if (down) return -1;
        if (full_) return 0;
        packet_.assign(reinterpret_cast<const char *>(p), n);
        largest = std::max(largest, n);
        full_ = true;
        count++;
        cv_.notify_all();
        return 1;
    }
    std::atomic<int> count{0}, drop_at{-1}, cut_at{-1};
    std::function<void()> on_cut;
    std::atomic<bool> down{false};
    size_t largest = 0;

private:
    void run() {
        std::unique_lock<std::mutex> lk(mu_);
        while (true) {
            cv_.wait(lk, [&] { return full_ || quit_; });
            if (quit_) return;
            const std::string p = packet_;
            const bool lost = down || count == drop_at, cut = count == cut_at;
            lk.unlock();
            if (cut) on_cut();
            if (!lost) deliver_(reinterpret_cast<const uint8_t *>(p.data()), p.size());
            lk.lock();
            full_ = false;
            lk.unlock();
            ready_();
            lk.lock();
        }
    }
    std::function<void(const uint8_t *, size_t)> deliver_;
    std::function<void()> ready_;
    std::mutex mu_;
    std::condition_variable cv_;
    std::string packet_;
    bool full_ = false, quit_ = false;
    std::thread th_;
};

// 两个字节流接在一对 Wire 上
struct StreamPair {
    std::shared_ptr<sy::PacketStream> a, b;
    std::unique_ptr<Wire> ab, ba;
    explicit StreamPair(size_t packet = 244) {
        a = std::make_shared<sy::PacketStream>(packet, [this](const uint8_t * p, size_t n) { return ab->send(p, n); });
        b = std::make_shared<sy::PacketStream>(packet, [this](const uint8_t * p, size_t n) { return ba->send(p, n); });
        wire();
    }
    void wire() {
        ab = std::make_unique<Wire>([s = b](const uint8_t * p, size_t n) { s->on_packet(p, n); }, [s = a] { s->on_ready(); });
        ba = std::make_unique<Wire>([s = a](const uint8_t * p, size_t n) { s->on_packet(p, n); }, [s = b] { s->on_ready(); });
    }
    ~StreamPair() {
        for (auto & s : {a, b}) {
            s->close(sy::LinkClose::Normal);
            s->join(1000);
        }
        ab->stop();
        ba->stop();
    }
};

// 两台设备接上蓝牙：central 是中心
struct Radio {
    std::shared_ptr<sy::PacketStream> a, b;
    std::unique_ptr<Wire> ab, ba;
    std::atomic<int> closed_a{-1}, closed_b{-1};
    Radio(sy::Service & central, sy::Service & peripheral) {
        a = central.open_link(true, 244, [this](const uint8_t * p, size_t n) { return ab->send(p, n); },
                              [this](sy::LinkClose w) { closed_a = int(w); });
        b = peripheral.open_link(false, 244, [this](const uint8_t * p, size_t n) { return ba->send(p, n); },
                                 [this](sy::LinkClose w) { closed_b = int(w); });
        if (!a || !b) return;
        ab = std::make_unique<Wire>([s = b](const uint8_t * p, size_t n) { s->on_packet(p, n); }, [s = a] { s->on_ready(); });
        ba = std::make_unique<Wire>([s = a](const uint8_t * p, size_t n) { s->on_packet(p, n); }, [s = b] { s->on_ready(); });
        a->start();
        b->start();
    }
    bool wait_closed(int ms = 5000) {
        for (int i = 0; i < ms / 10 && (closed_a < 0 || closed_b < 0); i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        return closed_a >= 0 && closed_b >= 0;
    }
    void cut() {
        ab->down = ba->down = true;
        a->close(sy::LinkClose::Down);
        b->close(sy::LinkClose::Down);
    }
    ~Radio() {
        if (a) a->close(sy::LinkClose::Cancelled);
        if (b) b->close(sy::LinkClose::Cancelled);
        CHECK(wait_closed());
    }
};

}  // namespace sync_test

void test_sync_service() {
    g_case = "sync_service";
    using namespace sync_test;
    const fs::path da = fresh_dir("svc_a"), db = fresh_dir("svc_b");
    FakeHost ha("snapshot-of-A", R"({"llm_rerank/typo":false})"), hb("snapshot-of-B", R"({"llm_rerank/typo":true})");
    ha.mapping_dir = da.u8string();
    hb.mapping_dir = db.u8string();
    spit(da / "emoji_custom.txt", "a\t甲\n");
    spit(db / "emoji_custom.txt", "b\t乙\n");
    Events ea, eb;
    sy::Service a(da.u8string(), {"Mac", "macos"}, ha, ea.emit());
    sy::Service b(db.u8string(), {"Phone", "android"}, hb, eb.emit());
    std::string err;
    const std::string id_a = field(a.identity_json(), "id"), id_b = field(b.identity_json(), "id");
    CHECK(!id_a.empty() && id_a != id_b);
    // 同一用户目录再开一次，身份不变
    {
        FakeHost hx("", "");
        sy::Service again(da.u8string(), {"Mac", "macos"}, hx, [](const std::string &, const std::string &) {});
        CHECK_EQ(field(again.identity_json(), "id"), id_a);
    }

    std::unique_ptr<Radio> radio;
    const auto connect = [&] {   // a 是中心
        const int na = ea.count("link"), nb = eb.count("link");
        radio = std::make_unique<Radio>(a, b);
        CHECK_EQ(field(ea.wait("link", na + 1), "up"), std::string("true"));
        CHECK_EQ(field(eb.wait("link", nb + 1), "up"), std::string("true"));
    };
    const auto disconnect = [&] {
        radio.reset();
        CHECK_EQ(field(ea.wait("link", ea.count("link")), "up"), std::string("false"));
    };
    connect();

    // 1. 拒绝：B 发起（选对方 A 做主机），A 拒绝，双方都没加入信任列表，也没传任何内容
    CHECK(b.pair_linked(id_a, false, &err));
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

    CHECK(radio->wait_closed());     // 没办成就断开，由中心重新接
    connect();

    // 2. 两端都确认：配对成功但不自动同步（等用户调完同步项后再手动同步）
    CHECK(b.pair_linked(id_a, false, &err));
    CHECK(!ea.wait("pair_code", 2).empty() && !eb.wait("pair_code", 2).empty());
    CHECK(a.confirm(id_b, true));
    CHECK(b.confirm(id_a, true));
    CHECK(!ea.wait("paired").empty() && !eb.wait("paired").empty());
    CHECK(ha.got_snap.empty() && hb.got_snap.empty() && hb.got_cfg.empty());
    CHECK(a.peers_json().find("\"name\":\"Phone\"") != std::string::npos);
    CHECK(a.peers_json().find("\"role\":\"host\"") != std::string::npos);
    CHECK(b.peers_json().find("\"role\":\"client\"") != std::string::npos);

    // 首次手动同步：词频双向；配置从主机 A 单向覆盖连接方 B
    CHECK(b.sync_now(id_a, &err));
    std::string sa = ea.wait("synced"), sb = eb.wait("synced");
    CHECK_EQ(field(sa, "ok"), std::string("true"));
    CHECK_EQ(field(sb, "ok"), std::string("true"));
    CHECK(ha.got_snap == std::vector<std::string>{"snapshot-of-B"});
    CHECK(hb.got_snap == std::vector<std::string>{"snapshot-of-A"});
    CHECK_EQ(ha.got_peer, id_b);
    CHECK(hb.got_cfg == std::vector<std::string>{R"({"llm_rerank/typo":false})"});
    std::string ma, mb;                                  // 合并后两边导出的映射相同，下次同步才能跳过
    CHECK(sy::export_mapping(da.u8string(), &ma, &err) && sy::export_mapping(db.u8string(), &mb, &err) && ma == mb);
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
    // 3. 配置开关只在主机上：连接方改不了；主机关掉后不再同步配置，快照没变也不再发
    CHECK(!b.set_peer(id_a, R"({"config":false})", &err));
    CHECK(a.set_peer(id_b, R"({"config":false})", &err));
    CHECK(b.sync_now(id_a, &err));
    sa = ea.wait("synced", 2);
    sb = eb.wait("synced", 2);
    CHECK(eb.count("synced") == 2);
    CHECK_EQ(field(sb, "ok"), std::string("true"));
    CHECK_EQ(field(sb, "config_received"), std::string("false"));
    CHECK_EQ(field(sa, "config_sent"), std::string("false"));
    CHECK_EQ(field(sa, "mapping_sent"), std::string("false"));
    CHECK_EQ(slurp(db / "emoji_custom.txt"), std::string("b\t乙\na\t甲\n"));
    CHECK(b.set_peer(id_a, R"({"mapping":true})", &err));
    CHECK_EQ(hb.got_cfg.size(), (size_t)1);
    CHECK_EQ(field(sb, "userdb_received"), std::string("false"));   // A 的快照没变

    // 4. 关掉词频：不交换快照
    CHECK(b.set_peer(id_a, R"({"userdb":false})", &err));
    const int exports_before = ha.exports;
    CHECK(b.sync_now(id_a, &err));
    sb = eb.wait("synced", 3);
    CHECK_EQ(field(sb, "ok"), std::string("true"));
    CHECK_EQ(ha.exports, exports_before);
    CHECK_EQ(field(sb, "mapping_received"), std::string("true"));
    CHECK_EQ(slurp(db / "emoji_custom.txt"), std::string(""));

    // 5. 没接着时单方解除配对：重新接上后 B 点同步收到 'X' 帧，自动清除配对且什么都不传
    disconnect();
    CHECK(!b.sync_now(id_a, &err));
    CHECK(a.forget(id_b));
    CHECK_EQ(a.peers_json(), std::string("[]"));
    CHECK(b.set_peer(id_a, R"({"userdb":true})", &err));
    const size_t got_before = ha.got_snap.size();
    connect();
    CHECK(b.sync_now(id_a, &err));
    sb = eb.wait("synced", 4);
    CHECK_EQ(field(sb, "ok"), std::string("false"));
    CHECK_EQ(field(sb, "unpaired"), std::string("true"));
    CHECK_EQ(ha.got_snap.size(), got_before);
    CHECK_EQ(b.peers_json(), std::string("[]"));
    CHECK(!b.sync_now("sz-unknown", &err));
    CHECK(radio->wait_closed());

    // 5b. 解除配对后重配：保留历史同步状态（last_ms > 0、last_ok=true）与偏好（A 的 config=false）
    connect();
    CHECK(b.pair_linked(id_a, false, &err));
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
        Radio link(c, d);
        const std::string id_c = field(c.identity_json(), "id");
        CHECK(!ed.wait("link").empty());
        CHECK(d.pair_linked(id_c, true, &err));
        CHECK(!ec.wait("paired", 1, 5000).empty());
        CHECK(!ed.wait("paired", 1, 5000).empty());
        c.stop();
        d.stop();
    }
}

void test_packet_stream() {
    g_case = "packet_stream";
    using namespace sync_test;
    std::mt19937 rng(7);
    std::string data(300000, '\0');
    for (char & c : data) c = char(rng());
    const auto close_of = [](sy::PacketStream & s) {
        auto why = sy::LinkClose::Normal;
        for (int i = 0; i < 500 && !s.closed(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        return s.closed(&why) ? int(why) : -1;
    };
    for (size_t packet : {size_t(20), size_t(244), size_t(512)}) {   // 两个方向同时传
        StreamPair p(packet);
        p.a->start();
        p.b->start();
        std::string got_a(data.size(), '\0'), got_b(data.size(), '\0');
        bool ok[4] = {};
        std::thread t1([&] { ok[0] = p.a->write_all(data.data(), data.size()); });
        std::thread t2([&] { ok[1] = p.b->write_all(data.data(), data.size()); });
        std::thread t3([&] { ok[2] = p.a->read_exact(&got_a[0], got_a.size()); });
        ok[3] = p.b->read_exact(&got_b[0], got_b.size());
        t1.join();
        t2.join();
        t3.join();
        CHECK(ok[0] && ok[1] && ok[2] && ok[3]);
        CHECK(got_a == data && got_b == data);
        CHECK(p.ab->largest <= packet);
    }
    {   // 对方不读：最多发满一个窗口，超时后两边都关闭
        StreamPair p;
        p.a->start();
        p.b->start();
        p.a->set_timeout(300);
        CHECK(!p.a->write_all(data.data(), data.size()));
        CHECK_EQ(close_of(*p.a), int(sy::LinkClose::Stalled));
        CHECK_EQ(close_of(*p.b), int(sy::LinkClose::Stalled));
        CHECK(p.ab->count <= 1 + 64 + 1);   // HELLO、窗口、CLOSE
    }
    {   // 丢一个包：接收方发现序号不连续，告诉对方后关闭
        StreamPair p;
        p.ab->drop_at = 20;
        p.a->start();
        p.b->start();
        std::string got(data.size(), '\0');
        std::thread t([&] { CHECK(!p.a->write_all(data.data(), data.size())); });
        CHECK(!p.b->read_exact(&got[0], got.size()));
        t.join();
        CHECK_EQ(close_of(*p.a), int(sy::LinkClose::Lost));
    }
    {   // 对方说完就关：已送到的仍读得完，之后才失败
        StreamPair p;
        p.a->start();
        p.b->start();
        CHECK(p.a->write_all("hello", 5));
        p.a->close(sy::LinkClose::Normal);
        CHECK_EQ(close_of(*p.b), int(sy::LinkClose::Normal));
        char got[6] = {};
        CHECK(p.b->read_exact(got, 5) && std::string(got) == "hello");
        CHECK(!p.b->read_exact(got, 1));
        CHECK(!p.a->read_exact(got, 1));
    }
    for (auto & bad : {std::string("\x10\x01\x00\x40", 4), std::string("\x7f", 1), std::string("\x02\x00\x00\x00\x05", 5)}) {
        StreamPair p;   // 原型的版本、不认识的包、确认了没发过的数据
        p.a->start();
        p.a->on_packet(reinterpret_cast<const uint8_t *>(bad.data()), bad.size());
        CHECK_EQ(close_of(*p.a), int(bad[0] == 0x10 ? sy::LinkClose::Version : sy::LinkClose::Protocol));
    }
}

void test_sync_link() {
    g_case = "sync_link";
    using namespace sync_test;
    // 词频大一些，让会话要传一会儿
    std::string big = "snapshot-of-A";
    std::mt19937 rng(3);
    for (int i = 0; i < 40000; i++) big += char('a' + rng() % 26);
    const fs::path da = fresh_dir("link_a"), db = fresh_dir("link_b");
    FakeHost ha(big, R"({"llm_rerank/typo":false})"), hb("snapshot-of-B", "{}");
    Events ea, eb;
    sy::Service pc(da.u8string(), {"PC", "windows"}, ha, ea.emit());       // 中心
    sy::Service mac(db.u8string(), {"Mac", "macos"}, hb, eb.emit());       // 外设
    std::string err;
    const std::string id_a = field(pc.identity_json(), "id"), id_b = field(mac.identity_json(), "id");
    CHECK(!pc.pair_linked(id_b, true, &err));                              // 还没接上
    auto radio = std::make_unique<Radio>(pc, mac);
    std::string up = ea.wait("link");
    CHECK_EQ(field(up, "peer"), id_b);
    CHECK_EQ(field(up, "name"), std::string("Mac"));
    CHECK_EQ(field(up, "up"), std::string("true"));
    CHECK_EQ(field(eb.wait("link"), "platform"), std::string("windows"));

    // 1. 外设发起配对；配对后连接还在，接着由中心、外设先后发起同步
    CHECK(!pc.sync_now("nobody", &err));
    CHECK(mac.pair_linked(id_a, false, &err));
    const std::string ca = ea.wait("pair_code"), cb = eb.wait("pair_code");
    CHECK(!ca.empty() && field(ca, "code") == field(cb, "code"));
    CHECK_EQ(field(ca, "incoming"), std::string("true"));
    CHECK(pc.confirm(id_b, true) && mac.confirm(id_a, true));
    CHECK(!ea.wait("paired").empty() && !eb.wait("paired").empty());
    CHECK(pc.sync_now(id_b, &err));
    CHECK_EQ(field(ea.wait("synced", 1), "ok"), std::string("true"));
    CHECK_EQ(field(eb.wait("synced", 1), "ok"), std::string("true"));
    CHECK(hb.got_snap == std::vector<std::string>{big});
    CHECK(ha.got_snap == std::vector<std::string>{"snapshot-of-B"});
    CHECK_EQ(hb.got_cfg.size(), (size_t)1);
    CHECK(mac.sync_now(id_a, &err));
    CHECK_EQ(field(ea.wait("synced", 2), "ok"), std::string("true"));
    CHECK_EQ(field(eb.wait("synced", 2), "ok"), std::string("true"));
    CHECK(radio->closed_a < 0 && radio->closed_b < 0);

    // 2. 两边同时点“立即同步”，每次都要各自有结果，连接不断
    int n = 2;
    for (int i = 0; i < 20; i++) {
        const int before_a = ea.count("synced"), before_b = eb.count("synced");
        std::thread t([&] { std::string e; mac.sync_now(id_a, &e); });
        pc.sync_now(id_b, &err);
        t.join();
        CHECK_EQ(field(ea.wait("synced", before_a + 1), "ok"), std::string("true"));
        CHECK_EQ(field(eb.wait("synced", before_b + 1), "ok"), std::string("true"));
        std::this_thread::sleep_for(std::chrono::milliseconds(150));       // 可能还有对方那一次
        n = ea.count("synced");
        CHECK(n == eb.count("synced") && n <= before_a + 2);
    }
    for (auto * ev : {&ea, &eb}) {
        std::lock_guard<std::mutex> lk(ev->mu);
        for (auto & e : ev->list)
            if (e.first == "synced") CHECK_EQ(field(e.second, "ok"), std::string("true"));
    }
    CHECK(radio->closed_a < 0 && ea.count("link") == 1);

    // 3. 传到一半断了：两边都收到失败，重新接上后能再同步
    {
        std::lock_guard<std::mutex> lk(ha.mu);
        ha.set(big + "2");
    }
    radio->ab->on_cut = [r = radio.get()] { r->cut(); };
    radio->ab->cut_at = radio->ab->count + 60;
    CHECK(mac.sync_now(id_a, &err));
    CHECK_EQ(field(eb.wait("synced", n + 1), "ok"), std::string("false"));
    CHECK_EQ(field(ea.wait("synced", n + 1), "ok"), std::string("false"));
    CHECK_EQ(field(ea.wait("link", 2), "up"), std::string("false"));
    CHECK(radio->wait_closed());
    CHECK_EQ(int(radio->closed_a), int(sy::LinkClose::Down));
    CHECK(!pc.sync_now(id_b, &err));                                // 没有连接
    radio = std::make_unique<Radio>(pc, mac);
    CHECK(!ea.wait("link", 3).empty() && !eb.wait("link", 3).empty());
    CHECK(mac.sync_now(id_a, &err));
    CHECK_EQ(field(eb.wait("synced", n + 2), "ok"), std::string("true"));
    CHECK_EQ(hb.got_snap.back(), big + "2");

    // 4. 又来一条连接：中心是同一台时留新的，这台设备不算断开过
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));       // 等上一次同步收尾
        const int links = ea.count("link");
        auto second = std::make_unique<Radio>(pc, mac);
        CHECK(radio->wait_closed());
        CHECK_EQ(int(radio->closed_a), int(sy::LinkClose::Duplicate));
        CHECK_EQ(int(radio->closed_b), int(sy::LinkClose::Duplicate));
        CHECK_EQ(field(ea.wait("link", links + 1), "up"), std::string("true"));
        CHECK_EQ(ea.count("link"), links + 1);
        radio = std::move(second);
        // 正在同步时又来一条：留正在用的，同步不受影响
        ha.set(big + "3");
        std::unique_ptr<Radio> extra;
        radio->ab->on_cut = [&] { extra = std::make_unique<Radio>(pc, mac); };
        radio->ab->cut_at = radio->ab->count + 20;
        const int s0 = ea.count("synced");
        CHECK(pc.sync_now(id_b, &err));
        CHECK_EQ(field(ea.wait("synced", s0 + 1), "ok"), std::string("true"));
        CHECK_EQ(field(eb.wait("synced", s0 + 1), "ok"), std::string("true"));
        CHECK(extra && extra->wait_closed() && extra->closed_a == int(sy::LinkClose::Duplicate));
        CHECK(radio->closed_a < 0);
        extra.reset();
        // 中心换成对方：两端都留下中心 id 较小的那条
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        const bool keep_old = id_a < id_b;
        auto crossed = std::make_unique<Radio>(mac, pc);
        Radio & lost = keep_old ? *crossed : *radio;
        Radio & kept = keep_old ? *radio : *crossed;
        CHECK(lost.wait_closed());
        CHECK(lost.closed_a == int(sy::LinkClose::Duplicate) && lost.closed_b == int(sy::LinkClose::Duplicate));
        CHECK(kept.closed_a < 0 && kept.closed_b < 0);
        const int s = ea.count("synced");
        CHECK(pc.sync_now(id_b, &err));
        CHECK_EQ(field(ea.wait("synced", s + 1), "ok"), std::string("true"));
        crossed.reset();
        radio.reset();
        // 中心换成对方，要留的是新的，而旧的正在传：传完才关，同步不受影响
        {
            sy::Service & larger = keep_old ? mac : pc;
            sy::Service & smaller = keep_old ? pc : mac;
            const int up = ea.count("link");
            radio = std::make_unique<Radio>(larger, smaller);
            CHECK_EQ(field(ea.wait("link", up + 1), "up"), std::string("true"));
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            ha.set(big + "4");
            std::unique_ptr<Radio> fresh;
            Wire & data = keep_old ? *radio->ba : *radio->ab;              // 从 pc 发出的方向
            data.on_cut = [&] {
                fresh = std::make_unique<Radio>(smaller, larger);
                for (int i = 0; i < 500 && ea.count("link") < up + 2; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            };
            data.cut_at = data.count + 20;
            const int t0 = ea.count("synced"), t1 = eb.count("synced");
            CHECK(pc.sync_now(id_b, &err));
            CHECK_EQ(field(ea.wait("synced", t0 + 1), "ok"), std::string("true"));
            CHECK_EQ(field(eb.wait("synced", t1 + 1), "ok"), std::string("true"));
            CHECK_EQ(hb.got_snap.back(), big + "4");
            CHECK(radio->wait_closed());
            CHECK_EQ(int(radio->closed_a), int(sy::LinkClose::Duplicate));
            CHECK(fresh && fresh->closed_a < 0 && fresh->closed_b < 0);
            CHECK(pc.sync_now(id_b, &err));
            CHECK_EQ(field(ea.wait("synced", t0 + 2), "ok"), std::string("true"));
        }
        radio.reset();
        radio = std::make_unique<Radio>(pc, mac);
    }

    // 5. 解除配对顺着连接告诉对方；之后还能在同一条连接上重新配对
    for (int i = 0; i < 500 && !(field(ea.wait("link", ea.count("link")), "up") == "true"); i++)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    CHECK(pc.forget(id_b));
    CHECK(!eb.wait("unpaired", 1, 5000).empty());
    CHECK_EQ(mac.peers_json(), std::string("[]"));
    CHECK(pc.pair_linked(id_b, true, &err));
    CHECK(!ea.wait("pair_code", 2).empty() && !eb.wait("pair_code", 2).empty());
    CHECK(mac.confirm(id_a, false) && pc.confirm(id_b, true));             // 这次拒绝
    CHECK(!ea.wait("pair_failed").empty() && !eb.wait("pair_failed").empty());
    CHECK(radio->wait_closed());

    // 6. 接着的时候停掉服务：不卡住，对方也知道断了
    radio = std::make_unique<Radio>(pc, mac);
    const int links = eb.count("link");
    for (int i = 0; i < 500 && eb.count("link") == links; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    pc.stop();
    CHECK(radio->wait_closed());
    CHECK_EQ(int(radio->closed_b), int(sy::LinkClose::Cancelled));
    CHECK(!pc.open_link(true, 244, [](const uint8_t *, size_t) { return 1; }, [](sy::LinkClose) {}));
    mac.stop();
}

// 经蓝牙把 WebDAV 设置发给已配对的设备（ime-303）
void test_sync_offer() {
    g_case = "sync_offer";
    using namespace sync_test;
    const fs::path da = fresh_dir("offer_a"), db = fresh_dir("offer_b");
    FakeHost ha("snapshot-of-A", R"({"llm_rerank/typo":false})"), hb("snapshot-of-B", "{}");
    Events ea, eb;
    sy::Service a(da.u8string(), {"Mac", "macos"}, ha, ea.emit());
    sy::Service b(db.u8string(), {"Phone", "android"}, hb, eb.emit());
    std::string err;
    const std::string id_a = field(a.identity_json(), "id"), id_b = field(b.identity_json(), "id");
    const std::string text = R"({"address":"https://dav.example.com/","password":"p\"w\\d"})";
    auto radio = std::make_unique<Radio>(a, b);
    CHECK(!ea.wait("link").empty() && !eb.wait("link").empty());
    CHECK(!a.send_offer(id_b, text, &err));                          // 还没配对
    CHECK(a.pair_linked(id_b, true, &err));
    CHECK(!ea.wait("pair_code").empty() && !eb.wait("pair_code").empty());
    CHECK(a.confirm(id_b, true) && b.confirm(id_a, true));
    CHECK(!ea.wait("paired").empty() && !eb.wait("paired").empty());

    // 对方不能接收（旧版、还没有界面的平台）：说明要更新，连接不断，也不算同步过
    CHECK(a.send_offer(id_b, text, &err));
    std::string r = ea.wait("offered");
    CHECK_EQ(field(r, "ok"), std::string("false"));
    CHECK(field(r, "error").find("更新") != std::string::npos);
    CHECK_EQ(eb.count("offer"), 0);

    // 两个方向都能发，内容原样送到，不同步别的
    a.accept_offers(true);
    b.accept_offers(true);
    CHECK(a.send_offer(id_b, text, &err));
    CHECK_EQ(field(ea.wait("offered", 2), "ok"), std::string("true"));
    r = eb.wait("offer");
    CHECK_EQ(field(r, "text"), text);
    CHECK_EQ(field(r, "peer"), id_a);
    CHECK_EQ(field(r, "name"), std::string("Mac"));
    CHECK(b.send_offer(id_a, text, &err));
    CHECK_EQ(field(eb.wait("offered"), "ok"), std::string("true"));
    CHECK_EQ(field(ea.wait("offer"), "text"), text);
    CHECK(ea.count("synced") == 0 && eb.count("synced") == 0 && ea.count("sync_progress") == 0 && eb.count("sync_progress") == 0);
    CHECK(ha.got_snap.empty() && hb.got_snap.empty() && ha.got_cfg.empty() && hb.got_cfg.empty());
    CHECK(a.peers_json().find("\"last_ms\":0") != std::string::npos);
    CHECK(radio->closed_a < 0 && radio->closed_b < 0);

    // 一收到结果马上再发：上一次的收尾不能把新的这份拿走
    for (int i = 0; i < 60; i++) {
        const int o = ea.count("offered"), got = eb.count("offer");
        CHECK(a.send_offer(id_b, text, &err));
        CHECK_EQ(field(ea.wait("offered", o + 1), "ok"), std::string("true"));
        CHECK(!eb.wait("offer", got + 1, 2000).empty());
    }

    // 一边发设置、另一边同时点同步：各自都有结果
    for (int i = 0; i < 20; i++) {
        const int o = ea.count("offered"), s = eb.count("synced"), got = eb.count("offer");
        std::thread t([&] { std::string e; b.sync_now(id_a, &e); });
        CHECK(a.send_offer(id_b, text, &err));
        t.join();
        CHECK_EQ(field(ea.wait("offered", o + 1), "ok"), std::string("true"));
        CHECK_EQ(field(eb.wait("synced", s + 1), "ok"), std::string("true"));
        CHECK(!eb.wait("offer", got + 1).empty());
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        CHECK(ea.count("offered") == o + 1 && eb.count("synced") == s + 1 && eb.count("offer") == got + 1);
    }

    CHECK(!a.send_offer(id_b, std::string(sy::kMaxOffer + 1, 'x'), &err));
    // 不写进用户目录
    for (const auto & dir : {da, db})
        for (const auto & f : fs::recursive_directory_iterator(dir))
            if (f.is_regular_file()) CHECK(slurp(f.path()).find("dav.example.com") == std::string::npos);

    // 对方已经解除配对：发不出去，内容不留着
    radio.reset();
    CHECK(b.forget(id_a));
    CHECK(!a.send_offer(id_b, text, &err));                          // 没接上
    const int links = ea.count("link"), o = ea.count("offered");
    radio = std::make_unique<Radio>(a, b);
    CHECK(!ea.wait("link", links + 1).empty());
    CHECK(a.send_offer(id_b, text, &err));
    CHECK_EQ(field(ea.wait("offered", o + 1), "ok"), std::string("false"));
    CHECK_EQ(a.peers_json(), std::string("[]"));
    a.stop();
    b.stop();
}

// 与离线同步共用一把锁：离线同步正在合并时蓝牙这边不排队，马上有结果；蓝牙同步时离线同步也拿不到（ime-303）
void test_sync_gate() {
    g_case = "sync_gate";
    using namespace sync_test;
    const fs::path da = fresh_dir("gate_a"), db = fresh_dir("gate_b");
    FakeHost ha("snapshot-of-A", "{}"), hb("snapshot-of-B", "{}");
    Events ea, eb;
    auto gate = std::make_shared<sy::SessionGate>();
    std::atomic<int> free_during{0}, stages{0};
    sy::Service mac(db.u8string(), {"Mac", "macos"}, hb, [&, emit = eb.emit()](const std::string & e, const std::string & d) {
        if (e == "sync_progress") {
            stages++;
            if (gate->try_enter()) free_during++;
        }
        emit(e, d);
    }, gate);
    sy::Service pc(da.u8string(), {"PC", "windows"}, ha, ea.emit());
    std::string err;
    const std::string id_a = field(pc.identity_json(), "id"), id_b = field(mac.identity_json(), "id");
    auto radio = std::make_unique<Radio>(pc, mac);
    CHECK(!ea.wait("link").empty() && !eb.wait("link").empty());
    CHECK(pc.pair_linked(id_b, true, &err));
    CHECK(!ea.wait("pair_code").empty() && !eb.wait("pair_code").empty());
    CHECK(pc.confirm(id_b, true) && mac.confirm(id_a, true));
    CHECK(!ea.wait("paired").empty() && !eb.wait("paired").empty());
    CHECK(pc.sync_now(id_b, &err));
    CHECK_EQ(field(ea.wait("synced", 1), "ok"), std::string("true"));
    CHECK_EQ(field(eb.wait("synced", 1), "ok"), std::string("true"));
    CHECK(stages > 0 && free_during == 0);
    {
        // 结束事件发出时还没放开锁，等一下
        auto offline = gate->try_enter();
        for (int i = 0; i < 200 && !offline; i++) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            offline = gate->try_enter();
        }
        CHECK(static_cast<bool>(offline));
        const int exports = hb.exports;
        CHECK(pc.sync_now(id_b, &err));
        CHECK_EQ(field(ea.wait("synced", 2), "ok"), std::string("false"));
        CHECK_EQ(hb.exports, exports);
    }
    CHECK(static_cast<bool>(gate->try_enter()));
    radio.reset();
    pc.stop();
    mac.stop();
}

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

int main(int argc, char ** argv) {
    g_root = argc > 1 ? fs::u8path(argv[1]) : (fs::temp_directory_path() / "suzu_sync_unit_tests");
    fs::create_directories(g_root);
    test_sync_settings_merge();
    test_sync_userdb_snapshot();
    test_sync_channel();
    test_sync_habits();
    test_sync_pack();
    test_sync_patch();
    test_sync_delta();
    test_sync_random();
    test_sync_mapping();
    test_cold_interrupted();
    test_sync_interruption();
    test_sync_service();
    test_packet_stream();
    test_sync_link();
    test_sync_offer();
    test_store_update();
    test_sync_gate();
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
