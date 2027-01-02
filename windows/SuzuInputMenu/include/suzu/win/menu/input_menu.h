#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <suzu/win/menu/menu_state.h>
#include <suzu/win/protocol/messages.h>

namespace suzu::win::menu {

inline constexpr UINT kAiStatusLabelId = 0x100u;

class UniqueMenu {
 public:
  UniqueMenu() = default;
  explicit UniqueMenu(HMENU menu) noexcept : menu_(menu) {}
  ~UniqueMenu() { reset(); }

  UniqueMenu(const UniqueMenu&) = delete;
  UniqueMenu& operator=(const UniqueMenu&) = delete;

  UniqueMenu(UniqueMenu&& other) noexcept : menu_(other.release()) {}
  UniqueMenu& operator=(UniqueMenu&& other) noexcept {
    if (this != &other) reset(other.release());
    return *this;
  }

  HMENU get() const noexcept { return menu_; }
  explicit operator bool() const noexcept { return menu_ != nullptr; }

  HMENU release() noexcept {
    HMENU m = menu_;
    menu_ = nullptr;
    return m;
  }

  void reset(HMENU menu = nullptr) noexcept {
    if (menu_) DestroyMenu(menu_);
    menu_ = menu;
  }

 private:
  HMENU menu_ = nullptr;
};

// 构建共享输入菜单。不依赖 suzu_core.h，可在 SuzuTipCore（宿主进程）与 SuzuServer（托盘）共用。
UniqueMenu BuildInputMenu(const InputMenuViewState& state);

// 将 Win32 菜单项 ID 映射为协议命令枚举；非命令项或非法 ID 返回 kNone。
protocol::InputMenuCommand CommandFromMenuId(UINT id) noexcept;

}  // namespace suzu::win::menu
