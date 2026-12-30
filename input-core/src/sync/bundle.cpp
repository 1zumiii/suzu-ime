#include "sync/bundle.h"

#include <cstdlib>
#include <cstring>
#include <map>

#include "sync/pack.h"

namespace suzu::input::sync {

namespace {

constexpr char kMagic[] = "SZSYNC\n";                 // 7 字节
constexpr char kOuter = 1;                            // 外层版本
constexpr uint32_t kFormat = 1;                       // 内层格式版本
constexpr size_t kHead = 8, kNonce = 24, kMac = 16;
constexpr const char * kTags[kParts] = {"word", "cold", "recn", "mapp"};

std::string u32(uint32_t v) {
    std::string s;
    for (int i = 0; i < 4; i++) s += static_cast<char>(v >> (8 * i));
    return s;
}

uint32_t read_u32(const std::string & s, size_t at) {
    uint32_t v = 0;
    for (size_t i = 0; i < 4; i++) v |= static_cast<uint32_t>(static_cast<unsigned char>(s[at + i])) << (8 * i);
    return v;
}

void add(std::string & out, const char * tag, const std::string & data) {
    out.append(tag, 4);
    out += u32(static_cast<uint32_t>(data.size()));
    out += data;
}

std::string head() { return std::string(kMagic, 7) + kOuter; }

std::string wrap(const SpaceKey & space, const std::string & what, const std::string & plain, const uint8_t * fixed) {
    if (plain.size() > kMaxBundle) return {};
    uint8_t nonce[kNonce];
    if (fixed) std::memcpy(nonce, fixed, kNonce);
    else if (!random_bytes(nonce, kNonce)) return {};
    std::string out = head();
    out.append(reinterpret_cast<const char *>(nonce), kNonce);
    out += seal(space.key, nonce, head() + space.id + "/" + what, pack(plain));
    return out.size() > kMaxBundle ? std::string() : out;
}

Opened unwrap(const SpaceKey & space, const std::string & what, const std::string & data, std::string * plain) {
    if (data.size() < kHead || data.compare(0, 7, kMagic, 7) != 0) return Opened::Damaged;
    if (data[7] > kOuter) return Opened::Newer;
    if (data[7] != kOuter || data.size() < kHead + kNonce + kMac || data.size() > kMaxBundle) return Opened::Damaged;
    std::string packed;
    if (!open(space.key, reinterpret_cast<const uint8_t *>(data.data()) + kHead, data.substr(0, kHead) + space.id + "/" + what,
              data.substr(kHead + kNonce), &packed)) return Opened::Damaged;
    // 能解密，说明内容来自持有同步码的设备，这时才解压
    return unpack(packed, kMaxBundle, plain) ? Opened::Ok : Opened::Damaged;
}

// 残缺或有重复的项时返回 false
bool read_items(const std::string & plain, uint32_t * format, std::map<std::string, std::string> * items) {
    if (plain.size() < 4) return false;
    *format = read_u32(plain, 0);
    for (size_t at = 4; at < plain.size();) {
        if (plain.size() - at < 8) return false;
        const size_t n = read_u32(plain, at + 4);
        if (n > plain.size() - at - 8) return false;
        if (!items->emplace(plain.substr(at, 4), plain.substr(at + 8, n)).second) return false;
        at += 8 + n;
    }
    return true;
}

}  // namespace

std::string seal_bundle(const SpaceKey & space, const std::string & slot, const Bundle & b, const uint8_t * nonce) {
    std::string plain = u32(kFormat);
    add(plain, "devi", b.device);
    add(plain, "name", b.name);
    add(plain, "plat", b.platform);
    add(plain, "seqn", std::to_string(b.seq));
    add(plain, "mark", b.marker);
    add(plain, "time", std::to_string(b.time_ms));
    for (int i = 0; i < kParts; i++)
        if (!b.parts[static_cast<size_t>(i)].empty()) add(plain, kTags[i], b.parts[static_cast<size_t>(i)]);
    return wrap(space, slot, plain, nonce);
}

Opened open_bundle(const SpaceKey & space, const std::string & slot, const std::string & data, Bundle * out) {
    *out = {};
    std::string plain;
    const Opened r = unwrap(space, slot, data, &plain);
    if (r != Opened::Ok) return r;
    uint32_t format = 0;
    std::map<std::string, std::string> items;
    const bool whole = read_items(plain, &format, &items);
    out->device = items["devi"];
    out->name = items["name"];
    out->platform = items["plat"];
    if (format > kFormat) return Opened::Newer;
    out->seq = std::strtoull(items["seqn"].c_str(), nullptr, 10);
    out->marker = items["mark"];
    out->time_ms = std::strtoll(items["time"].c_str(), nullptr, 10);
    if (!whole || format != kFormat || out->seq == 0 || out->marker.empty()) {
        *out = {};
        return Opened::Damaged;
    }
    for (int i = 0; i < kParts; i++) out->parts[static_cast<size_t>(i)] = std::move(items[kTags[i]]);
    return Opened::Ok;
}

std::string seal_moved(const SpaceKey & space, const std::string & device_name) {
    std::string plain = u32(kFormat);
    add(plain, "name", device_name);
    return wrap(space, "moved", plain, nullptr);
}

bool open_moved(const SpaceKey & space, const std::string & data, std::string * device_name) {
    std::string plain;
    uint32_t format = 0;
    std::map<std::string, std::string> items;
    if (unwrap(space, "moved", data, &plain) != Opened::Ok || !read_items(plain, &format, &items)) return false;
    *device_name = items["name"];
    return true;
}

}  // namespace suzu::input::sync
