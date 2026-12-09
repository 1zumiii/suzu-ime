#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <msctf.h>

#include <atomic>
#include <string>

#include <suzu/win/protocol/messages.h>
#include <suzu/win/tip/host_adapter.h>

#include "candidate_window.h"
#include "ipc_session_client.h"
#include "key_flow.h"

namespace suzu::win::tip {

void DllAddRef() noexcept;
void DllRelease() noexcept;
long DllRefCount() noexcept;

class TextService final : public ITfTextInputProcessorEx,
                          public ITfKeyEventSink,
                          public ITfThreadMgrEventSink,
                          public ITfCompositionSink,
                          public ITfTextLayoutSink {
 public:
  TextService();
  ~TextService();

  // IUnknown
  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
  STDMETHODIMP_(ULONG) AddRef() override;
  STDMETHODIMP_(ULONG) Release() override;

  // ITfTextInputProcessor
  STDMETHODIMP Activate(ITfThreadMgr* thread_mgr, TfClientId client_id) override;
  STDMETHODIMP Deactivate() override;

  // ITfTextInputProcessorEx
  STDMETHODIMP ActivateEx(ITfThreadMgr* thread_mgr,
                          TfClientId client_id,
                          DWORD flags) override;

  // ITfKeyEventSink
  STDMETHODIMP OnSetFocus(BOOL foreground) override;
  STDMETHODIMP OnTestKeyDown(ITfContext* context,
                             WPARAM wparam,
                             LPARAM lparam,
                             BOOL* eaten) override;
  STDMETHODIMP OnKeyDown(ITfContext* context,
                         WPARAM wparam,
                         LPARAM lparam,
                         BOOL* eaten) override;
  STDMETHODIMP OnTestKeyUp(ITfContext* context,
                           WPARAM wparam,
                           LPARAM lparam,
                           BOOL* eaten) override;
  STDMETHODIMP OnKeyUp(ITfContext* context,
                       WPARAM wparam,
                       LPARAM lparam,
                       BOOL* eaten) override;
  STDMETHODIMP OnPreservedKey(ITfContext* context,
                              REFGUID rguid,
                              BOOL* eaten) override;

  // ITfThreadMgrEventSink
  STDMETHODIMP OnInitDocumentMgr(ITfDocumentMgr* dim) override;
  STDMETHODIMP OnUninitDocumentMgr(ITfDocumentMgr* dim) override;
  STDMETHODIMP OnSetFocus(ITfDocumentMgr* dim_focus,
                          ITfDocumentMgr* dim_prev_focus) override;
  STDMETHODIMP OnPushContext(ITfContext* context) override;
  STDMETHODIMP OnPopContext(ITfContext* context) override;

  // ITfCompositionSink
  STDMETHODIMP OnCompositionTerminated(TfEditCookie ec_write,
                                       ITfComposition* composition) override;

  // ITfTextLayoutSink
  STDMETHODIMP OnLayoutChange(ITfContext* context,
                              TfLayoutCode lcode,
                              ITfContextView* view) override;

  // Helpers invoked by internal edit sessions (never call IPC inside).
  void RepositionInEditSession(TfEditCookie ec,
                               ITfContext* context,
                               ITfContextView* view);
  void ApplySnapshotInEditSession(TfEditCookie ec,
                                  ITfContext* context,
                                  const protocol::SnapshotResponse& snap,
                                  RECT& out_anchor_rect);
  // Reads up to 64 UTF-16 code units before the caret and whether the focused
  // field is a password field (InputScope IS_PASSWORD / IS_NUMERIC_PASSWORD,
  // or a Win32 ES_PASSWORD edit). Never reads text from a password field.
  void ReadContextBeforeCursorInEditSession(TfEditCookie ec,
                                            ITfContext* context,
                                            std::string& out_utf8,
                                            bool& out_secure);

 private:
  bool AdviseSinks();
  void UnadviseSinks();
  void AdviseLayoutSink(ITfContext* context);
  void UnadviseLayoutSink();
  static bool IsValidAnchorRect(const RECT& rc) noexcept;
  static bool FallbackCaretRect(RECT& out_rect) noexcept;
  bool QueryCaretAnchor(ITfContext* context, RECT& out_rect);
  // Applies a snapshot to the document (edit session) and the candidate
  // window. An empty snapshot ends any composition we own.
  void ApplySnapshot(ITfContext* context,
                     const protocol::SnapshotResponse& snap);
  // Reads focus info in a read-only edit session. Returns false if the edit
  // session could not run; out_secure is then left as the Win32 check.
  bool ReadFocusInfo(ITfContext* context,
                     std::string& out_before,
                     bool& out_secure);
  void PushHostContext(ITfContext* context);
  // 服务掉线后重新连上（或被重新拉起）时：按服务端当前状态校正中英文镜像，
  // 重发光标前文，并在需要时放掉已经失效的组合。连接正常时只做一次不收发数据的存活检测。
  void RestoreServerSession(ITfContext* context, bool may_edit);
  void ResetInputState();
  void UpdateCandidateWindow(const protocol::SnapshotResponse& snap,
                             RECT anchor_rect);
  // 只放掉组合及其上下文的引用，不动文档。
  void DropCompositionRef() noexcept;
  // 在组合所在的上下文里清空并结束组合，然后放掉引用。焦点切换、失焦、停用时调用。
  void EndCompositionIfAny();
  // 当前焦点是否密码框。获得焦点时没读到字段类型的，在这里补读一次。
  bool IsSecureFocus(ITfContext* context);
  KeyStateInput BuildKeyStateForEvent(WPARAM wparam,
                                      LPARAM lparam,
                                      bool key_up) const noexcept;
  static bool IsWin32PasswordFocus() noexcept;
  static bool IsKeyboardDisabled(ITfContext* context) noexcept;
  static std::string CurrentHostAppId();

  std::atomic<ULONG> ref_count_{1};
  ITfThreadMgr* thread_mgr_ = nullptr;
  TfClientId client_id_ = TF_CLIENTID_NULL;
  DWORD thread_mgr_sink_cookie_ = TF_INVALID_COOKIE;
  bool key_sink_advised_ = false;
  ITfComposition* composition_ = nullptr;
  // composition_ 所在的上下文。组合只能用这个上下文的编辑会话修改。
  ITfContext* composition_context_ = nullptr;
  ITfContext* layout_context_ = nullptr;
  DWORD layout_sink_cookie_ = TF_INVALID_COOKIE;
  RECT last_valid_anchor_rect_{};
  bool has_valid_anchor_ = false;
  HostCapabilities host_caps_{};
  IpcSessionClient ipc_client_;
  CandidateWindow candidate_window_;
  KeyFlow key_flow_;
  bool focus_secure_ = false;
  // 是否已读到当前焦点的字段类型（读失败时为 false，按键时补读）。
  bool focus_info_known_ = false;
};

}  // namespace suzu::win::tip
