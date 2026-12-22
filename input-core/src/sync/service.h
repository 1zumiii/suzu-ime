// 设备同步服务（ime-201）：监听连接、配对、同步，结果用事件告诉前端。
//
// 事件（name, 一层 JSON）：
//   pair_code    {"peer","name","platform","code","incoming","role"}  请用户核对两端的 6 位短码，随后调用 confirm；
//                role 为本机在这次配对里的角色（host 主机 / client 连接方），由发起方选
//   paired       {"peer","name","platform"}                      两端都确认，已加入信任列表（不自动同步，等用户确认同步项后手动或定时触发）
//   pair_failed  {"peer","error"}                                 取消、超时、短码被拒或连接中断，没有传任何数据
//   sync_progress {"peer","stage"}  prepare / transfer / merge / wait
//   synced       {"peer","ok","error","note","userdb_sent","userdb_received","config_sent","config_received","config_applied"}
//                config_applied 是写入的配置项（JSON 数组，字符串形式），非空时前端按需重新部署
//
//   link         {"peer","name","platform","up"}                 蓝牙接上或断开了一台设备（不一定已配对）
//
// 局域网：发现附近设备由各端用系统的 DNS-SD 做，服务只管给出的地址与端口。
// 蓝牙：各端负责扫描、广播、连接，每接上一台就 open_link，之后只收发包（packet_stream.h）。同步优先走蓝牙。
// 同一时间只跑一次会话。
//
// 蓝牙连接上的约定（字节流里都是明文帧，见 write_frame）：
//   1. 双方各发一帧 {"v":1,"id","name","platform"}。身份此时还没有验证，只用来显示和找到对应的连接
//   2. 空闲，直到有一方要配对、同步或解除配对。谁发起由中心裁定，避免两边同时开口：
//        中心发起：中心发 'G'，外设回 'K'，中心开始握手（channel.h）
//        外设发起：外设发 'Q'，中心回 'A'，外设开始握手。中心已发出 'G' 时忽略对方的 'Q'，外设办完后再问一次
//   3. 办成后回到 2，否则关闭，由中心重新连接
//   两台设备之间出现两条连接时，留下中心的设备 id 较小的那条；中心是同一台时由中心决定，
//   留新的，除非旧的正在办事
#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "sync/channel.h"
#include "sync/packet_stream.h"
#include "sync/session.h"
#include "sync/store.h"

namespace suzu::input::sync {

bool valid_local_hostname(const std::string & name);

class Service {
public:
    using Emit = std::function<void(const std::string & event, const std::string & json)>;

    // host 的生命周期由调用方保证长于 Service
    Service(std::string user_dir, HelloInfo me, Host & host, Emit emit);
    ~Service();
    Service(const Service &) = delete;
    Service & operator=(const Service &) = delete;

    // 本机身份：{"id","name","platform","port"}
    std::string identity_json();
    // 已配对设备：[{"id","name","platform","userdb","role","config","paired_ms","last_ms","last_ok","last_error"}]
    // role 为本机的角色（host / client）；config 为主机是否把配置同步给连接方
    std::string peers_json();

    // 开始监听。优先用 port，被占用（或 port 为 0）时由系统选，*out_port 为实际端口
    bool start(int port, int * out_port, std::string * err);
    void stop();

    // 向对方发起配对（后台进行，结果见事件）。as_host：本机做主机（本机的配置同步给对方），否则对方做主机
    bool pair(const std::string & host, int port, bool as_host, std::string * err);
    // 向蓝牙已接上的设备发起配对
    bool pair_linked(const std::string & peer_id, bool as_host, std::string * err);
    // 用户核对短码后确认或拒绝
    bool confirm(const std::string & peer_id, bool accept);
    // 立即与已配对设备同步（后台进行）。蓝牙接着就用蓝牙，否则走局域网，host 为空时用上次连通的地址
    bool sync_now(const std::string & peer_id, const std::string & host, int port, std::string * err);
    // 修改同步内容：{"userdb":bool,"config":bool}，只改给出的项；config 只有主机能改
    bool set_peer(const std::string & peer_id, const std::string & prefs_json, std::string * err);
    bool forget(const std::string & peer_id);

    // 蓝牙接上了一台设备。central：本机是中心。max_packet：一个包最多多少字节。
    // 准备好收发后调用返回对象的 start。
    // closed 在连接用完后回调一次，之后不再调 send；中心要立即断开。正在停止时返回空
    using LinkClosed = std::function<void(LinkClose why)>;
    std::shared_ptr<PacketStream> open_link(bool central, size_t max_packet, PacketStream::Send send, LinkClosed closed);

    // 配对等用户确认的时限
    static constexpr int kConfirmMs = 60000;

private:
    void accept_loop();
    struct Link;
    struct Want;
    // 返回 true 表示两端都办成了，连接停在帧边界上，还能接着用
    bool handle(Stream & s, bool initiator, Mode mode, const std::string & expect_peer, bool as_host,
                std::string * connect_error = nullptr, bool * did_sync = nullptr);
    bool run_pair(Handshake & h, bool initiator, bool as_host, const std::string & peer_host);
    bool run_sync(Handshake & h, bool initiator, const std::string & peer_host);
    void link_loop(Link & l);
    bool link_intro(Link & l);
    bool link_serve(Link & l);
    void link_done(Link & l, const std::string & err);
    bool linked(const std::string & peer_id);
    // 经蓝牙办一件事，办完才返回。没接上这台设备、或还没开始就断了时返回 false
    bool via_link(const std::string & peer_id, Mode mode, bool as_host, std::string * err);
    bool wait_decision(const std::string & peer_id);
    void spawn(std::function<void()> fn);

    std::string user_dir_;
    HelloInfo me_;
    Host & host_;
    Emit emit_;
    Store store_;
    KeyPair id_{};
    bool have_id_ = false;

    TcpListener listener_;
    std::thread accept_thread_;
    std::atomic<bool> running_{false};

    std::mutex mu_;                       // 下面的状态
    std::condition_variable cv_;
    std::map<std::string, int> decisions_;   // peer → 0 待定 / 1 接受 / -1 拒绝
    std::mutex session_mu_;               // 同一时间一次会话（Rime 的同步不能并发）
    std::vector<std::shared_ptr<Link>> links_;
    int workers_ = 0;
    std::condition_variable workers_cv_;
    bool stopping_ = false;
};

}  // namespace suzu::input::sync
