#pragma once

#include <string>

namespace suzu::win::server {

// 新用户的默认外观（方寸画廊的奶油画室，见 assets/default-theme）：rime_dir 里既没有外观设置
// suzu_appearance.json，也没有 Rime 的 installation.yaml 时，说明从没用过 Suzu，留下标记
// .default-theme-pending。设置程序打开时看到标记，装上内置外观包并应用（DefaultTheme.cs）。
// 要在核心启动前调用，核心会写 installation.yaml。老用户的目录里早有 installation.yaml，不会被标记。
void MarkNewUserForDefaultTheme(const std::wstring& rime_dir);

}  // namespace suzu::win::server
