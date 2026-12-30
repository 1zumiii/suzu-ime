// 离线同步的同步码（ime-303）：25 个字符，前 24 个是 120 位随机数，最后一个是校验字符。
// 加密密钥和空间 id 都由它派生，其他设备输入同一个同步码就能加入。
#pragma once

#include <string>

#include "sync/crypto.h"

namespace suzu::input::sync {

// 生成一个新的同步码，规范写法（大写，不带连字符）。随机数不可用时返回空
std::string make_space_code();
// 去掉空白和连字符并转成大写。长度不对、有不认识的字符或校验不符时返回 false
bool normalize_space_code(const std::string & text, std::string * code);
// 分 5 组显示，例如 K7M2Q-9XPTD-4HWRA-B6N3E-Y8CFJ
std::string display_space_code(const std::string & code);

struct SpaceKey {
    Key32 key{};
    std::string id;   // 16 位十六进制，出现在文件名里，由它推不回同步码
};
// code 要先规范化
bool derive_space(const std::string & code, SpaceKey * out);

// 复制给另一台设备的加入信息：服务、地址、账号和同步码，不含密码
struct Invite {
    std::string service, address, account, code;
};
// 同步码不对，或地址里夹着账号密码时返回空
std::string encode_invite(const Invite & v);
// 前后夹着别的文字、中间被折行也能认
bool parse_invite(const std::string & text, Invite * out);

}  // namespace suzu::input::sync
