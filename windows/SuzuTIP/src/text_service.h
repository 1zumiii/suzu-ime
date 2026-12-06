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

namespace suzu::win::tip {

void DllAddRef() noexcept;
void DllRelease() noexcept;
long DllRefCount() noexcept;

class TextService final : public ITfTextInputProcessorEx,
                          public ITfKeyEventSink,
                          public ITfThreadMgrEventSink,
                          public ITfCompositionSink {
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

  // Helpers invoked by internal edit sessions (never call IPC inside).
  void ApplySnapshotInEditSession(TfEditCookie ec,
                                  ITfContext* context,
                                  const protocol::SnapshotResponse& snap,
                                  RECT& out_anchor_rect);
  void ReadContextBeforeCursorInEditSession(TfEditCookie ec,
                                            ITfContext* context,
                                            std::string& out_utf8,
                                            bool& out_secure);

 private:
  bool AdviseSinks();
  void UnadviseSinks();
  void TerminateCompositionSync(ITfContext* context);
  void SyncHostContextFromFocused(ITfContext* context);
  static bool IsSecureFocus(ITfContext* context) noexcept;
  static std::string CurrentHostAppId();

  std::atomic<ULONG> ref_count_{1};
  ITfThreadMgr* thread_mgr_ = nullptr;
  TfClientId client_id_ = TF_CLIENTID_NULL;
  DWORD thread_mgr_sink_cookie_ = TF_INVALID_COOKIE;
  bool key_sink_advised_ = false;
  ITfComposition* composition_ = nullptr;
  HostCapabilities host_caps_{};
  IpcSessionClient ipc_client_;
  CandidateWindow candidate_window_;
  bool composing_ = false;
  bool has_pending_snapshot_ = false;
  protocol::SnapshotResponse pending_snapshot_;
};

}  // namespace suzu::win::tip
