#include "sync/session.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

#include "sync/pack.h"
#include "sync/snapshot_patch.h"
#include "util/json_lite.h"

namespace suzu::input::sync {

namespace {

struct Wants {
    bool userdb = false;
    bool cold = false;
    bool recent = false;
    bool mapping = false;
    bool host = false, config = false;
    bool offers = false, offer_only = false;
    std::string have;
    int version = 1;
    std::string base, cold_sum, recent_sum, mapping_sum;
};

std::string encode_wants(const SessionPrefs & p, const Wants & mine) {
    return std::string("{\"userdb\":") + (p.userdb ? "true" : "false") + ",\"cold\":" + (p.cold ? "true" : "false") +
           ",\"recent\":" + (p.recent ? "true" : "false") + ",\"mapping\":" + (p.mapping ? "true" : "false") +
           ",\"host\":" + (p.host ? "true" : "false") +
           ",\"config\":" + (p.config ? "true" : "false") +
           (p.accept_offers ? ",\"offers\":true" : "") + (p.offer_only ? ",\"offer_only\":true" : "") +
           ",\"have\":" + json::quote(mine.have) +
           (mine.version < 2 ? "" : ",\"v\":2,\"base\":" + json::quote(mine.base) + ",\"cold_sum\":" + json::quote(mine.cold_sum) +
                                        ",\"recent_sum\":" + json::quote(mine.recent_sum) + ",\"mapping_sum\":" + json::quote(mine.mapping_sum)) + "}";
}

bool decode_wants(const std::string & s, Wants * w) {
    std::vector<std::pair<std::string, json::Value>> kv;
    std::string err;
    if (!json::parse_flat_object(s, &kv, &err)) return false;
    for (auto & e : kv) {
        if (e.first == "userdb" && e.second.kind == json::Value::Bool) w->userdb = e.second.b;
        else if (e.first == "cold" && e.second.kind == json::Value::Bool) w->cold = e.second.b;
        else if (e.first == "recent" && e.second.kind == json::Value::Bool) w->recent = e.second.b;
        else if (e.first == "mapping" && e.second.kind == json::Value::Bool) w->mapping = e.second.b;
        else if (e.first == "host" && e.second.kind == json::Value::Bool) w->host = e.second.b;
        else if (e.first == "config" && e.second.kind == json::Value::Bool) w->config = e.second.b;
        else if (e.first == "offers" && e.second.kind == json::Value::Bool) w->offers = e.second.b;
        else if (e.first == "offer_only" && e.second.kind == json::Value::Bool) w->offer_only = e.second.b;
        else if (e.first == "have" && e.second.kind == json::Value::String) w->have = e.second.str;
        else if (e.first == "v" && e.second.kind == json::Value::Number && e.second.num >= 2) w->version = 2;
        else if (e.first == "base" && e.second.kind == json::Value::String) w->base = e.second.str;
        else if (e.first == "cold_sum" && e.second.kind == json::Value::String) w->cold_sum = e.second.str;
        else if (e.first == "recent_sum" && e.second.kind == json::Value::String) w->recent_sum = e.second.str;
        else if (e.first == "mapping_sum" && e.second.kind == json::Value::String) w->mapping_sum = e.second.str;
    }
    return true;
}

SessionResult fail(SessionResult r, const std::string & why) {
    r.ok = false;
    if (r.error.empty()) r.error = why;
    return r;
}

struct Incoming {
    bool userdb = false, patch = false, same = false, config = false, cold = false, recent = false, mapping = false;
    std::string snapshot, config_json, cold_data, recent_data, mapping_data, offer;
};

bool receive_all(SecureChannel & ch, Incoming * in) {
    while (true) {
        char t = 0;
        std::string body;
        if (!ch.recv(&t, &body)) return false;
        if (t == 'c') {
            std::string plain;
            if (!unpack(body, kMaxFrame, &plain) || plain.empty()) return false;
            t = plain[0];
            body = plain.substr(1);
        }
        switch (t) {
            case 'E': return true;
            case 'W':
                in->patch = true;
                in->snapshot = std::move(body);
                break;
            case 'U':
                in->userdb = true;
                in->snapshot = std::move(body);
                break;
            case 'u': in->same = true; break;
            case 'C':
                in->config = true;
                in->config_json = std::move(body);
                break;
            case 'B':
                in->cold = true;
                in->cold_data = std::move(body);
                break;
            case 'M':
                in->mapping = true;
                in->mapping_data = std::move(body);
                break;
            case 'R':
                in->recent = true;
                in->recent_data = std::move(body);
                break;
            case 'S':
                if (body.size() > kMaxOffer) return false;
                in->offer = std::move(body);
                break;
            default: return false;
        }
    }
}

// 小的内容压不出多少，直接发
bool send_content(SecureChannel & ch, bool packed, char type, const std::string & body) {
    if (packed && body.size() >= 256) {
        const std::string p = pack(std::string(1, type) + body);
        if (p.size() < body.size()) return ch.send('c', p);
    }
    return ch.send(type, body);
}

// 发给一台设备的快照：最近一份，和还没得到确认时的前一份（对方可能没收下新的）
class SentSnapshots {
public:
    SentSnapshots(const std::string & dir, const std::string & peer) {
        if (dir.empty() || peer.empty()) return;
        last_ = std::filesystem::u8path(dir) / (peer + ".txt");
        prev_ = std::filesystem::u8path(dir) / (peer + ".prev.txt");
    }
    // 对方手上的是哪一份；都不是时为空
    std::string find(const std::string & id) {
        if (last_.empty() || id.empty()) return {};
        for (const auto * p : {&last_, &prev_}) {
            std::string s = read(*p);
            if (s.empty() || snapshot_id(s) != id) continue;
            held_ = p;
            return s;
        }
        return {};
    }
    void put(const std::string & snapshot) {
        if (last_.empty()) return;
        std::error_code ec;
        std::filesystem::create_directories(last_.parent_path(), ec);
        if (held_ == &last_) std::filesystem::rename(last_, prev_, ec);
        std::ofstream out(last_, std::ios::binary | std::ios::trunc);
        out << snapshot;                         // 没写成也不要紧：哈希对不上，下次发整份
    }
    void confirmed() {
        std::error_code ec;
        if (!prev_.empty()) std::filesystem::remove(prev_, ec);
    }

private:
    static std::string read(const std::filesystem::path & p) {
        std::ifstream in(p, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), {}};
    }
    std::filesystem::path last_, prev_;
    const std::filesystem::path * held_ = nullptr;
};

}  // namespace

std::string snapshot_hash(const std::string & snapshot) { return to_hex(blake2b(snapshot, 32)); }

SessionResult run_session(SecureChannel & ch, bool initiator, Host & host, const std::string & peer_id, const SessionPrefs & wanted) {
    SessionPrefs prefs = wanted;
    if (prefs.offer_only) prefs.userdb = prefs.cold = prefs.recent = prefs.mapping = prefs.config = false;
    SessionResult r;
    r.offer_only = prefs.offer_only;
    r.have = prefs.have;
    // 1. 交换意愿。小的几类先导出，把哈希带上：两端一样就不用发
    Wants theirs, ours;
    ours.version = prefs.version;
    ours.have = prefs.have;
    std::string body, base, cold_out, recent_out, mapping_out, cold_err, recent_err, mapping_err;
    const bool cold_ok = prefs.cold && host.export_cold(&cold_out, &cold_err);
    const bool recent_ok = prefs.recent && host.export_recent(&recent_out, &recent_err);
    const bool mapping_exported = prefs.mapping && host.export_mapping(&mapping_out, &mapping_err);
    if (cold_ok) ours.cold_sum = snapshot_hash(cold_out);
    if (recent_ok) ours.recent_sum = snapshot_hash(recent_out);
    if (mapping_exported) ours.mapping_sum = snapshot_hash(mapping_out);
    if (prefs.userdb && prefs.version >= 2 && host.peer_snapshot(peer_id, &base)) {
        if (base.empty()) ours.have.clear();     // 手上那份没了：让对方重发，不能说已经有
        else ours.base = snapshot_id(base);
    }
    char t = 0;
    const std::string mine = encode_wants(prefs, ours);
    if (initiator) {
        if (!ch.send('H', mine) || !ch.recv(&t, &body)) return fail(r, "连接中断");
    } else {
        if (!ch.recv(&t, &body) || !ch.send('H', mine)) return fail(r, "连接中断");
    }
    if (t == 'X') {
        r.unpaired = true;
        return fail(r, body.empty() ? "对方已解除配对" : body);
    }
    if (t == 'Z') {
        r.busy = true;
        return fail(r, body.empty() ? "对方正在和别的设备同步，请稍后再试" : body);
    }
    if (t != 'H' || !decode_wants(body, &theirs)) return fail(r, "对方的消息不对");
    const bool only = prefs.offer_only || theirs.offer_only;
    r.offer_only = only;
    if (only) {
        prefs.userdb = prefs.cold = prefs.recent = prefs.mapping = prefs.config = false;
        prefs.progress = nullptr;
    }
    const bool userdb = prefs.userdb && theirs.userdb;
    const bool cold = prefs.cold && theirs.cold;
    const bool recent = prefs.recent && theirs.recent;
    const bool mapping = prefs.mapping && theirs.mapping;
    // 配置只从主机流向连接方，开关在主机上。两端角色对不上（都是主机或都是连接方）时不同步配置
    const bool roles_ok = prefs.host != theirs.host;
    const bool send_config = roles_ok && prefs.host && prefs.config;
    const bool recv_config = !only && roles_ok && theirs.host && theirs.config;
    if (!roles_ok && !only) r.note = "两台设备的主机设置对不上，没有同步配置，请重新配对";

    const bool v2 = prefs.version >= 2 && theirs.version >= 2;
    const auto same = [&](const std::string & a, const std::string & b) { return v2 && !a.empty() && a == b; };
    const bool cold_same = cold && same(ours.cold_sum, theirs.cold_sum);
    const bool recent_same = recent && same(ours.recent_sum, theirs.recent_sum);
    const bool mapping_same = mapping && same(ours.mapping_sum, theirs.mapping_sum);

    // 2. 导出本机内容
    if (prefs.progress) prefs.progress("prepare");
    std::string snapshot, err;
    bool exported = false;
    const bool mapping_ok = mapping && mapping_exported;
    if (userdb) {
        exported = host.export_userdb(&snapshot, &err);
        if (!exported) r.error = "导出词典失败：" + err;
    }
    if (cold && !cold_ok && r.error.empty()) r.error = "导出小黑屋失败：" + cold_err;
    if (recent && !recent_ok && r.error.empty()) r.error = "导出最近用词失败：" + recent_err;
    if (mapping && !mapping_ok && r.error.empty()) r.error = "导出候选映射失败：" + mapping_err;
    SentSnapshots sent(prefs.sent_dir, peer_id);
    auto send_mine = [&]() -> bool {
        if (userdb && exported && !snapshot.empty()) {   // 空：本机还没有用户词典，只收不发
            const bool has = v2 && !theirs.base.empty() ? snapshot_id(snapshot) == theirs.base
                                                        : !theirs.have.empty() && snapshot_hash(snapshot) == theirs.have;
            if (has) {
                if (!ch.send('u', "")) return false;
            } else {
                const std::string old = v2 ? sent.find(theirs.base) : std::string();
                std::string patch = old.empty() ? std::string() : make_patch(old, snapshot);
                if (patch.size() >= snapshot.size() / 2) patch.clear();
                if (!(patch.empty() ? send_content(ch, v2, 'U', snapshot) : send_content(ch, v2, 'W', patch))) return false;
                r.userdb_sent = true;
                r.userdb_partial = !patch.empty();
                if (v2) sent.put(snapshot);
            }
        }
        if (cold && cold_ok && !cold_same && !cold_out.empty()) {
            if (!send_content(ch, v2, 'B', cold_out)) return false;
            r.cold_sent = true;
        }
        if (recent && recent_ok && !recent_same && !recent_out.empty()) {
            if (!send_content(ch, v2, 'R', recent_out)) return false;
            r.recent_sent = true;
        }
        if (mapping_ok && !mapping_same) {
            if (!send_content(ch, v2, 'M', mapping_out)) return false;
            r.mapping_sent = true;
        }
        if (send_config) {
            if (!send_content(ch, v2, 'C', host.export_config())) return false;
            r.config_sent = true;
        }
        if (!prefs.offer.empty()) {
            r.offer_unsupported = !theirs.offers;
            if (theirs.offers && !ch.send('S', prefs.offer)) return false;
            r.offer_sent = theirs.offers;
        }
        return ch.send('E', "");
    };

    // 3. 交换内容：I 先发后收，R 先收后发
    if (prefs.progress) prefs.progress("transfer");
    Incoming in;
    if (initiator) {
        if (!send_mine() || !receive_all(ch, &in)) return fail(r, "传输数据时连接中断");
    } else {
        if (!receive_all(ch, &in) || !send_mine()) return fail(r, "传输数据时连接中断");
    }

    // 4. 导入对方内容（只收双方都同意的）
    if (in.patch) {
        std::string whole;
        if (apply_patch(base, in.snapshot, &whole)) {
            in.snapshot = std::move(whole);
            in.userdb = true;
        } else {
            r.bad_base = true;
            r.error = "对方的词频拼不回来，请再同步一次";
        }
    }
    if (prefs.accept_offers) r.offer = std::move(in.offer);
    if (prefs.progress && (in.userdb || in.cold || in.recent || in.mapping || in.config)) prefs.progress("merge");
    bool ok = r.error.empty();
    if (userdb && in.userdb) {
        const std::string h = snapshot_hash(in.snapshot);
        if (host.import_userdb(peer_id, in.snapshot, &err)) {
            r.userdb_received = true;
            r.have = h;
        } else {
            ok = false;
            r.error = "合并词典失败：" + err;
        }
    }
    if (cold && in.cold) {
        if (host.import_cold(in.cold_data, &err)) {
            r.cold_received = true;
        } else {
            ok = false;
            if (r.error.empty()) r.error = "合并小黑屋失败：" + err;
        }
    }
    if (recent && in.recent) {
        if (host.import_recent(in.recent_data, &err)) {
            r.recent_received = true;
        } else {
            ok = false;
            if (r.error.empty()) r.error = "合并最近用词失败：" + err;
        }
    }
    if (mapping_ok && !mapping_same) {
        if (in.mapping && host.import_mapping(in.mapping_data, &err)) {
            r.mapping_received = true;
        } else {
            ok = false;
            if (r.error.empty()) r.error = in.mapping ? "合并候选映射失败：" + err : "对方未发送候选映射";
        }
    }
    if (recv_config && in.config) {
        std::string applied;
        if (host.import_config(in.config_json, &applied, &err)) {
            r.config_received = true;
            r.config_applied = applied.empty() ? "[]" : applied;
        } else {
            ok = false;
            r.error = "导入配置失败：" + err;
        }
    }

    // 5. 交换结果
    if (prefs.progress) prefs.progress("wait");
    const std::string done = ok ? "1" : "0";
    if (initiator) {
        if (!ch.send('D', done) || !ch.recv(&t, &body)) return fail(r, "等待对方确认时连接中断");
    } else {
        if (!ch.recv(&t, &body) || !ch.send('D', done)) return fail(r, "等待对方确认时连接中断");
    }
    if (t != 'D') return fail(r, "对方的消息不对");
    if (body != "1" && ok) {
        ok = false;
        r.error = "对方没能写入";
    }
    if (body == "1") sent.confirmed();
    r.ok = ok;
    return r;
}

}  // namespace suzu::input::sync
