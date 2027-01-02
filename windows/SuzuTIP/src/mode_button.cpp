#include "mode_button.h"
#include "guids.h"
#include "mode_id.h"
#include "icon_resources.h"

#include <olectl.h>

namespace suzu::win::tip {
namespace {
using Microsoft::WRL::ComPtr;

HICON ModeIcon(bool ascii, bool secure) {
  HMODULE core = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                             GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         reinterpret_cast<LPCWSTR>(&ModeIcon), &core)) {
    return nullptr;
  }

  HWND taskbar = secure ? nullptr : FindWindowW(L"Shell_TrayWnd", nullptr);
  const UINT dpi = taskbar ? GetDpiForWindow(taskbar) : GetDpiForSystem();
  const int base_size = secure ? 20 : 16;
  const int size = MulDiv(base_size, dpi ? dpi : 96, 96);
  const int resource = ascii ? IDI_SUZU_MODE_EN : IDI_SUZU_MODE_ZH;
  return static_cast<HICON>(
      LoadImageW(core, MAKEINTRESOURCEW(resource), IMAGE_ICON, size, size, 0));
}
}  // namespace

bool ModeButton::Attach(ITfThreadMgr* thread) {
  ComPtr<ITfLangBarItemMgr> mgr;
  if (FAILED(thread->QueryInterface(IID_PPV_ARGS(&mgr)))) return false;
  if (FAILED(mgr->AddItem(this))) return false;
  manager_ = mgr;
  return true;
}

void ModeButton::Detach() {
  owner_ = nullptr;
  if (manager_) manager_->RemoveItem(this);
  manager_.Reset();
  sink_.Reset();
}

void ModeButton::Update(bool ascii) {
  if (ascii_ == ascii) return;
  ascii_ = ascii;
  auto sink = sink_;
  if (sink) sink->OnUpdate(TF_LBI_ICON | TF_LBI_TEXT | TF_LBI_TOOLTIP);
}

void ModeButton::SetRestricted(bool restricted) {
  if (restricted_ == restricted) return;
  restricted_ = restricted;
  auto sink = sink_;
  if (sink) sink->OnUpdate(TF_LBI_STATUS | TF_LBI_TOOLTIP);
}

STDMETHODIMP ModeButton::QueryInterface(REFIID iid, void** out) {
  if (!out) return E_POINTER;
  *out = nullptr;
  if (iid == IID_IUnknown || iid == __uuidof(ITfLangBarItem) || iid == __uuidof(ITfLangBarItemButton))
    *out = static_cast<ITfLangBarItemButton*>(this);
  else if (iid == __uuidof(ITfSource)) *out = static_cast<ITfSource*>(this);
  else return E_NOINTERFACE;
  AddRef();
  return S_OK;
}

STDMETHODIMP_(ULONG) ModeButton::Release() {
  LONG count = InterlockedDecrement(&refs_);
  if (!count) delete this;
  return count;
}

STDMETHODIMP ModeButton::GetInfo(TF_LANGBARITEMINFO* info) {
  if (!info) return E_POINTER;
  *info = {};
  info->clsidService = kClsidSuzuTextService;
  info->guidItem = kInputModeItem;
  info->dwStyle = TF_LBI_STYLE_BTN_BUTTON | TF_LBI_STYLE_SHOWNINTRAY;
  wcscpy_s(info->szDescription, L"Suzu 输入模式");
  return S_OK;
}

STDMETHODIMP ModeButton::GetStatus(DWORD* status) {
  if (!status) return E_POINTER;
  *status = owner_ && !restricted_ ? 0 : TF_LBI_STATUS_DISABLED;
  return S_OK;
}

STDMETHODIMP ModeButton::GetText(BSTR* text) {
  if (!text) return E_POINTER;
  *text = SysAllocString(ascii_ ? L"英" : L"中");
  return *text ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP ModeButton::GetTooltipString(BSTR* text) {
  if (!text) return E_POINTER;
  if (!owner_ || restricted_) {
    *text = SysAllocString(ascii_ ? L"Suzu 英文" : L"Suzu 中文");
  } else if (secure_) {
    *text = SysAllocString(ascii_ ? L"Suzu 英文 · 单击切换中文" : L"Suzu 中文 · 单击切换英文");
  } else {
    *text = SysAllocString(ascii_ ? L"Suzu 英文 · 单击切换中文，右键打开菜单"
                                 : L"Suzu 中文 · 单击切换英文，右键打开菜单");
  }
  return *text ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP ModeButton::GetIcon(HICON* icon) {
  if (!icon) return E_POINTER;
  *icon = ModeIcon(ascii_, secure_);
  return *icon ? S_OK : E_FAIL;
}

STDMETHODIMP ModeButton::OnClick(TfLBIClick click, POINT pt, const RECT* area) {
  if (!owner_ || restricted_) return S_FALSE;
  if (click == TF_LBI_CLK_LEFT) return owner_->ToggleInputMode();
  if (click == TF_LBI_CLK_RIGHT && !secure_) return owner_->ShowInputMenu(pt, area);
  return S_FALSE;
}

STDMETHODIMP ModeButton::AdviseSink(REFIID iid, IUnknown* obj, DWORD* cookie) {
  if (!cookie || !obj) return E_POINTER;
  *cookie = TF_INVALID_COOKIE;
  if (iid != __uuidof(ITfLangBarItemSink)) return CONNECT_E_CANNOTCONNECT;
  if (sink_) return CONNECT_E_ADVISELIMIT;
  HRESULT hr = obj->QueryInterface(IID_PPV_ARGS(&sink_));
  if (SUCCEEDED(hr)) *cookie = 1;
  return hr;
}

STDMETHODIMP ModeButton::UnadviseSink(DWORD cookie) {
  if (cookie != 1 || !sink_) return CONNECT_E_NOCONNECTION;
  sink_.Reset();
  return S_OK;
}
}  // namespace suzu::win::tip
