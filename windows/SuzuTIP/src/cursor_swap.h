#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace suzu::win::tip {

// 光标换词：不在打字时，用户把光标移到已输入的文字上，列出可替换的同音词，
// 按数字键替换。查词和打分在核心里（suzu_core_cursor_swap），这里只管：
//   - 设置开关（suzu_fix/cursor_swap，默认开）；
//   - 在后台线程用专用连接向服务发请求（耗时可达数百毫秒，不能占宿主 UI 线程）；
//   - 码位与 UTF-16 之间的换算。
// 与宿主文字的读写在 text_service.cpp（编辑会话里做）。

// 设置里的开关。读 %LOCALAPPDATA%\Suzu\rime\suzu_settings.yaml，约 1 秒内缓存。读不到按默认（开）。
bool IsCursorSwapEnabled() noexcept;

struct SwapOption {
  int start = 0;  // 相对请求文字的码位下标，[start, end)
  int end = 0;
  bool scored = false;
  std::string text;  // 替换成的词（UTF-8）
};

// 一次后台请求。由发起者和线程共同持有（shared_ptr）。UI 线程轮询 done，不阻塞。
struct SwapJob {
  std::string text;      // 光标附近的文字（UTF-8）
  uint32_t cursor = 0;   // 光标在 text 中的位置（码位数）
  std::atomic<bool> done{false};
  std::atomic<bool> abandoned{false};  // 发起者已不再要结果
  bool ok = false;                     // done 之后才可读
  std::string lines;                   // done 之后才可读
};

// 启动后台线程发请求。线程持有本 DLL 的一个引用，跑完才释放，DLL 不会中途被卸载。
// 失败（建不了线程）返回 false。
bool StartSwapJob(const std::shared_ptr<SwapJob>& job);

// 解析核心返回的多行文本（“起点\t终点\t分差\t词”）。格式不对的行丢掉。
std::vector<SwapOption> ParseSwapLines(const std::string& lines);

// --- 码位与 UTF-16 ---

// UTF-16 转码位序列。孤立的代理项按 U+FFFD。
std::vector<char32_t> ToScalars(const std::wstring& utf16);
std::string ScalarsToUtf8(const std::vector<char32_t>& scalars);
std::wstring ScalarsToWide(const std::vector<char32_t>& scalars, size_t begin, size_t end);
std::wstring Utf8ToWideStr(const std::string& utf8);
// scalars[begin, end) 占多少个 UTF-16 单元。
int Utf16Units(const std::vector<char32_t>& scalars, size_t begin, size_t end) noexcept;
// 码位是否常用汉字（光标换词只在汉字上出候选）。
bool IsHan(char32_t c) noexcept;

}  // namespace suzu::win::tip
