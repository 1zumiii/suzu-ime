#include "text_service.h"

#include <algorithm>
#include <filesystem>
#include <new>
#include <string>

#include <suzu/win/transport/pipe_endpoint.h>

#include "key_translator.h"

namespace suzu::win::tip {

namespace {

// Edit session for applying a pre-fetched SnapshotResponse into TSF.
// Strictly never performs IPC while holding the TSF edit lock.
class ApplySnapshotEditSession final : public ITfEditSession {
 public:
  ApplySnapshotEditSession(TextService* owner,
                           ITfContext* context,
                           const protocol::SnapshotResponse& snapshot,
                           RECT& out_anchor)
      : owner_(owner),
        context_(context),
        snapshot_(snapshot),
        out_anchor_(out_anchor) {
    owner_->AddRef();
    context_->AddRef();
  }

  ~ApplySnapshotEditSession() {
    context_->Release();
    owner_->Release();
  }

  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    if (ppv == nullptr) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) ||
        IsEqualIID(riid, IID_ITfEditSession)) {
      *ppv = static_cast<ITfEditSession*>(this);
      AddRef();
      return S_OK;
    }
    return E_NOINTERFACE;
  }

  STDMETHODIMP_(ULONG) AddRef() override {
    return ref_count_.fetch_add(1, std::memory_order_relaxed) + 1;
  }

  STDMETHODIMP_(ULONG) Release() override {
    const ULONG rem = ref_count_.fetch_sub(1, std::memory_order_acq_rel) - 1;
    if (rem == 0) delete this;
    return rem;
  }

  STDMETHODIMP DoEditSession(TfEditCookie ec) override {
    try {
      owner_->ApplySnapshotInEditSession(ec, context_, snapshot_, out_anchor_);
      return S_OK;
    } catch (...) {
      return E_FAIL;
    }
  }

 private:
  std::atomic<ULONG> ref_count_{1};
  TextService* owner_;
  ITfContext* context_;
  protocol::SnapshotResponse snapshot_;
  RECT& out_anchor_;
};

// Read-only edit session to read up to 64 UTF-16 code units before the cursor.
class ReadContextEditSession final : public ITfEditSession {
 public:
  ReadContextEditSession(TextService* owner,
                         ITfContext* context,
                         std::string& out_utf8,
                         bool& out_secure)
      : owner_(owner),
        context_(context),
        out_utf8_(out_utf8),
        out_secure_(out_secure) {
    owner_->AddRef();
    context_->AddRef();
  }

  ~ReadContextEditSession() {
    context_->Release();
    owner_->Release();
  }

  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    if (ppv == nullptr) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) ||
        IsEqualIID(riid, IID_ITfEditSession)) {
      *ppv = static_cast<ITfEditSession*>(this);
      AddRef();
      return S_OK;
    }
    return E_NOINTERFACE;
  }

  STDMETHODIMP_(ULONG) AddRef() override {
    return ref_count_.fetch_add(1, std::memory_order_relaxed) + 1;
  }

  STDMETHODIMP_(ULONG) Release() override {
    const ULONG rem = ref_count_.fetch_sub(1, std::memory_order_acq_rel) - 1;
    if (rem == 0) delete this;
    return rem;
  }

  STDMETHODIMP DoEditSession(TfEditCookie ec) override {
    try {
      owner_->ReadContextBeforeCursorInEditSession(ec, context_, out_utf8_,
                                                   out_secure_);
      return S_OK;
    } catch (...) {
      return E_FAIL;
    }
  }

 private:
  std::atomic<ULONG> ref_count_{1};
  TextService* owner_;
  ITfContext* context_;
  std::string& out_utf8_;
  bool& out_secure_;
};

KeyStateInput BuildKeyState(WPARAM wparam, bool key_up) noexcept {
  KeyStateInput in;
  in.vk = static_cast<uint32_t>(wparam);
  in.shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
  in.ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
  in.alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
  in.caps_lock = (GetKeyState(VK_CAPITAL) & 0x0001) != 0;
  in.key_up = key_up;
  return in;
}

}  // namespace

HostCapabilities ProbeHostCapabilities(uint32_t tsf_activate_flags) noexcept {
  HostCapabilities caps;
#ifdef TF_TMF_IMMERSIVEMODE
  if ((tsf_activate_flags & TF_TMF_IMMERSIVEMODE) != 0) {
    caps.kind = HostKind::kImmersiveRestricted;
    caps.can_connect_desktop_pipe = false;
    caps.can_show_floating_window = false;
    return caps;
  }
#else
  (void)tsf_activate_flags;
#endif
  caps.kind = HostKind::kDesktop;
  caps.can_connect_desktop_pipe = true;
  caps.can_show_floating_window = true;
  return caps;
}

TextService::TextService() { DllAddRef(); }

TextService::~TextService() {
  Deactivate();
  DllRelease();
}

STDMETHODIMP TextService::QueryInterface(REFIID riid, void** ppv) {
  if (ppv == nullptr) return E_POINTER;
  *ppv = nullptr;
  try {
    if (IsEqualIID(riid, IID_IUnknown) ||
        IsEqualIID(riid, IID_ITfTextInputProcessor) ||
        IsEqualIID(riid, IID_ITfTextInputProcessorEx)) {
      *ppv = static_cast<ITfTextInputProcessorEx*>(this);
    } else if (IsEqualIID(riid, IID_ITfKeyEventSink)) {
      *ppv = static_cast<ITfKeyEventSink*>(this);
    } else if (IsEqualIID(riid, IID_ITfThreadMgrEventSink)) {
      *ppv = static_cast<ITfThreadMgrEventSink*>(this);
    } else if (IsEqualIID(riid, IID_ITfCompositionSink)) {
      *ppv = static_cast<ITfCompositionSink*>(this);
    } else {
      return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

STDMETHODIMP_(ULONG) TextService::AddRef() {
  return ref_count_.fetch_add(1, std::memory_order_relaxed) + 1;
}

STDMETHODIMP_(ULONG) TextService::Release() {
  const ULONG remaining =
      ref_count_.fetch_sub(1, std::memory_order_acq_rel) - 1;
  if (remaining == 0) {
    delete this;
  }
  return remaining;
}

STDMETHODIMP TextService::Activate(ITfThreadMgr* thread_mgr,
                                   TfClientId client_id) {
  return ActivateEx(thread_mgr, client_id, 0);
}

STDMETHODIMP TextService::ActivateEx(ITfThreadMgr* thread_mgr,
                                     TfClientId client_id,
                                     DWORD flags) {
  if (thread_mgr == nullptr) return E_INVALIDARG;
  try {
    Deactivate();
    thread_mgr_ = thread_mgr;
    thread_mgr_->AddRef();
    client_id_ = client_id;
    host_caps_ = ProbeHostCapabilities(static_cast<uint32_t>(flags));
    if (!AdviseSinks()) {
      Deactivate();
      return E_FAIL;
    }
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

STDMETHODIMP TextService::Deactivate() {
  try {
    UnadviseSinks();
    if (composition_ != nullptr) {
      composition_->Release();
      composition_ = nullptr;
    }
    composing_ = false;
    has_pending_snapshot_ = false;
    candidate_window_.Destroy();
    // Drop idle pipe connection on deactivate so inactive hosts don't hold slots.
    ipc_client_.AdvanceFocusGeneration();
    ipc_client_.Disconnect();
    if (thread_mgr_ != nullptr) {
      thread_mgr_->Release();
      thread_mgr_ = nullptr;
    }
    client_id_ = TF_CLIENTID_NULL;
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

bool TextService::AdviseSinks() {
  if (thread_mgr_ == nullptr) return false;

  ITfSource* source = nullptr;
  if (SUCCEEDED(thread_mgr_->QueryInterface(IID_ITfSource,
                                            reinterpret_cast<void**>(&source))) &&
      source != nullptr) {
    source->AdviseSink(IID_ITfThreadMgrEventSink,
                       static_cast<ITfThreadMgrEventSink*>(this),
                       &thread_mgr_sink_cookie_);
    source->Release();
  }

  ITfKeystrokeMgr* ks = nullptr;
  if (SUCCEEDED(thread_mgr_->QueryInterface(IID_ITfKeystrokeMgr,
                                            reinterpret_cast<void**>(&ks))) &&
      ks != nullptr) {
    if (SUCCEEDED(ks->AdviseKeyEventSink(client_id_,
                                         static_cast<ITfKeyEventSink*>(this),
                                         TRUE))) {
      key_sink_advised_ = true;
    }
    ks->Release();
  }
  return key_sink_advised_;
}

void TextService::UnadviseSinks() {
  if (thread_mgr_ == nullptr) return;

  if (key_sink_advised_) {
    ITfKeystrokeMgr* ks = nullptr;
    if (SUCCEEDED(thread_mgr_->QueryInterface(IID_ITfKeystrokeMgr,
                                              reinterpret_cast<void**>(&ks))) &&
        ks != nullptr) {
      ks->UnadviseKeyEventSink(client_id_);
      ks->Release();
    }
    key_sink_advised_ = false;
  }

  if (thread_mgr_sink_cookie_ != TF_INVALID_COOKIE) {
    ITfSource* source = nullptr;
    if (SUCCEEDED(thread_mgr_->QueryInterface(IID_ITfSource,
                                              reinterpret_cast<void**>(&source))) &&
        source != nullptr) {
      source->UnadviseSink(thread_mgr_sink_cookie_);
      source->Release();
    }
    thread_mgr_sink_cookie_ = TF_INVALID_COOKIE;
  }
}

bool TextService::IsSecureFocus(ITfContext* context) noexcept {
  if (context != nullptr) {
    TF_STATUS st{};
    if (SUCCEEDED(context->GetStatus(&st)) &&
        (st.dwStaticFlags & TS_SS_NOHIDDENTEXT) != 0) {
      return true;
    }
  }
  HWND focused = GetFocus();
  if (focused != nullptr) {
    const LONG style = GetWindowLongW(focused, GWL_STYLE);
    if ((style & ES_PASSWORD) != 0) {
      return true;
    }
  }
  return false;
}

std::string TextService::CurrentHostAppId() {
  wchar_t buf[MAX_PATH * 4]{};
  DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
  if (n == 0 || n >= std::size(buf)) {
    return "unknown.exe";
  }
  std::wstring name = std::filesystem::path(buf).filename().wstring();
  std::string utf8;
  if (!transport::WideToUtf8(name, utf8)) {
    return "unknown.exe";
  }
  return utf8;
}

STDMETHODIMP TextService::OnSetFocus(BOOL foreground) {
  try {
    if (!foreground) {
      candidate_window_.Hide();
      ipc_client_.AdvanceFocusGeneration();
      protocol::SnapshotResponse dummy;
      ipc_client_.Deactivate(dummy);
      ipc_client_.Disconnect();
      composing_ = false;
      has_pending_snapshot_ = false;
    }
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

STDMETHODIMP TextService::OnTestKeyDown(ITfContext* context,
                                        WPARAM wparam,
                                        LPARAM /*lparam*/,
                                        BOOL* eaten) {
  if (eaten == nullptr) return E_POINTER;
  *eaten = FALSE;
  try {
    if (!host_caps_.can_connect_desktop_pipe || context == nullptr) {
      return S_OK;
    }
    const KeyStateInput ks = BuildKeyState(wparam, false);
    if (!composing_ && (ks.ctrl || ks.alt)) {
      return S_OK;
    }
    const TranslatedKey tk = TranslateVirtualKey(ks);
    if (!tk.valid) {
      return S_OK;
    }

    // Query SuzuServer outside any TSF edit lock and cache the snapshot for OnKeyDown.
    protocol::SnapshotResponse snap;
    if (!ipc_client_.ProcessKey(tk.keycode, tk.modifiers, snap)) {
      candidate_window_.Hide();
      composing_ = false;
      has_pending_snapshot_ = false;
      return S_OK;
    }

    if (snap.handled) {
      pending_snapshot_ = std::move(snap);
      has_pending_snapshot_ = true;
      *eaten = TRUE;
    }
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

STDMETHODIMP TextService::OnKeyDown(ITfContext* context,
                                    WPARAM wparam,
                                    LPARAM lparam,
                                    BOOL* eaten) {
  if (eaten == nullptr) return E_POINTER;
  *eaten = FALSE;
  try {
    if (!host_caps_.can_connect_desktop_pipe || context == nullptr) {
      return S_OK;
    }

    protocol::SnapshotResponse snap;
    if (has_pending_snapshot_) {
      snap = std::move(pending_snapshot_);
      has_pending_snapshot_ = false;
    } else {
      const KeyStateInput ks = BuildKeyState(wparam, false);
      const TranslatedKey tk = TranslateVirtualKey(ks);
      if (!tk.valid || !ipc_client_.ProcessKey(tk.keycode, tk.modifiers, snap)) {
        return S_OK;
      }
      if (!snap.handled) {
        return S_OK;
      }
    }

    (void)lparam;
    *eaten = TRUE;
    composing_ = snap.composing;

    RECT anchor_rect{};
    auto* session =
        new (std::nothrow) ApplySnapshotEditSession(this, context, snap, anchor_rect);
    if (session != nullptr) {
      HRESULT hr_session = S_OK;
      context->RequestEditSession(client_id_, session,
                                  TF_ES_SYNC | TF_ES_READWRITE, &hr_session);
      session->Release();
    }

    if (host_caps_.can_show_floating_window) {
      if (snap.candidates.empty() && snap.preedit.empty()) {
        candidate_window_.Hide();
      } else {
        candidate_window_.Update(snap, anchor_rect);
      }
    }

    if (!snap.commit_text.empty()) {
      SyncHostContextFromFocused(context);
    }
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

STDMETHODIMP TextService::OnTestKeyUp(ITfContext* /*context*/,
                                      WPARAM /*wparam*/,
                                      LPARAM /*lparam*/,
                                      BOOL* eaten) {
  if (eaten == nullptr) return E_POINTER;
  *eaten = FALSE;
  return S_OK;
}

STDMETHODIMP TextService::OnKeyUp(ITfContext* /*context*/,
                                  WPARAM /*wparam*/,
                                  LPARAM /*lparam*/,
                                  BOOL* eaten) {
  if (eaten == nullptr) return E_POINTER;
  *eaten = FALSE;
  return S_OK;
}

STDMETHODIMP TextService::OnPreservedKey(ITfContext* /*context*/,
                                         REFGUID /*rguid*/,
                                         BOOL* eaten) {
  if (eaten == nullptr) return E_POINTER;
  *eaten = FALSE;
  return S_OK;
}

STDMETHODIMP TextService::OnInitDocumentMgr(ITfDocumentMgr* /*dim*/) {
  return S_OK;
}

STDMETHODIMP TextService::OnUninitDocumentMgr(ITfDocumentMgr* /*dim*/) {
  return S_OK;
}

STDMETHODIMP TextService::OnSetFocus(ITfDocumentMgr* dim_focus,
                                     ITfDocumentMgr* /*dim_prev_focus*/) {
  try {
    candidate_window_.Hide();
    has_pending_snapshot_ = false;
    composing_ = false;
    ipc_client_.AdvanceFocusGeneration();

    if (dim_focus == nullptr || !host_caps_.can_connect_desktop_pipe) {
      protocol::SnapshotResponse dummy;
      ipc_client_.Deactivate(dummy);
      ipc_client_.Disconnect();
      return S_OK;
    }

    ITfContext* context = nullptr;
    if (FAILED(dim_focus->GetTop(&context)) || context == nullptr) {
      return S_OK;
    }

    const bool secure = IsSecureFocus(context);
    protocol::SnapshotResponse snap;
    if (ipc_client_.Activate(CurrentHostAppId(), secure, snap)) {
      if (!secure) {
        SyncHostContextFromFocused(context);
      }
    }
    context->Release();
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

STDMETHODIMP TextService::OnPushContext(ITfContext* /*context*/) { return S_OK; }

STDMETHODIMP TextService::OnPopContext(ITfContext* /*context*/) { return S_OK; }

STDMETHODIMP TextService::OnCompositionTerminated(
    TfEditCookie /*ec_write*/,
    ITfComposition* composition) {
  try {
    if (composition_ != nullptr && composition_ == composition) {
      composition_->Release();
      composition_ = nullptr;
    }
    composing_ = false;
    candidate_window_.Hide();
    return S_OK;
  } catch (...) {
    return E_FAIL;
  }
}

void TextService::ApplySnapshotInEditSession(
    TfEditCookie ec,
    ITfContext* context,
    const protocol::SnapshotResponse& snap,
    RECT& out_anchor_rect) {
  out_anchor_rect = RECT{100, 100, 100, 120};
  if (context == nullptr) return;

  ITfInsertAtSelection* insert_sel = nullptr;
  ITfContextComposition* ctx_comp = nullptr;
  context->QueryInterface(IID_ITfInsertAtSelection,
                          reinterpret_cast<void**>(&insert_sel));
  context->QueryInterface(IID_ITfContextComposition,
                          reinterpret_cast<void**>(&ctx_comp));

  // 1. Commit text if present.
  if (!snap.commit_text.empty()) {
    std::wstring commit_w;
    transport::Utf8ToWide(snap.commit_text, commit_w);
    if (composition_ != nullptr) {
      ITfRange* range = nullptr;
      if (SUCCEEDED(composition_->GetRange(&range)) && range != nullptr) {
        range->SetText(ec, 0, commit_w.c_str(),
                       static_cast<LONG>(commit_w.size()));
        range->Collapse(ec, TF_ANCHOR_END);
        TF_SELECTION sel{};
        sel.range = range;
        sel.style.ase = TF_AE_NONE;
        sel.style.fInterimChar = FALSE;
        context->SetSelection(ec, 1, &sel);
        range->Release();
      }
      composition_->EndComposition(ec);
      composition_->Release();
      composition_ = nullptr;
    } else if (insert_sel != nullptr) {
      ITfRange* inserted = nullptr;
      if (SUCCEEDED(insert_sel->InsertTextAtSelection(
              ec, 0, commit_w.c_str(), static_cast<LONG>(commit_w.size()),
              &inserted)) &&
          inserted != nullptr) {
        inserted->Collapse(ec, TF_ANCHOR_END);
        TF_SELECTION sel{};
        sel.range = inserted;
        sel.style.ase = TF_AE_NONE;
        sel.style.fInterimChar = FALSE;
        context->SetSelection(ec, 1, &sel);
        inserted->Release();
      }
    }
  }

  // 2. Update or clear preedit composition.
  std::wstring preedit_w;
  transport::Utf8ToWide(snap.preedit, preedit_w);
  ITfRange* caret_range = nullptr;

  if (!preedit_w.empty()) {
    if (composition_ == nullptr && insert_sel != nullptr &&
        ctx_comp != nullptr) {
      ITfRange* range = nullptr;
      if (SUCCEEDED(insert_sel->InsertTextAtSelection(
              ec, TF_IAS_QUERYONLY, nullptr, 0, &range)) &&
          range != nullptr) {
        ctx_comp->StartComposition(
            ec, range, static_cast<ITfCompositionSink*>(this), &composition_);
        range->Release();
      }
    }
    if (composition_ != nullptr) {
      ITfRange* range = nullptr;
      if (SUCCEEDED(composition_->GetRange(&range)) && range != nullptr) {
        range->SetText(ec, 0, preedit_w.c_str(),
                       static_cast<LONG>(preedit_w.size()));
        ITfRange* caret = nullptr;
        if (SUCCEEDED(range->Clone(&caret)) && caret != nullptr) {
          caret->Collapse(ec, TF_ANCHOR_START);
          LONG shifted = 0;
          const LONG target_pos = std::clamp<LONG>(
              static_cast<LONG>(snap.preedit_caret), 0,
              static_cast<LONG>(preedit_w.size()));
          caret->ShiftStart(ec, target_pos, &shifted, nullptr);
          caret->Collapse(ec, TF_ANCHOR_START);
          TF_SELECTION sel{};
          sel.range = caret;
          sel.style.ase = TF_AE_NONE;
          sel.style.fInterimChar = FALSE;
          context->SetSelection(ec, 1, &sel);
          caret_range = caret;
        }
        range->Release();
      }
    }
  } else if (composition_ != nullptr) {
    ITfRange* range = nullptr;
    if (SUCCEEDED(composition_->GetRange(&range)) && range != nullptr) {
      range->SetText(ec, 0, L"", 0);
      range->Release();
    }
    composition_->EndComposition(ec);
    composition_->Release();
    composition_ = nullptr;
  }

  // 3. Query caret screen rect for candidate window positioning.
  ITfContextView* view = nullptr;
  if (caret_range != nullptr && SUCCEEDED(context->GetActiveView(&view)) &&
      view != nullptr) {
    RECT rc{};
    BOOL clipped = FALSE;
    if (SUCCEEDED(view->GetTextExt(ec, caret_range, &rc, &clipped))) {
      out_anchor_rect = rc;
    }
    view->Release();
  }
  if (caret_range != nullptr) {
    caret_range->Release();
  }
  if (ctx_comp != nullptr) ctx_comp->Release();
  if (insert_sel != nullptr) insert_sel->Release();
}

void TextService::ReadContextBeforeCursorInEditSession(
    TfEditCookie ec,
    ITfContext* context,
    std::string& out_utf8,
    bool& out_secure) {
  out_utf8.clear();
  out_secure = IsSecureFocus(context);
  if (out_secure || context == nullptr) {
    return;
  }

  TF_SELECTION sel{};
  ULONG fetched = 0;
  if (FAILED(context->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel,
                                   &fetched)) ||
      fetched == 0 || sel.range == nullptr) {
    return;
  }

  ITfRange* before = nullptr;
  if (SUCCEEDED(sel.range->Clone(&before)) && before != nullptr) {
    before->Collapse(ec, TF_ANCHOR_START);
    LONG shifted = 0;
    before->ShiftStart(ec, -64, &shifted, nullptr);
    wchar_t buf[65]{};
    ULONG got = 0;
    if (SUCCEEDED(before->GetText(ec, 0, buf, 64, &got)) && got > 0) {
      transport::WideToUtf8(std::wstring_view(buf, got), out_utf8);
    }
    before->Release();
  }
  sel.range->Release();
}

void TextService::SyncHostContextFromFocused(ITfContext* context) {
  if (context == nullptr || !ipc_client_.IsConnected()) {
    return;
  }
  std::string before_utf8;
  bool secure = false;
  auto* session = new (std::nothrow)
      ReadContextEditSession(this, context, before_utf8, secure);
  if (session == nullptr) return;
  HRESULT hr_session = S_OK;
  context->RequestEditSession(client_id_, session, TF_ES_SYNC | TF_ES_READ,
                              &hr_session);
  session->Release();

  // Push host context OUTSIDE the TSF edit lock (SUZU_CONTEXT_TSF = 3).
  ipc_client_.SetHostContext(secure ? 0 : 3, secure,
                             secure ? std::string() : before_utf8);
}

void TextService::TerminateCompositionSync(ITfContext* /*context*/) {
  if (composition_ != nullptr) {
    composition_->Release();
    composition_ = nullptr;
  }
  composing_ = false;
}

}  // namespace suzu::win::tip
