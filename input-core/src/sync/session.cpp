#include "sync/session.h"

#include <vector>

#include "util/json_lite.h"

namespace suzu::input::sync {

namespace {

struct Wants {
    bool userdb = false;
    bool cold = false;
    bool recent = false;
    bool mapping = false;
    bool host = false, config = false;
    int port = 0;
    std::string have;
    std::string hostname;
};

std::string encode_wants(const SessionPrefs & p) {
    return std::string("{\"userdb\":") + (p.userdb ? "true" : "false") + ",\"cold\":" + (p.cold ? "true" : "false") +
           ",\"recent\":" + (p.recent ? "true" : "false") + ",\"mapping\":" + (p.mapping ? "true" : "false") +
           ",\"host\":" + (p.host ? "true" : "false") +
           ",\"config\":" + (p.config ? "true" : "false") + ",\"port\":" + std::to_string(p.port) +
           ",\"have\":" + json::quote(p.have) +
           (p.hostname.empty() ? "" : ",\"hostname\":" + json::quote(p.hostname)) + "}";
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
        else if (e.first == "port" && e.second.kind == json::Value::Number && e.second.num > 0 && e.second.num <= 65535)
            w->port = static_cast<int>(e.second.num);
        else if (e.first == "hostname" && e.second.kind == json::Value::String) w->hostname = e.second.str;
        else if (e.first == "have" && e.second.kind == json::Value::String) w->have = e.second.str;
    }
    return true;
}

SessionResult fail(SessionResult r, const std::string & why) {
    r.ok = false;
    if (r.error.empty()) r.error = why;
    return r;
}

struct Incoming {
    bool userdb = false, same = false, config = false, cold = false, recent = false, mapping = false;
    std::string snapshot, config_json, cold_data, recent_data, mapping_data;
};

bool receive_all(SecureChannel & ch, Incoming * in) {
    while (true) {
        char t = 0;
        std::string body;
        if (!ch.recv(&t, &body)) return false;
        switch (t) {
            case 'E': return true;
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
            default: return false;
        }
    }
}

}  // namespace

std::string snapshot_hash(const std::string & snapshot) { return to_hex(blake2b(snapshot, 32)); }

SessionResult run_session(SecureChannel & ch, bool initiator, Host & host, const std::string & peer_id, const SessionPrefs & prefs) {
    SessionResult r;
    r.have = prefs.have;
    // 1. 交换意愿
    Wants theirs;
    std::string body;
    char t = 0;
    const std::string mine = encode_wants(prefs);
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
    const bool userdb = prefs.userdb && theirs.userdb;
    const bool cold = prefs.cold && theirs.cold;
    const bool recent = prefs.recent && theirs.recent;
    const bool mapping = prefs.mapping && theirs.mapping;
    r.peer_port = theirs.port;
    r.peer_hostname = theirs.hostname;
    // 配置只从主机流向连接方，开关在主机上。两端角色对不上（都是主机或都是连接方）时不同步配置
    const bool roles_ok = prefs.host != theirs.host;
    const bool send_config = roles_ok && prefs.host && prefs.config;
    const bool recv_config = roles_ok && theirs.host && theirs.config;
    if (!roles_ok) r.note = "两台设备的主机设置对不上，没有同步配置，请重新配对";

    // 2. 导出本机内容
    if (prefs.progress) prefs.progress("prepare");
    std::string snapshot, cold_out, recent_out, mapping_out, err;
    bool exported = false, cold_ok = false, recent_ok = false, mapping_ok = false;
    if (userdb) {
        exported = host.export_userdb(&snapshot, &err);
        if (!exported) r.error = "导出词典失败：" + err;
    }
    if (cold && r.error.empty()) {
        cold_ok = host.export_cold(&cold_out, &err);
        if (!cold_ok) r.error = "导出小黑屋失败：" + err;
    }
    if (recent && r.error.empty()) {
        recent_ok = host.export_recent(&recent_out, &err);
        if (!recent_ok) r.error = "导出最近用词失败：" + err;
    }
    if (mapping && r.error.empty()) {
        mapping_ok = host.export_mapping(&mapping_out, &err);
        if (!mapping_ok) r.error = "导出候选映射失败：" + err;
    }
    auto send_mine = [&]() -> bool {
        if (userdb && exported && !snapshot.empty()) {   // 空：本机还没有用户词典，只收不发
            if (!theirs.have.empty() && snapshot_hash(snapshot) == theirs.have) {
                if (!ch.send('u', "")) return false;
            } else {
                if (!ch.send('U', snapshot)) return false;
                r.userdb_sent = true;
            }
        }
        if (cold && cold_ok && !cold_out.empty()) {
            if (!ch.send('B', cold_out)) return false;
            r.cold_sent = true;
        }
        if (recent && recent_ok && !recent_out.empty()) {
            if (!ch.send('R', recent_out)) return false;
            r.recent_sent = true;
        }
        if (mapping_ok) {
            if (!ch.send('M', mapping_out)) return false;
            r.mapping_sent = true;
        }
        if (send_config) {
            if (!ch.send('C', host.export_config())) return false;
            r.config_sent = true;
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
    if (mapping_ok) {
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
    r.ok = ok;
    return r;
}

}  // namespace suzu::input::sync
