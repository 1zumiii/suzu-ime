#pragma once

namespace suzu::win::tip {

// 按着 Ctrl 期间，本线程有没有收到滚轮、点击或别的按键。滚轮不经过 TSF 的按键回调，
// 也查不到状态，只能看消息；有的宿主还会在 TSF 之前自己处理快捷键。
// 用本线程的 WH_GETMESSAGE 钩子，只在把切换键设成 Ctrl、且正按着 Ctrl 时装上。
class InputWatch {
 public:
  static void Start() noexcept;
  // 停用钩子，返回期间有没有别的输入。没在看时返回 false。
  static bool Stop() noexcept;
};

}  // namespace suzu::win::tip
