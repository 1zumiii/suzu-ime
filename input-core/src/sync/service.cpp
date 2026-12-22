#include "sync/service.h"

#include <chrono>
#include <cstdlib>
#include <vector>

#include "sync/userdb_sync.h"
#include "util/json_lite.h"

#if defined(__APPLE__)
#include <SystemConfiguration/SystemConfiguration.h>
#elif defined(_WIN32)
#include <windows.h>
#endif

namespace suzu::input::sync {

bool valid_local_hostname(const std::string & name) {
    // 只允许一个 DNS 标签，不能让对端指定任意域名或数字地址。
    if (name.size() < 7 || name.size() > 69 || name.compare(name.size() - 6, 6, ".local") != 0) return false;
    const auto end = name.size() - 6;
    if (name.front() == '-' || name[end - 1] == '-') return false;
    for (size_t i = 0; i < end; ++i) {
        char c = name[i];
        if (!(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') && !(c >= '0' && c <= '9') && c != '-') return false;
    }
    return true;
}

namespace {

std::string local_hostname() {
    char label[64]{};
#if defined(__APPLE__)
    auto name = SCDynamicStoreCopyLocalHostName(nullptr);
    if (!name) return {};
    bool ok = CFStringGetCString(name, label, sizeof label, kCFStringEncodingASCII);
    CFRelease(name);
    if (!ok) return {};
#elif defined(_WIN32)
    DWORD size = sizeof label;
    if (!GetComputerNameExA(ComputerNameDnsHostname, label, &size)) return {};
#else
    return {};
#endif
    std::string name_local = std::string(label) + ".local";
    return valid_local_hostname(name_local) ? name_local : std::string();
}

int64_t now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

std::string b(bool v) { return v ? "true" : "false"; }

constexpr char kNotReachable[] = "没有连上对方，请在对方设备上打开同步页";

bool parse_addr(const std::string & a, std::string * host, int * port) {
    const auto colon = a.rfind(':');
    if (colon == std::string::npos || colon + 1 >= a.size()) return false;
    std::string h = a.substr(0, colon);
    if (h.size() >= 2 && h.front() == '[' && h.back() == ']') h = h.substr(1, h.size() - 2);
    const int p = std::atoi(a.c_str() + colon + 1);
    if (h.empty() || p <= 0 || p > 65535) return false;
    *host = std::move(h);
    *port = p;
    return true;
}

}  // namespace

struct Service::Want {
    Mode mode = Mode::Sync;
    bool as_host = false;
    bool done = false;
    std::string err;   // 非空表示什么都没开始
};

struct Service::Link {
    bool central = false;
    std::shared_ptr<PacketStream> s;
    LinkClosed closed;
    std::string id, name, platform;   // 对方自报的，填好才进 links_
    std::shared_ptr<Want> want;       // 受 mu_ 保护
    std::atomic<bool> wanted{false};
    std::atomic<bool> busy{false};    // 正在办事
};

Service::Service(std::string user_dir, HelloInfo me, Host & host, Emit emit)
    : user_dir_(std::move(user_dir)), me_(std::move(me)), host_(host), emit_(std::move(emit)), store_(user_dir_) {
    have_id_ = store_.identity(&id_);
}

Service::~Service() {
    stop();
    wipe(id_.secret.data(), id_.secret.size());
}

std::string Service::identity_json() {
    return "{\"id\":" + json::quote(have_id_ ? device_id_of(id_.pub) : "") + ",\"name\":" + json::quote(me_.name) +
           ",\"platform\":" + json::quote(me_.platform) + ",\"port\":" + std::to_string(running_ ? listener_.port() : 0) + "}";
}

std::string Service::peers_json() {
    std::string o = "[";
    bool first = true;
    for (const Peer & p : store_.peers()) {
        if (!first) o += ",";
        first = false;
        o += "{\"id\":" + json::quote(p.id) + ",\"name\":" + json::quote(p.name) + ",\"platform\":" + json::quote(p.platform) +
             ",\"userdb\":" + b(p.userdb) + ",\"cold\":" + b(p.cold) + ",\"recent\":" + b(p.recent) +
             ",\"mapping\":" + b(p.mapping) +
             ",\"role\":" + json::quote(p.host ? "host" : "client") + ",\"config\":" + b(p.config) +
             ",\"paired_ms\":" + std::to_string(p.paired_ms) + ",\"last_ms\":" + std::to_string(p.last_ms) +
             ",\"last_ok\":" + b(p.last_ok) + ",\"last_error\":" + json::quote(p.last_error) + ",\"addr\":" + json::quote(p.addr) + "}";
    }
    return o + "]";
}

bool Service::start(int port, int * out_port, std::string * err) {
    if (!have_id_) {
        if (err) *err = "无法生成本机密钥";
        return false;
    }
    if (running_) {
        if (out_port) *out_port = listener_.port();
        return true;
    }
    // 优先用给定端口（固定端口，对方换不了地址时也大概率连得上）；被占用就让系统挑一个
    if (!listener_.listen(port, err) && (port == 0 || !listener_.listen(0, err))) return false;
    {
        std::lock_guard<std::mutex> lk(mu_);
        stopping_ = false;
    }
    running_ = true;
    accept_thread_ = std::thread([this] { accept_loop(); });
    if (out_port) *out_port = listener_.port();
    return true;
}

void Service::stop() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        stopping_ = true;
        for (auto & d : decisions_)
            if (d.second == 0) d.second = -1;
        for (auto & l : links_) l->s->close(LinkClose::Cancelled);
    }
    cv_.notify_all();
    running_ = false;
    if (accept_thread_.joinable()) accept_thread_.join();
    listener_.close();
    std::unique_lock<std::mutex> lk(mu_);
    workers_cv_.wait(lk, [this] { return workers_ == 0; });
}

void Service::spawn(std::function<void()> fn) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        workers_++;
    }
    std::thread([this, fn = std::move(fn)] {
        fn();
        std::lock_guard<std::mutex> lk(mu_);
        workers_--;
        workers_cv_.notify_all();
    }).detach();
}

void Service::accept_loop() {
    while (running_) {
        auto s = listener_.accept(200);
        if (!s) continue;
        auto * raw = s.release();
        spawn([this, raw] {
            std::unique_ptr<TcpStream> s(raw);
            handle(*s, false, Mode::Sync, std::string(), false);
        });
    }
}

bool Service::pair(const std::string & host, int port, bool as_host, std::string * err) {
    if (!have_id_) {
        if (err) *err = "无法生成本机密钥";
        return false;
    }
    spawn([this, host, port, as_host] {
        std::string e;
        auto s = tcp_connect(host, port, 5000, &e);
        if (!s) {
            emit_("pair_failed", "{\"peer\":\"\",\"error\":" + json::quote(e) + "}");
            return;
        }
        handle(*s, true, Mode::Pair, std::string(), as_host);
    });
    return true;
}

bool Service::pair_linked(const std::string & peer_id, bool as_host, std::string * err) {
    if (!linked(peer_id)) {
        if (err) *err = kNotReachable;
        return false;
    }
    spawn([this, peer_id, as_host] {
        std::string e = kNotReachable;
        if (!via_link(peer_id, Mode::Pair, as_host, &e))
            emit_("pair_failed", "{\"peer\":" + json::quote(peer_id) + ",\"error\":" + json::quote(e) + "}");
    });
    return true;
}

bool Service::sync_now(const std::string & peer_id, const std::string & host_in, int port_in, std::string * err) {
    auto known = have_id_ ? store_.find(peer_id) : std::nullopt;
    if (!known) {
        if (err) *err = "没有配对这台设备";
        return false;
    }
    std::vector<std::pair<std::string, int>> targets;
    if (!host_in.empty() && port_in > 0 && port_in <= 65535) targets.emplace_back(host_in, port_in);
    std::string host;
    int port = 0;
    if (parse_addr(known->addr, &host, &port)) {
        if (host != host_in || port != port_in) targets.emplace_back(host, port);
        if (valid_local_hostname(known->hostname) && known->hostname != host &&
            (known->hostname != host_in || port != port_in)) targets.emplace_back(known->hostname, port);
    }
    if (targets.empty() && !linked(peer_id)) {
        if (err) *err = kNotReachable;
        return false;
    }
    spawn([this, peer_id, targets] {
        std::string e = kNotReachable;
        if (via_link(peer_id, Mode::Sync, false, &e)) return;
        for (const auto & target : targets) {
            // 主机名逐个地址试：连上后握手失败（被代理接走、连到本机自己的虚拟网卡）也换下一个地址
            for (const auto & addr : resolve_addresses(target.first, target.second, &e)) {
                auto s = tcp_connect(addr, target.second, 5000, &e);
                if (!s) continue;
                // 旧 IP 可能已分配给别的设备。只在握手和身份校验阶段回退，绝不重放已开始的同步。
                e.clear();
                handle(*s, true, Mode::Sync, peer_id, false, &e);
                if (e.empty()) return;
            }
        }
        // 试局域网的这段时间里蓝牙可能刚接上
        if (via_link(peer_id, Mode::Sync, false, &e)) return;
        store_.update(peer_id, [&](Peer & p) {
            p.last_ms = now_ms();
            p.last_ok = false;
            p.last_error = e;
            return true;
        });
        emit_("synced", "{\"peer\":" + json::quote(peer_id) + ",\"ok\":false,\"error\":" + json::quote(e) + "}");
    });
    return true;
}

bool Service::handle(Stream & s, bool initiator, Mode mode, const std::string & expect_peer, bool as_host,
                     std::string * connect_error, bool * did_sync) {
    s.set_timeout(15000);
    Handshake h = initiator ? handshake_initiator(s, id_, me_, mode) : handshake_responder(s, id_, me_);
    if (!h.ok) {
        if (connect_error)
            *connect_error = h.error.empty() ? "握手失败" : h.error;
        else if (h.mode == Mode::Pair || mode == Mode::Pair)
            emit_("pair_failed", "{\"peer\":" + json::quote(h.peer_id) + ",\"error\":" + json::quote(h.error) + "}");
        return false;
    }
    if (connect_error) {
        // 主动同步：对方必须正是信任列表里的那台（比完整公钥，不只比由公钥哈希出的 id）
        auto known = store_.find(expect_peer);
        if (h.peer_id != expect_peer || !known || known->pub != h.peer_pub) {
            *connect_error = "对方不是这台已配对的设备";
            return false;
        }
    }
    if (h.mode == Mode::Pair) {
        s.set_timeout(kConfirmMs + 10000);
        const bool ok = run_pair(h, initiator, as_host, s.peer_host());
        s.finish(1000);
        return ok;
    }
    if (h.mode == Mode::Unpair) {
        // 对方在线解除配对：核对长期公钥确实在信任列表里才清除，防局域网伪造
        auto known = store_.find(h.peer_id);
        if (known && known->pub == h.peer_pub) {
            store_.remove(h.peer_id);
            remove_peer_snapshot(user_dir_, h.peer_id);
            emit_("unpaired", "{\"peer\":" + json::quote(h.peer_id) + ",\"name\":" + json::quote(known->name) + "}");
        }
        s.finish(1000);
        return true;
    }
    // 同步只接受已配对的设备：设备 id 由公钥决定，不在信任列表里就明确回报 'X'（对方已解除配对）后断开。
    // 先读掉对方的意愿帧再回 'X'，并体面地断开：直接关闭还有没读完数据的连接，Windows 会发 RST，对方收不到 'X'
    auto known = store_.find(h.peer_id);
    if (!known || known->pub != h.peer_pub) {
        char t = 0;
        std::string body;
        if (!initiator) h.channel->recv(&t, &body);
        h.channel->send('X', "对方已解除配对");
        s.finish(2000);
        return false;
    }
    h.channel->set_recv_limit(kMaxFrame);   // 已配对设备：放开到词典快照的大小
    s.set_timeout(60000);
    const bool ok = run_sync(h, initiator, s.peer_host());
    s.finish(2000);
    if (did_sync) *did_sync = ok;
    return ok;
}

bool Service::wait_decision(const std::string & peer_id) {
    std::unique_lock<std::mutex> lk(mu_);
    cv_.wait_for(lk, std::chrono::milliseconds(kConfirmMs), [&] { return decisions_[peer_id] != 0 || stopping_; });
    const bool ok = decisions_[peer_id] == 1 && !stopping_;
    decisions_.erase(peer_id);
    return ok;
}

bool Service::confirm(const std::string & peer_id, bool accept) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = decisions_.find(peer_id);
    if (it == decisions_.end() || it->second != 0) return false;
    it->second = accept ? 1 : -1;
    cv_.notify_all();
    return true;
}

bool Service::run_pair(Handshake & h, bool initiator, bool as_host, const std::string & peer_host) {
    // 角色由发起方定：发起方先告诉对方自己是主机还是连接方，应答方取相反的角色
    bool me_host = as_host;
    if (initiator) {
        if (!h.channel->send('R', as_host ? "host" : "client")) {
            emit_("pair_failed", "{\"peer\":" + json::quote(h.peer_id) + ",\"error\":\"连接中断\"}");
            return false;
        }
    } else {
        char rt = 0;
        std::string role;
        if (!h.channel->recv(&rt, &role) || rt != 'R' || (role != "host" && role != "client")) {
            emit_("pair_failed", "{\"peer\":" + json::quote(h.peer_id) + ",\"error\":\"对方的消息不对\"}");
            return false;
        }
        me_host = role == "client";
    }
    {
        // 先登记再发事件：前端在事件回调里立刻确认也能收到
        std::lock_guard<std::mutex> lk(mu_);
        decisions_[h.peer_id] = 0;
    }
    emit_("pair_code", "{\"peer\":" + json::quote(h.peer_id) + ",\"name\":" + json::quote(h.peer.name) + ",\"platform\":" +
                           json::quote(h.peer.platform) + ",\"code\":" + json::quote(h.code) + ",\"incoming\":" + b(!initiator) +
                           ",\"role\":" + json::quote(me_host ? "host" : "client") + "}");
    const bool mine = wait_decision(h.peer_id);
    const std::string d = mine ? "1" : "0";
    char t = 0;
    std::string theirs;
    bool io;
    if (initiator) io = h.channel->send('P', d) && h.channel->recv(&t, &theirs);
    else io = h.channel->recv(&t, &theirs) && h.channel->send('P', d);
    if (!io || t != 'P' || theirs != "1" || !mine) {
        const char * why = !mine ? "本机未确认" : (!io ? "连接中断" : "对方未确认");
        emit_("pair_failed", "{\"peer\":" + json::quote(h.peer_id) + ",\"error\":" + json::quote(why) + "}");
        return false;
    }
    // 配对成功后交换监听端口，记住对方地址，后续不打开发现开关也能直接点“立即同步”
    const std::string my_port = std::to_string(running_ ? listener_.port() : 0);
    std::string their_port_s;
    char pt = 0;
    const bool port_ok = initiator ? (h.channel->send('A', my_port) && h.channel->recv(&pt, &their_port_s))
                                   : (h.channel->recv(&pt, &their_port_s) && h.channel->send('A', my_port));
    const int their_port = (port_ok && pt == 'A') ? std::atoi(their_port_s.c_str()) : 0;

    Peer p;
    const auto old = store_.find_any(h.peer_id);
    if (old) p = *old;   // 重新配对保留历史同步状态（last_ms/last_ok/have）和偏好
    p.id = h.peer_id;
    p.paired = true;
    p.host = me_host;
    if (!old || !old->host) p.config = true;
    p.pub = h.peer_pub;
    p.name = h.peer.name;
    p.platform = h.peer.platform;
    p.paired_ms = now_ms();
    if (!peer_host.empty() && their_port > 0) {
        const bool v6 = peer_host.find(':') != std::string::npos;
        p.addr = (v6 ? "[" + peer_host + "]" : peer_host) + ":" + std::to_string(their_port);
    }
    if (!store_.put(p)) {
        emit_("pair_failed", "{\"peer\":" + json::quote(h.peer_id) + ",\"error\":\"写不进信任列表\"}");
        return false;
    }
    emit_("paired", "{\"peer\":" + json::quote(p.id) + ",\"name\":" + json::quote(p.name) + ",\"platform\":" + json::quote(p.platform) + "}");
    return port_ok;
}

bool Service::run_sync(Handshake & h, bool initiator, const std::string & peer_host) {
    // 同一时间一次会话。拿不到锁时不排队等：两台设备同时点“立即同步”时双方各占着自己的锁等对方，会一直卡到超时。
    // 回 'Z'（正忙）让发起方马上收到结果；发起方先发、应答方先收，所以应答方先读掉对方的意愿帧再回
    std::unique_lock<std::mutex> lk(session_mu_, std::try_to_lock);
    if (!lk.owns_lock()) {
        char t = 0;
        std::string body;
        if (!initiator) h.channel->recv(&t, &body);
        h.channel->send('Z', "对方正在和别的设备同步，请稍后再试");
        if (initiator)
            emit_("synced", "{\"peer\":" + json::quote(h.peer_id) + ",\"ok\":false,\"error\":\"正在和别的设备同步，请稍后再试\"}");
        return false;
    }
    auto p = store_.find(h.peer_id);
    if (!p) return false;
    SessionPrefs prefs;
    prefs.userdb = p->userdb;
    prefs.cold = p->cold;
    prefs.recent = p->recent;
    prefs.mapping = p->mapping;
    prefs.host = p->host;
    prefs.config = p->config;
    prefs.have = p->have;
    prefs.sent_dir = sent_snapshot_dir(user_dir_);
    prefs.port = running_ ? listener_.port() : 0;
    if (me_.platform != "android") prefs.hostname = local_hostname();
    prefs.progress = [&](const char * stage) {
        emit_("sync_progress", "{\"peer\":" + json::quote(h.peer_id) + ",\"stage\":" + json::quote(stage) + "}");
    };
    SessionResult r = run_session(*h.channel, initiator, host_, h.peer_id, prefs);
    if (r.bad_base) remove_peer_snapshot(user_dir_, h.peer_id);   // 下次收整份
    if (r.busy && !initiator) return false;   // 对方发起后又说自己正忙：本机没要求同步，不记录、不提示
    if (r.unpaired) {
        // 对方已解除配对：本机同步清除配对（保留历史同步记录和偏好）
        store_.remove(h.peer_id);
        remove_peer_snapshot(user_dir_, h.peer_id);
    } else {
        // 在锁内改：这期间用户解除配对或改了开关，不能用会话开始时的旧副本写回（公钥也要还是本次握手的那把）
        store_.update(h.peer_id, [&](Peer & cur) {
            cur.last_ms = now_ms();
            cur.last_ok = r.ok;
            cur.last_error = r.error;
            cur.have = r.have;
            if (valid_local_hostname(r.peer_hostname)) cur.hostname = r.peer_hostname;
            if (!peer_host.empty() && r.peer_port > 0) {
                const bool v6 = peer_host.find(':') != std::string::npos;
                cur.addr = (v6 ? "[" + peer_host + "]" : peer_host) + ":" + std::to_string(r.peer_port);
            }
            // 对方改了名称（系统设备名变了）时跟着更新
            if (!h.peer.name.empty()) cur.name = h.peer.name;
            return true;
        }, &h.peer_pub);
    }
    emit_("synced", "{\"peer\":" + json::quote(h.peer_id) + ",\"ok\":" + b(r.ok) + ",\"error\":" + json::quote(r.error) + ",\"note\":" + json::quote(r.note) +
                        ",\"unpaired\":" + b(r.unpaired) +
                        ",\"userdb_sent\":" + b(r.userdb_sent) + ",\"userdb_received\":" + b(r.userdb_received) +
                        ",\"cold_sent\":" + b(r.cold_sent) + ",\"cold_received\":" + b(r.cold_received) +
                        ",\"recent_sent\":" + b(r.recent_sent) + ",\"recent_received\":" + b(r.recent_received) +
                        ",\"mapping_sent\":" + b(r.mapping_sent) + ",\"mapping_received\":" + b(r.mapping_received) +
                        ",\"config_sent\":" + b(r.config_sent) + ",\"config_received\":" + b(r.config_received) +
                        ",\"config_applied\":" + json::quote(r.config_applied) + "}");
    return r.ok;
}

bool Service::set_peer(const std::string & peer_id, const std::string & prefs_json, std::string * err) {
    std::vector<std::pair<std::string, json::Value>> kv;
    std::string perr;
    if (!json::parse_flat_object(prefs_json, &kv, &perr)) {
        if (err) *err = "格式不对";
        return false;
    }
    std::string why = "没有配对这台设备";
    const bool ok = store_.update(peer_id, [&](Peer & p) {
        for (auto & e : kv) {
            if (e.first == "userdb" && e.second.kind == json::Value::Bool) p.userdb = e.second.b;
            else if (e.first == "cold" && e.second.kind == json::Value::Bool) p.cold = e.second.b;
            else if (e.first == "recent" && e.second.kind == json::Value::Bool) p.recent = e.second.b;
            else if (e.first == "mapping" && e.second.kind == json::Value::Bool) p.mapping = e.second.b;
            else if (e.first == "config" && e.second.kind == json::Value::Bool) {
                if (!p.host) {
                    why = "同步配置由主机决定";
                    return false;
                }
                p.config = e.second.b;
            }
        }
        why = "写不进信任列表";
        return true;
    });
    if (!ok && err) *err = why;
    return ok;
}

bool Service::forget(const std::string & peer_id) {
    auto old = have_id_ ? store_.find(peer_id) : std::nullopt;
    const bool ok = store_.remove(peer_id);
    if (ok && old) remove_peer_snapshot(user_dir_, peer_id);
    if (ok && old && linked(peer_id)) {
        spawn([this, peer_id] {
            std::string e;
            via_link(peer_id, Mode::Unpair, false, &e);
        });
    } else if (ok && old) {
        std::string host;
        int port = 0;
        if (parse_addr(old->addr, &host, &port)) {
            // 若对方在线，顺手发一条带公钥认证的解除配对通知；离线时忽略，等对方下次同步时由 'X' 帧收尾
            spawn([this, host, port] {
                std::string e;
                auto s = tcp_connect(host, port, 2500, &e);
                if (!s) return;
                s->set_timeout(5000);
                handshake_initiator(*s, id_, me_, Mode::Unpair);
                s->finish(1000);
            });
        }
    }
    return ok;
}

// ---------------------------------------------------------------- 蓝牙连接

std::shared_ptr<PacketStream> Service::open_link(bool central, size_t max_packet, PacketStream::Send send, LinkClosed closed) {
    if (!have_id_) return nullptr;
    auto l = std::make_shared<Link>();
    l->central = central;
    l->closed = std::move(closed);
    l->s = std::make_shared<PacketStream>(max_packet, std::move(send));
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (stopping_) return nullptr;
        links_.push_back(l);   // 先登记，stop 才关得掉；id 为空，还不能用
    }
    auto s = l->s;
    spawn([this, l] {
        link_loop(*l);
        LinkClose why = LinkClose::Normal;
        l->s->close(LinkClose::Normal);
        l->s->join(1000);
        l->s->closed(&why);
        bool up;
        {
            std::lock_guard<std::mutex> lk(mu_);
            up = !l->id.empty();
            // 同一台设备换了新连接时，旧的断开不算这台设备断开
            for (auto it = links_.begin(); it != links_.end();) {
                if (it->get() == l.get()) it = links_.erase(it);
                else {
                    if ((*it)->id == l->id) up = false;
                    ++it;
                }
            }
        }
        link_done(*l, "连接中断");
        if (up) emit_("link", "{\"peer\":" + json::quote(l->id) + ",\"up\":false}");
        if (l->closed) l->closed(why);
    });
    return s;
}

void Service::link_loop(Link & l) {
    if (!link_intro(l)) return;
    emit_("link", "{\"peer\":" + json::quote(l.id) + ",\"name\":" + json::quote(l.name) + ",\"platform\":" + json::quote(l.platform) +
                      ",\"up\":true}");
    while (!l.s->closed())
        if (!link_serve(l)) return;
}

bool Service::link_intro(Link & l) {
    const std::string mine = device_id_of(id_.pub);
    l.s->set_timeout(15000);
    std::string theirs;
    if (!write_frame(*l.s, "{\"v\":1,\"id\":" + json::quote(mine) + ",\"name\":" + json::quote(me_.name.substr(0, 1024)) +
                               ",\"platform\":" + json::quote(me_.platform) + "}") ||
        !read_frame(*l.s, &theirs, 8192))
        return false;
    std::vector<std::pair<std::string, json::Value>> kv;
    std::string err, id;
    if (!json::parse_flat_object(theirs, &kv, &err)) return false;
    for (auto & e : kv) {
        if (e.second.kind != json::Value::String) continue;
        if (e.first == "id") id = e.second.str;
        else if (e.first == "name") l.name = e.second.str;
        else if (e.first == "platform") l.platform = e.second.str;
    }
    if (id.empty() || id == mine) return false;
    std::lock_guard<std::mutex> lk(mu_);
    if (stopping_) return false;
    const auto central_id = [&](const Link & x) { return x.central ? mine : id; };
    for (auto & other : links_) {
        if (other->id != id) continue;
        // 中心是同一台：由中心决定留哪条，外设两条都先留着。各自判断的话，两端对“正在办事”的看法可能差一瞬，把两条都关了
        const bool same = other->central == l.central;
        if (same && !l.central) continue;
        if (same ? other->busy || other->wanted : central_id(*other) < central_id(l)) {
            l.s->close(LinkClose::Duplicate);
            return false;
        }
        other->s->close(LinkClose::Duplicate);
    }
    l.id = id;
    return true;
}

bool Service::link_serve(Link & l) {
    PacketStream & s = *l.s;
    const auto say = [&](char c) { return write_frame(s, std::string(1, c)); };
    const auto respond = [&](bool * did_sync) {
        return handle(s, false, Mode::Sync, std::string(), false, nullptr, did_sync);
    };
    const bool readable = s.wait_readable([&] { return l.wanted.load(); });
    if (s.closed() && !readable) return false;
    l.busy = true;
    struct Idle {
        std::atomic<bool> & b;
        ~Idle() { b = false; }
    } idle{l.busy};
    s.set_timeout(15000);
    std::string f;
    if (readable) {
        if (!read_frame(s, &f, 64)) return false;
        if (f == "G" && !l.central) return say('K') && respond(nullptr);
        if (f == "Q" && l.central) return say('A') && respond(nullptr);
        return false;
    }
    if (l.central) {
        if (!say('G')) return false;
        do {
            if (!read_frame(s, &f, 64)) return false;
        } while (f == "Q");
        if (f != "K") return false;
    } else {
        if (!say('Q') || !read_frame(s, &f, 64)) return false;
        if (f == "G") {
            // 对方先开口了：办完它的，本机要的如果也是同步，就不用再来一次
            bool did_sync = false;
            const bool ok = say('K') && respond(&did_sync);
            std::unique_lock<std::mutex> lk(mu_);
            const bool same = did_sync && l.want && l.want->mode == Mode::Sync;
            lk.unlock();
            if (same) link_done(l, "");
            return ok;
        }
        if (f != "A") return false;
    }
    std::shared_ptr<Want> w;
    {
        std::lock_guard<std::mutex> lk(mu_);
        w = l.want;
    }
    if (!w) return false;
    bool ok;
    std::string err;
    if (w->mode == Mode::Unpair) ok = handshake_initiator(s, id_, me_, Mode::Unpair).ok;
    else if (w->mode == Mode::Pair) ok = handle(s, true, Mode::Pair, std::string(), w->as_host);
    else ok = handle(s, true, Mode::Sync, l.id, false, &err);
    link_done(l, err);
    return ok && err.empty();
}

void Service::link_done(Link & l, const std::string & err) {
    std::lock_guard<std::mutex> lk(mu_);
    if (l.want) {
        l.want->done = true;
        l.want->err = err;
    }
    l.want.reset();
    l.wanted = false;
    cv_.notify_all();
}

bool Service::linked(const std::string & peer_id) {
    std::lock_guard<std::mutex> lk(mu_);
    for (auto & l : links_)
        if (!peer_id.empty() && l->id == peer_id && !l->s->closed()) return true;
    return false;
}

bool Service::via_link(const std::string & peer_id, Mode mode, bool as_host, std::string * err) {
    std::unique_lock<std::mutex> lk(mu_);
    for (auto it = links_.rbegin(); it != links_.rend(); ++it) {   // 有两条时用新的
        const auto l = *it;
        if (peer_id.empty() || l->id != peer_id || l->s->closed()) continue;
        if (l->want) {
            *err = "正在和这台设备同步，请稍后再试";
            return false;
        }
        auto w = std::make_shared<Want>();
        w->mode = mode;
        w->as_host = as_host;
        l->want = w;
        l->wanted = true;
        l->s->poke();
        cv_.wait(lk, [&] { return w->done; });
        if (!w->err.empty()) *err = w->err;
        return w->err.empty();
    }
    return false;
}

}  // namespace suzu::input::sync
