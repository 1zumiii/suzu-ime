#include "sync/crypto.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "monocypher.h"

#if defined(_WIN32)
#include <windows.h>
#include <bcrypt.h>
#endif

namespace suzu::input::sync {

bool random_bytes(void * out, size_t n) {
    if (n == 0) return true;
#if defined(_WIN32)
    return BCryptGenRandom(nullptr, static_cast<PUCHAR>(out), static_cast<ULONG>(n), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
#elif defined(__APPLE__) || defined(__ANDROID__) || defined(__OpenBSD__) || defined(__FreeBSD__)
    arc4random_buf(out, n);
    return true;
#else
    FILE * f = std::fopen("/dev/urandom", "rb");
    if (!f) return false;
    const bool ok = std::fread(out, 1, n, f) == n;
    std::fclose(f);
    return ok;
#endif
}

bool make_keypair(KeyPair * out) {
    if (!random_bytes(out->secret.data(), out->secret.size())) return false;
    crypto_x25519_public_key(out->pub.data(), out->secret.data());
    return true;
}

Key32 public_of(const Key32 & secret) {
    Key32 p{};
    crypto_x25519_public_key(p.data(), secret.data());
    return p;
}

Key32 x25519(const Key32 & secret, const Key32 & their_pub) {
    Key32 s{};
    crypto_x25519(s.data(), secret.data(), their_pub.data());
    return s;
}

std::string blake2b(const std::string & msg, size_t out_len, const std::string & key) {
    if (out_len < 1) out_len = 1;
    if (out_len > 64) out_len = 64;
    std::string out(out_len, '\0');
    auto * o = reinterpret_cast<uint8_t *>(&out[0]);
    const auto * m = reinterpret_cast<const uint8_t *>(msg.data());
    if (key.empty()) crypto_blake2b(o, out_len, m, msg.size());
    else crypto_blake2b_keyed(o, out_len, reinterpret_cast<const uint8_t *>(key.data()), key.size() > 64 ? 64 : key.size(), m, msg.size());
    return out;
}

std::string seal(const Key32 & key, const uint8_t nonce[24], const std::string & ad, const std::string & plain) {
    std::string out(16 + plain.size(), '\0');
    auto * o = reinterpret_cast<uint8_t *>(&out[0]);
    crypto_aead_lock(o + 16, o, key.data(), nonce, reinterpret_cast<const uint8_t *>(ad.data()), ad.size(),
                     reinterpret_cast<const uint8_t *>(plain.data()), plain.size());
    return out;
}

bool open(const Key32 & key, const uint8_t nonce[24], const std::string & ad, const std::string & sealed, std::string * plain) {
    if (sealed.size() < 16) return false;
    std::string out(sealed.size() - 16, '\0');
    const auto * s = reinterpret_cast<const uint8_t *>(sealed.data());
    const int r = crypto_aead_unlock(reinterpret_cast<uint8_t *>(&out[0]), s, key.data(), nonce,
                                     reinterpret_cast<const uint8_t *>(ad.data()), ad.size(), s + 16, out.size());
    if (r != 0) return false;
    *plain = std::move(out);
    return true;
}

void wipe(void * p, size_t n) { crypto_wipe(p, n); }

std::string to_hex(const std::string & bytes) {
    static const char * d = "0123456789abcdef";
    std::string o;
    o.reserve(bytes.size() * 2);
    for (unsigned char c : bytes) {
        o += d[c >> 4];
        o += d[c & 15];
    }
    return o;
}

std::string to_hex(const Key32 & k) { return to_hex(std::string(reinterpret_cast<const char *>(k.data()), k.size())); }

bool from_hex(const std::string & hex, std::string * out) {
    if (hex.size() % 2) return false;
    auto val = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::string o;
    o.reserve(hex.size() / 2);
    for (size_t i = 0; i < hex.size(); i += 2) {
        const int a = val(hex[i]), b = val(hex[i + 1]);
        if (a < 0 || b < 0) return false;
        o += static_cast<char>(a * 16 + b);
    }
    *out = std::move(o);
    return true;
}

bool key_from_hex(const std::string & hex, Key32 * out) {
    std::string b;
    if (!from_hex(hex, &b) || b.size() != 32) return false;
    std::memcpy(out->data(), b.data(), 32);
    return true;
}

std::string device_id_of(const Key32 & pub) {
    return "sz" + to_hex(blake2b(std::string(reinterpret_cast<const char *>(pub.data()), pub.size()), 8));
}

}  // namespace suzu::input::sync
