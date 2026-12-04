// Suzu 设置的读写与校验，对应 suzu_core.h 的 suzu_settings_*。不启动 Rime，只读写用户目录里的文件。
//
// 与 rime-suzu 的 tools/settings/suzu_settings.py 用同一套文件约定，两边可以交替使用：
//   - 覆盖值写在 suzu_settings.yaml（Rime 补丁格式，patch: 下每行 "路径": 值）。
//   - rime_ice.custom.yaml 的 patch 末尾有一行 __patch: suzu_settings:/patch? 引用它；没有就自动加上，
//     原文件先备份成 .bak-before-settings（只备份一次）。结构特殊、无法自动加时报错，不写任何文件。
//   - 当前值依次取覆盖值、编译产物 build/rime_ice.schema.yaml 里的生效值、内置默认值。
// 写入后要重新部署才生效，由调用方触发。
#pragma once

#include <string>

#include "suzu_core.h"

namespace suzu::input::settings {

std::string describe_json();
SuzuStatus read_json(const std::string & user_data_dir, std::string * out_json);
// changes_json：{"路径": 值}，值为 null 表示删除这一项覆盖（回到默认）。未出现的路径保持原样。
// 校验失败返回 SUZU_E_VALIDATION，*out_errors 为 {"路径": "原因"}，此时不写任何文件
SuzuStatus write_json(const std::string & user_data_dir, const std::string & changes_json, std::string * out_errors);

}  // namespace suzu::input::settings
