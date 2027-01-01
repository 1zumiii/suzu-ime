#pragma once
#include <msctf.h>

#include "candidate_window.h"

namespace suzu::win::tip {

// 候选框的总入口。每次显示前先通过 TSF 的 ITfUIElementMgr 问宿主由谁来画：
// 宿主要自己画（全屏游戏等）就只把候选词交给它，否则用我们自己的 CandidateWindow。
class CandidateUi {
 public:
  CandidateUi() = default;
  ~CandidateUi() { Destroy(); }
  CandidateUi(const CandidateUi&) = delete;
  CandidateUi& operator=(const CandidateUi&) = delete;

  void Attach(ITfThreadMgr* thread_mgr, bool sandboxed);
  void Update(const protocol::SnapshotResponse&, const RECT&, bool has_anchor = true);
  void ShowModeToast(bool ascii_mode, const RECT&, bool has_anchor = true);
  void ShowVoice(const RECT&);
  void Reposition(const RECT&);
  void Hide();
  void Destroy();  // 同时与线程管理器脱钩
  bool Showing() const noexcept { return element_ != nullptr || window_.Showing(); }

 private:
  class Element;
  // 登记界面元素。返回是否由我们自己显示；宿主不支持时也由我们显示。
  bool Begin(const protocol::SnapshotResponse&, bool toast);
  void End();
  void SetShown(bool show);  // 宿主中途改主意
  void Draw();
  void FollowHost();  // 沙盒应用里让候选框归应用窗口所有

  CandidateWindow window_;
  ITfThreadMgr* thread_mgr_ = nullptr;
  ITfUIElementMgr* mgr_ = nullptr;
  Element* element_ = nullptr;
  DWORD id_ = 0;
  bool shown_ = true;
  bool sandboxed_ = false;
  protocol::SnapshotResponse snapshot_;
  RECT anchor_{};
  bool has_anchor_ = false;
};

}  // namespace suzu::win::tip
