#include "sync/service.h"

#include <chrono>
#include <vector>

#include "sync/userdb_sync.h"
#include "util/json_lite.h"

namespace suzu::input::sync {

namespace {

int64_t now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

std::string b(bool v) { return v ? "true" : "false"; }

constexpr char kNotReachable[] = "没有连上对方，请确认对方是 3.0 或更高版本，并打开了同步页面";

}  // namespace

struct Service::Want {
    Mode mode = Mode::Sync;
    bool as_host = false;
    bool offer = false;    // 只传 offers_ 里的那份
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
    std::atomic<bool> retire{false};  // 有了更该留的连接：手头的事办完就关
};

Service::Service(std::string user_dir, HelloInfo me, Host & host, Emit emit, std::shared_ptr<SessionGate> gate)
    : user_dir_(std::move(user_dir)), me_(std::move(me)), host_(host), emit_(std::move(emit)), store_(user_dir_),
      gate_(gate ? std::move(gate) : std::make_shared<SessionGate>()) {
    have_id_ = store_.identity(&id_);
}

Service::~Service() {
    stop();
    wipe(id_.secret.data(), id_.secret.size());
}

std::string Service::identity_json() {
    return "{\"id\":" + json::quote(have_id_ ? device_id_of(id_.pub) : "") + ",\"name\":" + json::quote(me_.name) +
           ",\"platform\":" + json::quote(me_.platform) + "}";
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
             ",\"last_ok\":" + b(p.last_ok) + ",\"last_error\":" + json::quote(p.last_error) + "}";
    }
    return o + "]";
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

bool Service::sync_now(const std::string & peer_id, std::string * err) {
    if (!have_id_ || !store_.find(peer_id)) {
        if (err) *err = "没有配对这台设备";
        return false;
    }
    if (!linked(peer_id)) {
        if (err) *err = kNotReachable;
        return false;
    }
    spawn([this, peer_id] {
        std::string e = kNotReachable;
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

bool Service::send_offer(const std::string & peer_id, const std::string & text, std::string * err) {
    if (text.empty() || text.size() > kMaxOffer || !have_id_ || !store_.find(peer_id)) {
        if (err) *err = "没有配对这台设备";
        return false;
    }
    if (!linked(peer_id)) {
        if (err) *err = kNotReachable;
        return false;
    }
    uint64_t seq = 0;
    {
        std::lock_guard<std::mutex> lk(mu_);
        seq = ++offer_seq_;
        offers_[peer_id] = {seq, text};
    }
    spawn([this, peer_id, seq] {
        std::string e = kNotReachable;
        via_link(peer_id, Mode::Sync, false, &e, seq);
        if (!take_offer(peer_id, seq).empty()) offered(peer_id, e);   // 没轮到发就结束了
    });
    return true;
}

std::string Service::take_offer(const std::string & peer_id, uint64_t seq) {
    std::lock_guard<std::mutex> lk(mu_);
    const auto it = offers_.find(peer_id);
    if (it == offers_.end() || (seq && it->second.first != seq)) return {};
    std::string text = std::move(it->second.second);
    offers_.erase(it);
    return text;
}

void Service::offered(const std::string & peer_id, const std::string & err) {
    emit_("offered", "{\"peer\":" + json::quote(peer_id) + ",\"ok\":" + b(err.empty()) + ",\"error\":" + json::quote(err) + "}");
}

bool Service::handle(Stream & s, bool initiator, Mode mode, const std::string & expect_peer, bool as_host,
                     std::string * connect_error, bool * did_sync, bool offer_only) {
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
        return run_pair(h, initiator, as_host);
    }
    if (h.mode == Mode::Unpair) {
        // 对方在线解除配对：核对长期公钥确实在信任列表里才清除，防伪造
        auto known = store_.find(h.peer_id);
        if (known && known->pub == h.peer_pub) {
            store_.remove(h.peer_id);
            remove_peer_snapshot(user_dir_, h.peer_id);
            emit_("unpaired", "{\"peer\":" + json::quote(h.peer_id) + ",\"name\":" + json::quote(known->name) + "}");
        }
        return true;
    }
    // 同步只接受已配对的设备：设备 id 由公钥决定，不在信任列表里就明确回报 'X'（对方已解除配对）后断开。
    // 对方先发意愿帧再收，先读掉它
    auto known = store_.find(h.peer_id);
    if (!known || known->pub != h.peer_pub) {
        char t = 0;
        std::string body;
        if (!initiator) h.channel->recv(&t, &body);
        h.channel->send('X', "对方已解除配对");
        return false;
    }
    h.channel->set_recv_limit(kMaxFrame);   // 已配对设备：放开到词典快照的大小
    s.set_timeout(60000);
    return run_sync(h, initiator, offer_only, did_sync);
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

bool Service::run_pair(Handshake & h, bool initiator, bool as_host) {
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
    // 这一步原来交换局域网端口。已装的 Mac 与安卓开发包还在等这一帧，等它们更新后删掉
    char pt = 0;
    std::string unused;
    const bool in_step = initiator ? h.channel->send('A', "0") && h.channel->recv(&pt, &unused)
                                   : h.channel->recv(&pt, &unused) && h.channel->send('A', "0");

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
    if (!store_.put(p)) {
        emit_("pair_failed", "{\"peer\":" + json::quote(h.peer_id) + ",\"error\":\"写不进信任列表\"}");
        return false;
    }
    emit_("paired", "{\"peer\":" + json::quote(p.id) + ",\"name\":" + json::quote(p.name) + ",\"platform\":" + json::quote(p.platform) + "}");
    return in_step;
}

bool Service::run_sync(Handshake & h, bool initiator, bool offer_only, bool * did_sync) {
    SessionPrefs prefs;
    prefs.offer = take_offer(h.peer_id);   // 不管这次是谁发起的，有等着发的就一起带上
    prefs.offer_only = offer_only;
    prefs.accept_offers = accept_offers_;
    // 同一时间一次会话。拿不到锁时不排队等：两台设备同时点“立即同步”时双方各占着自己的锁等对方，会一直卡到超时。
    // 回 'Z'（正忙）让发起方马上收到结果；发起方先发、应答方先收，所以应答方先读掉对方的意愿帧再回
    const auto pass = gate_->try_enter();
    if (!pass) {
        char t = 0;
        std::string body;
        if (!initiator) h.channel->recv(&t, &body);
        h.channel->send('Z', "对方正在和别的设备同步，请稍后再试");
        if (!prefs.offer.empty()) offered(h.peer_id, "正在同步，请稍后再试");
        if (initiator && !offer_only)
            emit_("synced", "{\"peer\":" + json::quote(h.peer_id) + ",\"ok\":false,\"error\":\"正在和别的设备同步，请稍后再试\"}");
        return false;
    }
    auto p = store_.find(h.peer_id);
    if (!p) {
        if (!prefs.offer.empty()) offered(h.peer_id, "没有配对这台设备");
        return false;
    }
    prefs.userdb = p->userdb;
    prefs.cold = p->cold;
    prefs.recent = p->recent;
    prefs.mapping = p->mapping;
    prefs.host = p->host;
    prefs.config = p->config;
    prefs.have = p->have;
    prefs.sent_dir = sent_snapshot_dir(user_dir_);
    prefs.progress = [&](const char * stage) {
        emit_("sync_progress", "{\"peer\":" + json::quote(h.peer_id) + ",\"stage\":" + json::quote(stage) + "}");
    };
    SessionResult r = run_session(*h.channel, initiator, host_, h.peer_id, prefs);
    if (!prefs.offer.empty())
        offered(h.peer_id, r.offer_unsupported ? "对方的 Suzu 需要更新" : r.offer_sent && (r.ok || !r.offer_only) ? "" : r.error.empty() ? "连接中断" : r.error);
    if (!r.offer.empty())
        emit_("offer", "{\"peer\":" + json::quote(h.peer_id) + ",\"name\":" + json::quote(h.peer.name.empty() ? p->name : h.peer.name) +
                           ",\"text\":" + json::quote(r.offer) + "}");
    if (r.offer_only && !r.unpaired) return r.ok;   // 没有同步内容，不更新记录
    if (did_sync) *did_sync = r.ok;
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
    }   // 没接上时，对方下次同步会收到 'X'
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
        if (same) {
            other->s->close(LinkClose::Duplicate);
        } else {   // 留哪条两端结论一样，但旧的可能正在传，空闲了再关
            other->retire = true;
            other->s->poke();
        }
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
    const bool readable = s.wait_readable([&] { return l.wanted.load() || l.retire.load(); });
    if (s.closed() && !readable) return false;
    if (!readable && !l.wanted) {
        s.close(LinkClose::Duplicate);
        return false;
    }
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
            const bool same = l.want && l.want->mode == Mode::Sync && (l.want->offer ? !offers_.count(l.id) : did_sync);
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
    else ok = handle(s, true, Mode::Sync, l.id, false, &err, nullptr, w->offer);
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

bool Service::via_link(const std::string & peer_id, Mode mode, bool as_host, std::string * err, uint64_t offer) {
    std::unique_lock<std::mutex> lk(mu_);
    // 结果先报出去，连接稍后才放开。这时又点了一次，等它一下
    if (mode == Mode::Sync)
        cv_.wait_for(lk, std::chrono::seconds(2), [&] {
            for (auto it = links_.rbegin(); it != links_.rend(); ++it)
                if ((*it)->id == peer_id && !(*it)->s->closed()) return !(*it)->want;
            return true;
        });
    if (offer) {
        const auto it = offers_.find(peer_id);
        if (it == offers_.end() || it->second.first != offer) return true;   // 已经随别的会话发走了
    }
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
        w->offer = offer != 0;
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
