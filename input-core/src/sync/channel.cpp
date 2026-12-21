#include "sync/channel.h"

#include <algorithm>
#include <cstring>
#include <mutex>
#include <vector>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
using sock_t = SOCKET;
#define SUZU_BAD_SOCK INVALID_SOCKET
#define SUZU_CLOSE closesocket
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <cerrno>
using sock_t = int;
#define SUZU_BAD_SOCK (-1)
#define SUZU_CLOSE ::close
#endif

namespace suzu::input::sync {

namespace {

void net_init() {
#if defined(_WIN32)
    static std::once_flag once;
    std::call_once(once, [] {
        WSADATA w;
        WSAStartup(MAKEWORD(2, 2), &w);
    });
#endif
}

sock_t S(intptr_t v) { return static_cast<sock_t>(v); }

void set_sock_timeout(sock_t s, int ms) {
#if defined(_WIN32)
    DWORD t = static_cast<DWORD>(ms);
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&t), sizeof t);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char *>(&t), sizeof t);
#else
    timeval tv{ms / 1000, (ms % 1000) * 1000};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
#endif
#if defined(SO_NOSIGPIPE)
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
}

// 等待可读（accept）或可写（connect 完成）
bool wait_sock(sock_t s, bool write, int ms) {
#if defined(_WIN32)
    WSAPOLLFD p{};
    p.fd = s;
    p.events = write ? POLLOUT : POLLIN;
    return WSAPoll(&p, 1, ms) > 0;
#else
    pollfd p{};
    p.fd = s;
    p.events = write ? POLLOUT : POLLIN;
    int r;
    do r = ::poll(&p, 1, ms);
    while (r < 0 && errno == EINTR);
    return r > 0;
#endif
}

void set_nonblock(sock_t s, bool on) {
#if defined(_WIN32)
    u_long m = on ? 1 : 0;
    ioctlsocket(s, FIONBIO, &m);
#else
    int f = fcntl(s, F_GETFL, 0);
    fcntl(s, F_SETFL, on ? (f | O_NONBLOCK) : (f & ~O_NONBLOCK));
#endif
}

void put_u32(std::string & o, uint32_t v) {
    o += static_cast<char>((v >> 24) & 0xff);
    o += static_cast<char>((v >> 16) & 0xff);
    o += static_cast<char>((v >> 8) & 0xff);
    o += static_cast<char>(v & 0xff);
}
uint32_t get_u32(const unsigned char * b) {
    return (uint32_t(b[0]) << 24) | (uint32_t(b[1]) << 16) | (uint32_t(b[2]) << 8) | uint32_t(b[3]);
}

void put_str16(std::string & o, const std::string & s) {
    const size_t n = s.size() > 1024 ? 1024 : s.size();
    o += static_cast<char>((n >> 8) & 0xff);
    o += static_cast<char>(n & 0xff);
    o.append(s, 0, n);
}

struct Reader {
    const std::string & d;
    size_t at = 0;
    bool bytes(size_t n, std::string * out) {
        if (at + n > d.size()) return false;
        if (out) *out = d.substr(at, n);
        at += n;
        return true;
    }
    bool key(Key32 * k) {
        std::string b;
        if (!bytes(32, &b)) return false;
        std::memcpy(k->data(), b.data(), 32);
        return true;
    }
    bool str16(std::string * out) {
        std::string n;
        if (!bytes(2, &n)) return false;
        return bytes((size_t(uint8_t(n[0])) << 8) | uint8_t(n[1]), out);
    }
};

struct Hello {
    Mode mode = Mode::Sync;
    Key32 stat{}, eph{};
    HelloInfo info;
};

std::string encode_hello(Mode mode, const Key32 & stat, const Key32 & eph, const HelloInfo & info) {
    std::string o = "SZH1";
    o += static_cast<char>(mode);
    o.append(reinterpret_cast<const char *>(stat.data()), 32);
    o.append(reinterpret_cast<const char *>(eph.data()), 32);
    put_str16(o, info.name);
    put_str16(o, info.platform);
    return o;
}

bool decode_hello(const std::string & d, Hello * h) {
    Reader r{d};
    std::string magic, mode;
    if (!r.bytes(4, &magic) || magic != "SZH1" || !r.bytes(1, &mode)) return false;
    if (mode[0] != char(Mode::Pair) && mode[0] != char(Mode::Sync) && mode[0] != char(Mode::Unpair)) return false;
    h->mode = static_cast<Mode>(mode[0]);
    return r.key(&h->stat) && r.key(&h->eph) && r.str16(&h->info.name) && r.str16(&h->info.platform) && r.at == d.size();
}

std::string kstr(const Key32 & k) { return std::string(reinterpret_cast<const char *>(k.data()), k.size()); }

Key32 to_key(const std::string & s) {
    Key32 k{};
    std::memcpy(k.data(), s.data(), s.size() < 32 ? s.size() : 32);
    return k;
}

constexpr char kConfirm[] = "SZOK";

// 三个 DH 与握手记录派生出密钥和短码。dh 的顺序两端一致：临时×临时、I 临时×R 长期、I 长期×R 临时
void derive(const std::string & transcript, const Key32 & dh1, const Key32 & dh2, const Key32 & dh3, Key32 * i2r, Key32 * r2i,
            std::string * code) {
    const std::string th = blake2b("suzu-sync-v1" + transcript, 64);
    std::string ikm = kstr(dh1) + kstr(dh2) + kstr(dh3);
    std::string prk = blake2b(ikm, 64, th);
    *i2r = to_key(blake2b(prk + "i2r", 32));
    *r2i = to_key(blake2b(prk + "r2i", 32));
    const std::string c = blake2b(prk + "code", 8);
    uint64_t v = 0;
    for (unsigned char ch : c) v = (v << 8) | ch;
    std::string digits = std::to_string(v % 1000000);
    *code = std::string(6 - digits.size(), '0') + digits;
    wipe(&ikm[0], ikm.size());
    wipe(&prk[0], prk.size());
}

Handshake fail(const char * why) {
    Handshake h;
    h.error = why;
    return h;
}

bool confirm_keys(SecureChannel & ch, bool first) {
    char t = 0;
    std::string body;
    if (first) return ch.send('K', kConfirm) && ch.recv(&t, &body) && t == 'K' && body == kConfirm;
    return ch.recv(&t, &body) && t == 'K' && body == kConfirm && ch.send('K', kConfirm);
}

}  // namespace

// ---------------------------------------------------------------- TCP

TcpStream::TcpStream(intptr_t sock) : sock_(sock) { set_timeout(30000); }
TcpStream::~TcpStream() { close(); }

void TcpStream::set_timeout(int ms) {
    if (sock_ != intptr_t(SUZU_BAD_SOCK)) set_sock_timeout(S(sock_), ms);
}

bool TcpStream::read_exact(void * buf, size_t n) {
    auto * p = static_cast<char *>(buf);
    while (n > 0) {
        if (sock_ == intptr_t(SUZU_BAD_SOCK)) return false;
        const int chunk = n > (1u << 20) ? (1 << 20) : static_cast<int>(n);
        const auto r = ::recv(S(sock_), p, chunk, 0);
        if (r <= 0) {
#if !defined(_WIN32)
            if (r < 0 && errno == EINTR) continue;
#endif
            return false;
        }
        p += r;
        n -= static_cast<size_t>(r);
    }
    return true;
}

bool TcpStream::write_all(const void * buf, size_t n) {
    const auto * p = static_cast<const char *>(buf);
#if defined(MSG_NOSIGNAL)
    const int flags = MSG_NOSIGNAL;
#else
    const int flags = 0;
#endif
    while (n > 0) {
        if (sock_ == intptr_t(SUZU_BAD_SOCK)) return false;
        const int chunk = n > (1u << 20) ? (1 << 20) : static_cast<int>(n);
        const auto r = ::send(S(sock_), p, chunk, flags);
        if (r <= 0) {
#if !defined(_WIN32)
            if (r < 0 && errno == EINTR) continue;
#endif
            return false;
        }
        p += r;
        n -= static_cast<size_t>(r);
    }
    return true;
}

void TcpStream::finish(int ms) {
    if (sock_ == intptr_t(SUZU_BAD_SOCK)) return;
#if defined(_WIN32)
    ::shutdown(S(sock_), SD_SEND);
#else
    ::shutdown(S(sock_), SHUT_WR);
#endif
    set_timeout(ms);
    char buf[4096];
    for (int i = 0; i < 4096; i++) {   // 最多读 16 MB，防止对方一直发
        const auto r = ::recv(S(sock_), buf, sizeof buf, 0);
        if (r <= 0) break;
    }
    close();
}

void TcpStream::close() {
    if (sock_ != intptr_t(SUZU_BAD_SOCK)) {
        SUZU_CLOSE(S(sock_));
        sock_ = intptr_t(SUZU_BAD_SOCK);
    }
}

std::string TcpStream::peer_host() const {
    sockaddr_storage ss{};
    socklen_t len = sizeof ss;
    if (::getpeername(S(sock_), reinterpret_cast<sockaddr *>(&ss), &len) != 0) return {};
    char buf[INET6_ADDRSTRLEN] = {};
    if (ss.ss_family == AF_INET) {
        auto * a = reinterpret_cast<sockaddr_in *>(&ss);
        if (!inet_ntop(AF_INET, &a->sin_addr, buf, sizeof buf)) return {};
        return buf;
    }
    if (ss.ss_family == AF_INET6) {
        auto * a = reinterpret_cast<sockaddr_in6 *>(&ss);
        const unsigned char * b = reinterpret_cast<const unsigned char *>(&a->sin6_addr);
        static const unsigned char kMapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
        if (std::memcmp(b, kMapped, 12) == 0) {
            in_addr v4;
            std::memcpy(&v4, b + 12, 4);
            if (!inet_ntop(AF_INET, &v4, buf, sizeof buf)) return {};
            return buf;
        }
        if (!inet_ntop(AF_INET6, &a->sin6_addr, buf, sizeof buf)) return {};
        std::string h = buf;
        if (a->sin6_scope_id) h += "%" + std::to_string(a->sin6_scope_id);   // 链路本地地址带上网卡
        return h;
    }
    return {};
}

namespace {

// 只把明确没用的地址往后挪，其余保持系统给的顺序（getaddrinfo 按 RFC 6724 会把同网段地址排在前面）
int rank_v4(uint32_t a) {   // 主机字节序
    if ((a >> 16) == 0xA9FE) return 1;                 // 169.254.0.0/16 链路本地
    if ((a >> 17) == (0xC612u >> 1)) return 2;         // 198.18.0.0/15 代理的虚拟网卡（fake-ip）
    return 0;
}

int rank_v6(const unsigned char * b) {
    static const unsigned char mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
    if (std::memcmp(b, mapped, 12) == 0)
        return rank_v4((uint32_t(b[12]) << 24) | (uint32_t(b[13]) << 16) | (uint32_t(b[14]) << 8) | b[15]);
    if (b[0] == 0xfe && (b[1] & 0xc0) == 0x80) return 1;          // fe80::/10 链路本地
    if (b[0] == 0x20 && b[1] == 0x01 && b[2] == 0 && b[3] == 0) return 2;   // 2001::/32 Teredo
    return 0;
}

int rank_of(const sockaddr * sa) {
    if (sa->sa_family == AF_INET)
        return rank_v4(ntohl(reinterpret_cast<const sockaddr_in *>(sa)->sin_addr.s_addr));
    if (sa->sa_family == AF_INET6)
        return rank_v6(reinterpret_cast<const unsigned char *>(&reinterpret_cast<const sockaddr_in6 *>(sa)->sin6_addr));
    return 0;
}

}  // namespace

int address_rank(const std::string & numeric_ip) {
    net_init();
    in_addr v4{};
    if (inet_pton(AF_INET, numeric_ip.c_str(), &v4) == 1) return rank_v4(ntohl(v4.s_addr));
    in6_addr v6{};
    if (inet_pton(AF_INET6, numeric_ip.c_str(), &v6) == 1) return rank_v6(reinterpret_cast<const unsigned char *>(&v6));
    return 0;
}

std::vector<std::string> resolve_addresses(const std::string & host, int port, std::string * err) {
    net_init();
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo * res = nullptr;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0 || !res) {
        if (err) *err = "找不到对方的地址";
        return {};
    }
    std::vector<std::pair<int, std::string>> found;
    for (addrinfo * a = res; a; a = a->ai_next) {
        char buf[NI_MAXHOST] = {};
        if (getnameinfo(a->ai_addr, static_cast<socklen_t>(a->ai_addrlen), buf, sizeof buf, nullptr, 0, NI_NUMERICHOST) != 0)
            continue;
        bool dup = false;
        for (const auto & f : found) dup = dup || f.second == buf;
        if (!dup) found.emplace_back(rank_of(a->ai_addr), buf);
    }
    freeaddrinfo(res);
    std::stable_sort(found.begin(), found.end(), [](const auto & x, const auto & y) { return x.first < y.first; });
    std::vector<std::string> out;
    for (auto & f : found) out.push_back(std::move(f.second));
    if (out.empty() && err) *err = "找不到对方的地址";
    return out;
}

std::unique_ptr<TcpStream> tcp_connect(const std::string & host, int port, int timeout_ms, std::string * err) {
    net_init();
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo * res = nullptr;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0 || !res) {
        if (err) *err = "找不到对方的地址";
        return nullptr;
    }
    std::vector<addrinfo *> addrs;
    for (addrinfo * a = res; a; a = a->ai_next) addrs.push_back(a);
    std::stable_sort(addrs.begin(), addrs.end(),
                     [](const addrinfo * x, const addrinfo * y) { return rank_of(x->ai_addr) < rank_of(y->ai_addr); });
    std::unique_ptr<TcpStream> out;
    for (addrinfo * a : addrs) {
        if (out) break;
        sock_t s = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (s == SUZU_BAD_SOCK) continue;
        set_nonblock(s, true);
        const int r = ::connect(s, a->ai_addr, static_cast<int>(a->ai_addrlen));
        bool ok = r == 0;
        if (!ok && wait_sock(s, true, timeout_ms)) {
            int e = 0;
            socklen_t len = sizeof e;
            getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&e), &len);
            ok = e == 0;
        }
        if (!ok) {
            SUZU_CLOSE(s);
            continue;
        }
        set_nonblock(s, false);
        int one = 1;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&one), sizeof one);
        out = std::make_unique<TcpStream>(intptr_t(s));
    }
    freeaddrinfo(res);
    if (!out && err) *err = "连不上对方";
    return out;
}

TcpListener::~TcpListener() { close(); }

bool TcpListener::listen(int port, std::string * err) {
    net_init();
    close();
    bool in_use = false;   // 端口被别的进程占着：不能再退回只绑 IPv4（Windows 允许和双栈的 [::]:port 并存）
    auto try_bind = [&](int family) -> bool {
        sock_t s = ::socket(family, SOCK_STREAM, IPPROTO_TCP);
        if (s == SUZU_BAD_SOCK) return false;
        int one = 1;
#if defined(_WIN32)
        // 独占端口：没有它，另一个进程（或另一个 Suzu）还能绑同一个端口，连接会被分走
        setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char *>(&one), sizeof one);
#else
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
#endif
        int rc;
        if (family == AF_INET6) {
            int zero = 0;
            setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char *>(&zero), sizeof zero);
            sockaddr_in6 a{};
            a.sin6_family = AF_INET6;
            a.sin6_addr = in6addr_any;
            a.sin6_port = htons(static_cast<uint16_t>(port));
            rc = ::bind(s, reinterpret_cast<sockaddr *>(&a), sizeof a);
        } else {
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_ANY);
            a.sin_port = htons(static_cast<uint16_t>(port));
            rc = ::bind(s, reinterpret_cast<sockaddr *>(&a), sizeof a);
        }
        if (rc != 0) {
#if defined(_WIN32)
            const int e = WSAGetLastError();
            if (e == WSAEADDRINUSE || e == WSAEACCES) in_use = true;
#else
            if (errno == EADDRINUSE) in_use = true;
#endif
        }
        if (rc != 0 || ::listen(s, 8) != 0) {
            SUZU_CLOSE(s);
            return false;
        }
        sockaddr_storage ss{};
        socklen_t len = sizeof ss;
        getsockname(s, reinterpret_cast<sockaddr *>(&ss), &len);
        port_ = ntohs(ss.ss_family == AF_INET6 ? reinterpret_cast<sockaddr_in6 *>(&ss)->sin6_port
                                               : reinterpret_cast<sockaddr_in *>(&ss)->sin_port);
        sock_ = intptr_t(s);
        return true;
    };
    if (try_bind(AF_INET6)) return true;
    if (!in_use && try_bind(AF_INET)) return true;
    if (err) *err = in_use ? "端口被占用" : "无法监听端口";
    return false;
}

std::unique_ptr<TcpStream> TcpListener::accept(int timeout_ms) {
    if (sock_ == intptr_t(SUZU_BAD_SOCK)) return nullptr;
    if (!wait_sock(S(sock_), false, timeout_ms)) return nullptr;
    sock_t c = ::accept(S(sock_), nullptr, nullptr);
    if (c == SUZU_BAD_SOCK) return nullptr;
    int one = 1;
    setsockopt(c, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&one), sizeof one);
    return std::make_unique<TcpStream>(intptr_t(c));
}

void TcpListener::close() {
    if (sock_ != intptr_t(SUZU_BAD_SOCK)) {
        SUZU_CLOSE(S(sock_));
        sock_ = intptr_t(SUZU_BAD_SOCK);
    }
}

// ---------------------------------------------------------------- 帧

bool write_frame(Stream & s, const std::string & data) {
    if (data.size() > kMaxFrame) return false;
    std::string o;
    o.reserve(4 + data.size());
    put_u32(o, static_cast<uint32_t>(data.size()));
    o += data;
    return s.write_all(o.data(), o.size());
}

bool read_frame(Stream & s, std::string * data, uint32_t limit) {
    unsigned char h[4];
    if (!s.read_exact(h, 4)) return false;
    const uint32_t n = get_u32(h);
    if (n > limit) return false;
    data->assign(n, '\0');
    return n == 0 || s.read_exact(&(*data)[0], n);
}

SecureChannel::SecureChannel(Stream & s, const Key32 & send_key, const Key32 & recv_key)
    : s_(s), send_key_(send_key), recv_key_(recv_key) {}

SecureChannel::~SecureChannel() {
    wipe(send_key_.data(), 32);
    wipe(recv_key_.data(), 32);
}

namespace {
void nonce_of(uint64_t n, uint8_t out[24]) {
    std::memset(out, 0, 24);
    for (int i = 0; i < 8; i++) out[i] = static_cast<uint8_t>((n >> (8 * i)) & 0xff);
}
}  // namespace

bool SecureChannel::send(char type, const std::string & payload) {
    const std::string plain = std::string(1, type) + payload;
    if (plain.size() + 16 > kMaxFrame) return false;
    std::string ad;
    put_u32(ad, static_cast<uint32_t>(plain.size() + 16));
    uint8_t nonce[24];
    nonce_of(send_n_++, nonce);
    const std::string sealed = seal(send_key_, nonce, ad, plain);
    return write_frame(s_, sealed);
}

bool SecureChannel::recv(char * type, std::string * payload) {
    std::string sealed;
    if (!read_frame(s_, &sealed, limit_) || sealed.size() < 17) return false;
    std::string ad;
    put_u32(ad, static_cast<uint32_t>(sealed.size()));
    uint8_t nonce[24];
    nonce_of(recv_n_++, nonce);
    std::string plain;
    if (!open(recv_key_, nonce, ad, sealed, &plain) || plain.empty()) return false;
    *type = plain[0];
    *payload = plain.substr(1);
    return true;
}

// ---------------------------------------------------------------- 握手

Handshake handshake_initiator(Stream & s, const KeyPair & id, const HelloInfo & me, Mode mode) {
    KeyPair eph;
    if (!make_keypair(&eph)) return fail("没有随机数");
    const std::string m3 = encode_hello(mode, id.pub, eph.pub, me);
    std::string m1 = "SZC1";
    m1 += static_cast<char>(mode);
    m1 += blake2b(m3, 32);
    std::string m2;
    if (!write_frame(s, m1) || !read_frame(s, &m2, 4096)) return fail("连接中断");
    Hello r;
    if (!decode_hello(m2, &r) || r.mode != mode) return fail("对方的应答不对");
    if (r.stat == id.pub) return fail("不能和自己配对");
    if (!write_frame(s, m3)) return fail("连接中断");
    Handshake h;
    h.mode = mode;
    h.peer_pub = r.stat;
    h.peer_id = device_id_of(r.stat);
    h.peer = r.info;
    Key32 i2r, r2i;
    derive(m1 + m2 + m3, x25519(eph.secret, r.eph), x25519(eph.secret, r.stat), x25519(id.secret, r.eph), &i2r, &r2i, &h.code);
    wipe(eph.secret.data(), 32);
    h.channel = std::make_unique<SecureChannel>(s, i2r, r2i);
    h.channel->set_recv_limit(kSmallFrame);   // 确认是已配对设备后由服务放开
    if (!confirm_keys(*h.channel, true)) return fail("密钥核对失败");
    h.ok = true;
    return h;
}

Handshake handshake_responder(Stream & s, const KeyPair & id, const HelloInfo & me) {
    std::string m1;
    if (!read_frame(s, &m1, 4096) || m1.size() != 4 + 1 + 32 || m1.compare(0, 4, "SZC1") != 0) return fail("不是 Suzu 同步连接");
    const Mode mode = static_cast<Mode>(m1[4]);
    if (mode != Mode::Pair && mode != Mode::Sync && mode != Mode::Unpair) return fail("不是 Suzu 同步连接");
    KeyPair eph;
    if (!make_keypair(&eph)) return fail("没有随机数");
    const std::string m2 = encode_hello(mode, id.pub, eph.pub, me);
    std::string m3;
    if (!write_frame(s, m2) || !read_frame(s, &m3, 4096)) return fail("连接中断");
    if (blake2b(m3, 32) != m1.substr(5)) return fail("对方的承诺对不上");
    Hello i;
    if (!decode_hello(m3, &i) || i.mode != mode) return fail("对方的应答不对");
    if (i.stat == id.pub) return fail("不能和自己配对");
    Handshake h;
    h.mode = mode;
    h.peer_pub = i.stat;
    h.peer_id = device_id_of(i.stat);
    h.peer = i.info;
    Key32 i2r, r2i;
    derive(m1 + m2 + m3, x25519(eph.secret, i.eph), x25519(id.secret, i.eph), x25519(eph.secret, i.stat), &i2r, &r2i, &h.code);
    wipe(eph.secret.data(), 32);
    h.channel = std::make_unique<SecureChannel>(s, r2i, i2r);
    h.channel->set_recv_limit(kSmallFrame);   // 确认是已配对设备后由服务放开
    if (!confirm_keys(*h.channel, false)) return fail("密钥核对失败");
    h.ok = true;
    return h;
}

}  // namespace suzu::input::sync
