#include "candidate_ui.h"

#include <algorithm>
#include <atomic>
#include <new>
#include <string>
#include <utility>
#include <vector>

#include <suzu/win/transport/pipe_endpoint.h>

namespace suzu::win::tip {

namespace {
// {8E4A6D53-9F72-4C6B-9E8F-3C2A1B5E7D03} 候选列表，{…7D04} 中/英提示
constexpr GUID kCandidateElement = {
    0x8e4a6d53, 0x9f72, 0x4c6b, {0x9e, 0x8f, 0x3c, 0x2a, 0x1b, 0x5e, 0x7d, 0x03}};
constexpr GUID kToastElement = {
    0x8e4a6d53, 0x9f72, 0x4c6b, {0x9e, 0x8f, 0x3c, 0x2a, 0x1b, 0x5e, 0x7d, 0x04}};
}  // namespace

// 交给宿主的界面元素。宿主可能在结束后还留着引用，所以候选词自己存一份，ui_ 在结束时清空。
// 服务一次只给一页候选，这里就报成一页，翻页仍由按键完成。
class CandidateUi::Element final : public ITfCandidateListUIElement {
 public:
  Element(CandidateUi* ui, bool toast) : ui_(ui), toast_(toast) {}

  void Set(const protocol::SnapshotResponse& snap) {
    std::vector<std::wstring> items;
    for (const auto& c : snap.candidates) {
      std::wstring text;
      transport::Utf8ToWide(c.text, text);
      items.push_back(std::move(text));
    }
    items_ = std::move(items);
    selected_ = snap.highlighted > 0 ? static_cast<UINT>(snap.highlighted) : 0;
  }
  void Detach() noexcept { ui_ = nullptr; }

  STDMETHODIMP QueryInterface(REFIID riid, void** out) override {
    if (out == nullptr) return E_POINTER;
    *out = nullptr;
    // 提示框不是候选列表，不让宿主按列表去读。
    if (!IsEqualIID(riid, IID_IUnknown) && !IsEqualIID(riid, IID_ITfUIElement) &&
        (toast_ || !IsEqualIID(riid, IID_ITfCandidateListUIElement))) {
      return E_NOINTERFACE;
    }
    *out = static_cast<ITfCandidateListUIElement*>(this);
    AddRef();
    return S_OK;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++ref_; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG left = --ref_;
    if (left == 0) delete this;
    return left;
  }

  STDMETHODIMP GetDescription(BSTR* out) override {
    return CopyString(toast_ ? L"Suzu 中英状态" : L"Suzu 候选词", out);
  }
  STDMETHODIMP GetGUID(GUID* out) override {
    if (out == nullptr) return E_POINTER;
    *out = toast_ ? kToastElement : kCandidateElement;
    return S_OK;
  }
  STDMETHODIMP Show(BOOL show) override {
    try {
      if (ui_ != nullptr) ui_->SetShown(show != FALSE);
      return S_OK;
    } catch (...) {
      return E_FAIL;
    }
  }
  STDMETHODIMP IsShown(BOOL* out) override {
    if (out == nullptr) return E_POINTER;
    *out = ui_ != nullptr && ui_->shown_;
    return S_OK;
  }

  STDMETHODIMP GetUpdatedFlags(DWORD* out) override {
    if (out == nullptr) return E_POINTER;
    *out = TF_CLUIE_DOCUMENTMGR | TF_CLUIE_COUNT | TF_CLUIE_SELECTION | TF_CLUIE_STRING |
           TF_CLUIE_PAGEINDEX | TF_CLUIE_CURRENTPAGE;
    return S_OK;
  }
  STDMETHODIMP GetDocumentMgr(ITfDocumentMgr** out) override {
    if (out == nullptr) return E_POINTER;
    *out = nullptr;
    return ui_ != nullptr && ui_->thread_mgr_ != nullptr ? ui_->thread_mgr_->GetFocus(out) : E_FAIL;
  }
  STDMETHODIMP GetCount(UINT* out) override {
    if (out == nullptr) return E_POINTER;
    *out = static_cast<UINT>(items_.size());
    return S_OK;
  }
  STDMETHODIMP GetSelection(UINT* out) override {
    if (out == nullptr) return E_POINTER;
    *out = selected_;
    return S_OK;
  }
  STDMETHODIMP GetString(UINT index, BSTR* out) override {
    if (out == nullptr) return E_POINTER;
    *out = nullptr;
    return index < items_.size() ? CopyString(items_[index].c_str(), out) : E_INVALIDARG;
  }
  STDMETHODIMP GetPageIndex(UINT* index, UINT size, UINT* pages) override {
    if (pages == nullptr) return E_POINTER;
    *pages = 1;
    if (index != nullptr && size > 0) index[0] = 0;
    return S_OK;
  }
  STDMETHODIMP SetPageIndex(UINT*, UINT) override { return E_NOTIMPL; }
  STDMETHODIMP GetCurrentPage(UINT* out) override {
    if (out == nullptr) return E_POINTER;
    *out = 0;
    return S_OK;
  }

 private:
  static HRESULT CopyString(const wchar_t* text, BSTR* out) {
    if (out == nullptr) return E_POINTER;
    *out = SysAllocString(text);
    return *out != nullptr ? S_OK : E_OUTOFMEMORY;
  }

  std::atomic<ULONG> ref_{1};
  CandidateUi* ui_;
  const bool toast_;
  std::vector<std::wstring> items_;
  UINT selected_ = 0;
};

void CandidateUi::Attach(ITfThreadMgr* thread_mgr, bool sandboxed) {
  Destroy();
  sandboxed_ = sandboxed;
  thread_mgr_ = thread_mgr;
  thread_mgr_->AddRef();
  if (FAILED(thread_mgr->QueryInterface(IID_ITfUIElementMgr, reinterpret_cast<void**>(&mgr_)))) mgr_ = nullptr;
}

bool CandidateUi::Begin(const protocol::SnapshotResponse& snap, bool toast) {
  shown_ = true;
  if (mgr_ == nullptr) return true;
  auto* element = new (std::nothrow) Element(this, toast);
  if (element == nullptr) return true;
  element->Set(snap);  // 有的宿主在 BeginUIElement 里就来读
  BOOL show = TRUE;
  DWORD id = 0;
  if (FAILED(mgr_->BeginUIElement(element, &show, &id))) {
    element->Detach();
    element->Release();
    return true;
  }
  element_ = element;
  id_ = id;
  shown_ = show != FALSE;
  return shown_;
}

void CandidateUi::End() {
  // 先清空成员：EndUIElement 会回调宿主，宿主可能再调回来。
  Element* element = std::exchange(element_, nullptr);
  if (element == nullptr) return;
  element->Detach();
  mgr_->EndUIElement(id_);
  element->Release();
}

// 开始菜单搜索框、UWP 应用的窗口层级可能高于普通置顶窗口，候选框归它所有才显示得出来。
// 取窗口的顺序照微软的输入法要求：ITfContextView::GetWnd，没有再用 GetFocus。
void CandidateUi::FollowHost() {
  if (!sandboxed_ || thread_mgr_ == nullptr) return;
  HWND host = nullptr;
  ITfDocumentMgr* dim = nullptr;
  ITfContext* context = nullptr;
  ITfContextView* view = nullptr;
  if (SUCCEEDED(thread_mgr_->GetFocus(&dim)) && dim != nullptr) {
    if (SUCCEEDED(dim->GetTop(&context)) && context != nullptr) {
      if (SUCCEEDED(context->GetActiveView(&view)) && view != nullptr) {
        if (FAILED(view->GetWnd(&host))) host = nullptr;
        view->Release();
      }
      context->Release();
    }
    dim->Release();
  }
  window_.SetOwner(host != nullptr ? host : GetFocus());
}

void CandidateUi::Draw() {
  FollowHost();
  window_.Update(snapshot_, anchor_, has_anchor_);
}

void CandidateUi::SetShown(bool show) {
  if (show == shown_) return;
  shown_ = show;
  if (show) Draw();
  else window_.Hide();
}

void CandidateUi::Update(const protocol::SnapshotResponse& snap, const RECT& anchor, bool has_anchor) {
  snapshot_ = snap;
  anchor_ = anchor;
  has_anchor_ = has_anchor;
  if (element_ == nullptr) Begin(snap, /*toast=*/false);
  else element_->Set(snap);
  if (shown_) return Draw();
  window_.Hide();
  if (element_ != nullptr) mgr_->UpdateUIElement(id_);
}

void CandidateUi::ShowModeToast(bool ascii_mode, const RECT& anchor, bool has_anchor) {
  End();
  // 提示框到时自己消失，只问宿主让不让显示，问完就结束登记。
  const bool show = Begin({}, /*toast=*/true);
  End();
  if (!show) return;
  FollowHost();
  window_.ShowModeToast(ascii_mode, anchor, has_anchor);
}

void CandidateUi::ShowVoice(const RECT& anchor) {
  End();
  const bool show = Begin({}, /*toast=*/true);  // 同上，只问一次
  End();
  if (!show) return;
  FollowHost();
  window_.ShowVoice(anchor);
}

void CandidateUi::Reposition(const RECT& anchor) {
  anchor_ = anchor;
  has_anchor_ = true;
  window_.Reposition(anchor);
}

void CandidateUi::Hide() {
  End();
  window_.Hide();
}

void CandidateUi::Destroy() {
  End();
  window_.Destroy();
  if (mgr_ != nullptr) {
    mgr_->Release();
    mgr_ = nullptr;
  }
  if (thread_mgr_ != nullptr) {
    thread_mgr_->Release();
    thread_mgr_ = nullptr;
  }
}

}  // namespace suzu::win::tip
