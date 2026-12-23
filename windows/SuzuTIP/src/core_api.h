#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <msctf.h>

#include <cstdint>

// 外壳（SuzuTIP.dll）与内核（SuzuTipCore-<哈希>.dll）之间的接口。外壳装好后很少更换，
// 一个旧外壳会加载很多个更新的内核，所以：
//   - 只在结构末尾加字段，加了之后不改 kSuzuTipCoreAbi，双方用 size 判断对方有没有这个字段；
//   - 改动已有字段的含义或顺序才加 kSuzuTipCoreAbi，外壳不加载接口版本不同的内核。
namespace suzu::win::tip {

inline constexpr uint32_t kSuzuTipCoreAbi = 1;

struct SuzuTipShellInfo {
  uint32_t size;
  uint32_t abi_version;
  uint32_t shell_version;  // 见 shell_version.h，只用于日志
};

struct SuzuTipCoreApi {
  uint32_t size;         // 调用方填自己的结构大小，内核只写这么多
  uint32_t abi_version;  // 内核填
  // 创建一个还没激活的文本服务。它还实现 ITfKeyEventSink，由外壳转发按键，自己不向系统登记。
  HRESULT(STDMETHODCALLTYPE* create)(ITfTextInputProcessorEx** out);
  // 现在换掉它会不会丢字：没有组字、候选框、光标换词，也没有还没结束的编辑会话。
  BOOL(STDMETHODCALLTYPE* can_switch)(ITfTextInputProcessorEx* service);
};

using SuzuTipCoreGetApiFn = HRESULT(STDAPICALLTYPE*)(const SuzuTipShellInfo* shell, SuzuTipCoreApi* api);
inline constexpr char kSuzuTipCoreGetApiName[] = "SuzuTipCoreGetApi";

}  // namespace suzu::win::tip
