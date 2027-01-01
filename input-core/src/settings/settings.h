// Suzu 设置的读写与校验，对应 suzu_core.h 的 suzu_settings_*。不启动 Rime，只读写用户目录里的文件。
//
// 与 rime-suzu 的 tools/settings/suzu_settings.py 用同一套文件约定，两边可以交替使用：
//   - 覆盖值写在 suzu_settings.yaml（Rime 补丁格式，patch: 下每行 "路径": 值）。
//   - 方案的 __patch 链在 rime_ice.custom 之后直接引用 suzu_settings（Windows、macOS 打包时接好），
//     设置页的值因此优先于 rime_ice.custom.yaml 里的同名项。
//   - 旧版在 rime_ice.custom.yaml 的 patch 里加过一行 __patch: suzu_settings:/patch?。嵌套引用会让
//     llm_rerank、recent_boost_filter 只剩设置页改过的键，写入设置和核心启动时把这一行删掉。
//   - 当前值依次取覆盖值、编译产物 build/rime_ice.schema.yaml 里的生效值、内置默认值。
// 写入后要重新部署才生效，由调用方触发。
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "session/code_schemes.h"
#include "suzu_core.h"

namespace suzu::input::settings {

// 覆盖值文件与方案。字段表、校验和模糊音联动规则各端共用，只有文件位置不同。
struct Profile {
    const char * schema;   // 生效值取自 build/<schema>.schema.yaml
    const char * file;     // 覆盖值文件，由方案的 __patch 链引用
    bool legacy_hook;      // 是否清理 <schema>.custom.yaml 里旧版的嵌套接入行（只有桌面端有过）
    int mixed_mode_default;   // 中英混输模式的默认值：桌面 1 仅大写开头；Android 打字时不方便按 Shift，0 关闭
    int mixed_mode_existing;  // 升级前就在用的用户写入的值：桌面 2 保持原来的行为；Android 设置页没有这一项，同样写 0
    bool android = false;     // 只在某一端有的功能按它决定列不列出（见 settings.cpp 的 field_platform）
};
// Windows、macOS：rime_ice 方案，suzu_settings.yaml，混输默认仅大写开头
extern const Profile kDesktop;
// Android：suzu 方案，suzu_rank.yaml（gen_assets.py 接在方案 __patch 链末尾），由 JNI 调用，混输默认关闭
extern const Profile kAndroid;

// 依赖设备的字段（目前只有硬件加速）：hidden 里的字段不列出（这个构建没有该功能）；
// unavailable 里的字段照常列出，加 "available":false，说明换成对应的文字（设置应用把开关置灰）
struct DeviceAvailability {
    std::vector<std::string> hidden;
    std::vector<std::pair<std::string, std::string>> unavailable;   // 路径、说明
    std::vector<session::CodeSchemeInfo> code_schemes;  // 装有的码表方案。没有时不列出相关的项
};
// 硬件加速开关的路径，核心按它决定模型放在哪个设备上
inline constexpr char kHwAccelPath[] = "suzu_ai/hw_accel";

// 字段说明。只列出本端有的字段（快捷键只在桌面端，选错修正提示只在 Android）。
// "device":true 的字段跟设备走（如 GPU 加速），设置备份与设备同步不带它
std::string describe_json(const DeviceAvailability & av = {}, const Profile & p = kDesktop);
SuzuStatus read_json(const std::string & user_data_dir, std::string * out_json, const Profile & p = kDesktop);
// 核心内部读单个开关：覆盖值、编译产物、字段默认值依次取。目录不可用时返回 def
bool read_bool(const std::string & user_data_dir, const char * path, bool def, const Profile & p = kDesktop);
// changes_json：{"路径": 值}，值为 null 表示删除这一项覆盖（回到默认）。未出现的路径保持原样。
// 校验失败返回 SUZU_E_VALIDATION，*out_errors 为 {"路径": "原因"}，此时不写任何文件
SuzuStatus write_json(const std::string & user_data_dir, const std::string & changes_json, std::string * out_errors,
                      const Profile & p = kDesktop);
// ---------------------------------------------------------------- 设备同步（ime-201）
// 配置按用户选定的方向整份覆盖：一层 JSON {"路径": 值}。
// 导出本端有、不跟设备走的字段的当前值
std::string export_shared(const std::string & user_data_dir, const Profile & p = kDesktop);
// 用对方的配置覆盖本机：给出的项全部写入；本端没有的、跟设备走的、值不合法的项跳过，没给出的项不动。
// *out_applied 为写入的路径
SuzuStatus import_shared(const std::string & user_data_dir, const std::string & incoming, const Profile & p,
                         std::vector<std::string> * out_applied);

// 删掉旧版接入行（见文件头），并补写中英混输模式（init_mixed_mode）。返回 true 表示改了 rime_ice.custom.yaml，需要完整部署一次
bool migrate(const std::string & user_data_dir);
// 覆盖值里还没有中英混输模式时写一次：已部署过（升级前就在用）写 mixed_mode_existing，新装写 mixed_mode_default。
// 返回 true 表示写了覆盖值文件。Android 在启动 Rime 前调用，桌面端由 migrate 调用
bool init_mixed_mode(const std::string & user_data_dir, const Profile & p);

}  // namespace suzu::input::settings
