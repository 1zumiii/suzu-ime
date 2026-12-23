// 换内核测试用的假内核。FAKE_KIND：1 接口版本不对，2 激活失败，3 什么都不做（量外壳转发的耗时）。
#include "core_api.h"

using namespace suzu::win::tip;

namespace {

class Fake final : public ITfTextInputProcessorEx, public ITfKeyEventSink {
 public:
  STDMETHODIMP QueryInterface(REFIID riid, void** p) override {
    *p = nullptr;
    if (riid == IID_IUnknown || riid == IID_ITfTextInputProcessor || riid == IID_ITfTextInputProcessorEx) {
      *p = static_cast<ITfTextInputProcessorEx*>(this);
    } else if (riid == IID_ITfKeyEventSink) {
      *p = static_cast<ITfKeyEventSink*>(this);
    } else {
      return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG n = --refs_;
    if (n == 0) delete this;
    return n;
  }
  STDMETHODIMP Activate(ITfThreadMgr* m, TfClientId c) override { return ActivateEx(m, c, 0); }
  STDMETHODIMP ActivateEx(ITfThreadMgr*, TfClientId, DWORD) override { return FAKE_KIND == 2 ? E_FAIL : S_OK; }
  STDMETHODIMP Deactivate() override { return S_OK; }
  STDMETHODIMP OnSetFocus(BOOL) override { return S_OK; }
  STDMETHODIMP OnTestKeyDown(ITfContext*, WPARAM, LPARAM, BOOL*) override { return S_OK; }
  STDMETHODIMP OnKeyDown(ITfContext*, WPARAM, LPARAM, BOOL*) override { return S_OK; }
  STDMETHODIMP OnTestKeyUp(ITfContext*, WPARAM, LPARAM, BOOL*) override { return S_OK; }
  STDMETHODIMP OnKeyUp(ITfContext*, WPARAM, LPARAM, BOOL*) override { return S_OK; }
  STDMETHODIMP OnPreservedKey(ITfContext*, REFGUID, BOOL*) override { return S_OK; }

 private:
  ULONG refs_ = 1;
};

HRESULT STDMETHODCALLTYPE Create(ITfTextInputProcessorEx** out) {
  *out = new Fake();
  return S_OK;
}
BOOL STDMETHODCALLTYPE CanSwitch(ITfTextInputProcessorEx*) { return TRUE; }

}  // namespace

STDAPI SuzuTipCoreGetApi(const SuzuTipShellInfo*, SuzuTipCoreApi* api) {
  api->abi_version = FAKE_KIND == 1 ? kSuzuTipCoreAbi + 1 : kSuzuTipCoreAbi;
  api->create = &Create;
  api->can_switch = &CanSwitch;
  return S_OK;
}
