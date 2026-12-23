#pragma once

#include <string>
#include <string_view>

#include "core_api.h"

namespace suzu::win::tip {

// current.txt 的内容，由安装程序写（见 SuzuSetup 的 tip_install.cpp）。
struct CoreConfig {
  std::wstring current;   // SuzuTipCore-<哈希>.dll
  std::wstring previous;  // 上一版，当前版加载不了时用
  bool hot_switch = false;
};

// 只认 SuzuTipCore-<12 位小写十六进制>.dll，不接受路径。
bool IsCoreFileName(std::wstring_view name) noexcept;
CoreConfig ParseCoreConfig(std::string_view text);

// current.txt 的修改时间和大小，没有文件时全为 0。
struct ConfigStamp {
  FILETIME time{};
  DWORD size = 0;
  bool operator==(const ConfigStamp& o) const noexcept {
    return time.dwLowDateTime == o.time.dwLowDateTime && time.dwHighDateTime == o.time.dwHighDateTime &&
           size == o.size;
  }
};

// 外壳所在目录里的内核，全进程共用。加载过的内核不卸载；失败过的本进程不再试。
class CoreStore {
 public:
  static ConfigStamp Stamp() noexcept;
  static CoreConfig ReadConfig();
  // 取指定内核的接口。加载失败、接口版本不对或已标记失败时返回 false。
  static bool Load(const std::wstring& name, SuzuTipCoreApi& out);
  static void MarkFailed(const std::wstring& name);
  static bool HasFailed(const std::wstring& name);
  // 本进程最近一次激活成功的内核。
  static std::wstring InUse();
  static void SetInUse(const std::wstring& name);
};

}  // namespace suzu::win::tip
