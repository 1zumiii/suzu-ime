// 设备同步的加密原语（ime-201），封装 Monocypher：X25519 密钥交换、XChaCha20-Poly1305、BLAKE2b。
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace suzu::input::sync {

using Key32 = std::array<uint8_t, 32>;

// 系统随机数（Windows BCryptGenRandom，Apple 与 Android arc4random_buf，其余读 /dev/urandom）。失败返回 false
bool random_bytes(void * out, size_t n);

struct KeyPair {
    Key32 secret{};
    Key32 pub{};
};
// 新的 X25519 密钥对。随机数不可用时返回 false
bool make_keypair(KeyPair * out);
Key32 public_of(const Key32 & secret);
// 共享秘密（未经哈希，只用作派生的输入）
Key32 x25519(const Key32 & secret, const Key32 & their_pub);

// BLAKE2b，输出 1～64 字节；key 为空时不带密钥
std::string blake2b(const std::string & msg, size_t out_len, const std::string & key = std::string());

// XChaCha20-Poly1305。密文 = 16 字节 MAC + 正文
std::string seal(const Key32 & key, const uint8_t nonce[24], const std::string & ad, const std::string & plain);
bool open(const Key32 & key, const uint8_t nonce[24], const std::string & ad, const std::string & sealed, std::string * plain);

void wipe(void * p, size_t n);

std::string to_hex(const std::string & bytes);
std::string to_hex(const Key32 & k);
bool from_hex(const std::string & hex, std::string * out);
bool key_from_hex(const std::string & hex, Key32 * out);

// 设备 id：公钥的 BLAKE2b 前 8 字节，十六进制，带前缀 "sz"。由公钥决定，冒充别的 id 就要有对方的私钥
std::string device_id_of(const Key32 & pub);

}  // namespace suzu::input::sync
