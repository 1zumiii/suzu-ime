#include "sync/channel.h"

#include <cstring>

namespace suzu::input::sync {

namespace {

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
