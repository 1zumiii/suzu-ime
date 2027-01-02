#pragma once

#include <windows.h>
#include <msctf.h>
#include <ctfutb.h>
#include <wrl/client.h>

namespace suzu::win::tip {
class ModeButton final : public ITfLangBarItemButton, public ITfSource {
 public:
  struct Actions {
    virtual HRESULT ToggleInputMode() noexcept = 0;
    virtual HRESULT ShowInputMenu(POINT pt, const RECT* area) noexcept = 0;
  };
  ModeButton(Actions* owner, bool secure) : owner_(owner), secure_(secure) {}
  bool Attach(ITfThreadMgr* thread);
  void Detach();
  void Update(bool ascii);
  void SetRestricted(bool restricted);

  STDMETHODIMP QueryInterface(REFIID iid, void** out) override;
  STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&refs_); }
  STDMETHODIMP_(ULONG) Release() override;
  STDMETHODIMP GetInfo(TF_LANGBARITEMINFO* info) override;
  STDMETHODIMP GetStatus(DWORD* status) override;
  STDMETHODIMP Show(BOOL) override { return E_NOTIMPL; }
  STDMETHODIMP GetTooltipString(BSTR* text) override;
  STDMETHODIMP OnClick(TfLBIClick click, POINT pt, const RECT* area) override;
  STDMETHODIMP InitMenu(ITfMenu*) override { return E_NOTIMPL; }
  STDMETHODIMP OnMenuSelect(UINT) override { return E_NOTIMPL; }
  STDMETHODIMP GetIcon(HICON* icon) override;
  STDMETHODIMP GetText(BSTR* text) override;
  STDMETHODIMP AdviseSink(REFIID iid, IUnknown* obj, DWORD* cookie) override;
  STDMETHODIMP UnadviseSink(DWORD cookie) override;

 private:
  LONG refs_ = 1;
  Actions* owner_;  // TSF 同一线程，Deactivate 先断开，再移除按钮。
  const bool secure_;
  bool restricted_ = false;
  bool ascii_ = false;
  Microsoft::WRL::ComPtr<ITfLangBarItemMgr> manager_;
  Microsoft::WRL::ComPtr<ITfLangBarItemSink> sink_;
};
}  // namespace suzu::win::tip
