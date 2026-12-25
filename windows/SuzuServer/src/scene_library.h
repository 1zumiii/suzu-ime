#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <suzu/render/scene.h>
#include <suzu/render/scene_motion.h>
#include <suzu/render/scene_theme.h>

#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace suzu::win::tip {

// 一块场景画布：渲染器的几何缓存和像素缓冲都很大，用完放回 SceneLibrary 重复使用。
struct SceneCanvas {
  suzu::render::SceneRenderer renderer;
  suzu::render::SceneFrame frame;
  suzu::render::SceneMotionState motion;  // 换选动画进行到哪了
  std::vector<uint8_t> pixels;
};

// 场景主题的读取与缓存，跨绘制连接共用（候选窗每次隐藏都会断开连接）。
class SceneLibrary {
 public:
  struct Result {
    std::shared_ptr<const suzu::render::SceneTheme> theme;  // 空表示按普通样式画
    bool failed = false;  // 主题缺失或内容有误；theme 可能是上一次读成功的版本
  };
  // id 是不含扩展名的文件名。先找 user_dir\scenes，再找安装目录 share\scenes。
  // 主题或它引用的模型改动后自动重读。id 为空时释放全部缓存。
  Result Load(const std::wstring& user_dir, const std::string& id);

  // 引擎能不能用这份主题，模型从 user_dir\scenes 和安装目录里找。不能用时 error 说明在哪一项。
  static bool Check(const std::wstring& user_dir, const std::string& json, std::string& error);

  // 设置页正在编辑、还没写进文件的主题：id 相同时用它代替文件。id 为空表示取消。
  void SetDraft(const std::string& id, const std::string& json);

  std::unique_ptr<SceneCanvas> Borrow();
  void Return(std::unique_ptr<SceneCanvas> canvas);

 private:
  using Stamp = std::pair<std::wstring, ULONGLONG>;  // 路径与修改时间，0 表示不存在
  void Read(const std::wstring& user_dir, const std::string& id);

  std::mutex mu_;
  std::wstring user_dir_;
  std::string id_;
  std::string draft_id_, draft_;
  bool stale_ = false;
  Result current_;
  std::vector<Stamp> files_;
  ULONGLONG checked_ms_ = 0;
  std::vector<std::unique_ptr<SceneCanvas>> idle_;
};

}  // namespace suzu::win::tip
