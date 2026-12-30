// 离线同步的文件（ime-303）：每台设备一个同步包，换同步码后另留一个标记。服务器只看得到密文。
//   外层：7 字节标记、1 字节外层版本、24 字节随机 nonce、密文。附加数据含前 8 字节、空间 id 与槽位 id，改名或搬到别处后打不开
//   内层：先压缩再加密。4 字节格式版本，随后每项为 4 字节名称、4 字节长度（小端）和内容，不认识的项跳过
#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "sync/space_code.h"

namespace suzu::input::sync {

// 同步的四类内容
enum Part { kWords, kCold, kRecent, kMapping, kParts };
inline constexpr const char * kPartNames[kParts] = {"userdb", "cold", "recent", "mapping"};

struct Bundle {
    std::string device, name, platform;
    uint64_t seq = 0;                        // 同一个槽位每写一次加一
    std::string marker;                      // 每次写都换，用来认出是不是自己写的
    int64_t time_ms = 0;
    std::array<std::string, kParts> parts;   // 空的不写进包里
};

inline constexpr size_t kMaxBundle = 64u << 20;   // 加密后的文件和解压后的内容都不超过它

enum class Opened {
    Ok,
    Damaged,   // 残缺、被改动、改了名，或不是用这个同步码写的
    Newer,     // 更新版本的 Suzu 写的。设备名读得出时照样填
};

// 过大或没有随机数时返回空。nonce 只在测试里指定
std::string seal_bundle(const SpaceKey & space, const std::string & slot, const Bundle & b, const uint8_t * nonce = nullptr);
Opened open_bundle(const SpaceKey & space, const std::string & slot, const std::string & data, Bundle * out);

// 换码后留在旧空间的标记，写明是哪台设备换的，不含新码
std::string seal_moved(const SpaceKey & space, const std::string & device_name);
bool open_moved(const SpaceKey & space, const std::string & data, std::string * device_name);

}  // namespace suzu::input::sync
