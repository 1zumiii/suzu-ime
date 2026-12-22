#include "range_replace.h"

#include <new>
#include <vector>

#include "edit_session.h"

namespace suzu::win::tip {

namespace {

// 组字期间宿主可能自己结束它，记下来，后一步就不再写。
class ReplaceSink final : public ITfCompositionSink {
 public:
  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    if (ppv == nullptr) return E_POINTER;
    *ppv = nullptr;
    if (!IsEqualIID(riid, IID_IUnknown) && !IsEqualIID(riid, IID_ITfCompositionSink)) return E_NOINTERFACE;
    *ppv = static_cast<ITfCompositionSink*>(this);
    AddRef();
    return S_OK;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG left = --refs_;
    if (left == 0) delete this;
    return left;
  }
  STDMETHODIMP OnCompositionTerminated(TfEditCookie, ITfComposition*) override {
    terminated = true;
    return S_OK;
  }

  bool terminated = false;

 private:
  std::atomic<ULONG> refs_{1};
};

bool HasText(TfEditCookie ec, ITfRange* range, const std::wstring& want) {
  std::vector<wchar_t> buf(want.size() + 1);  // 多读一个，范围更长时也能看出来
  ULONG got = 0;
  return SUCCEEDED(range->GetText(ec, 0, buf.data(), static_cast<ULONG>(buf.size()), &got)) &&
         std::wstring(buf.data(), got) == want;
}

HRESULT RunSession(ITfContext* context, TfClientId client_id, DWORD flags, std::function<void(TfEditCookie)> fn) {
  auto* session = new (std::nothrow) LambdaEditSession(std::move(fn));
  if (session == nullptr) return E_OUTOFMEMORY;
  HRESULT session_hr = E_FAIL;
  const HRESULT hr = context->RequestEditSession(client_id, session, flags | TF_ES_READWRITE, &session_hr);
  session->Release();
  return FAILED(hr) ? hr : session_hr;
}

}  // namespace

bool ReplaceExistingText(ITfContext* context,
                         TfClientId client_id,
                         const std::function<ITfRange*(TfEditCookie)>& locate,
                         const std::wstring& original,
                         const std::wstring& replacement) {
  if (context == nullptr || original.empty() || replacement.empty()) return false;
  auto* sink_raw = new (std::nothrow) ReplaceSink();
  if (sink_raw == nullptr) return false;
  const ComRef<ReplaceSink> sink(sink_raw);
  sink_raw->Release();

  ITfComposition* started = nullptr;
  RunSession(context, client_id, TF_ES_SYNC, [&](TfEditCookie ec) {
    ITfRange* range = locate(ec);
    if (range == nullptr) return;
    ITfContextComposition* compositions = nullptr;
    if (HasText(ec, range, original) &&
        SUCCEEDED(context->QueryInterface(IID_ITfContextComposition, reinterpret_cast<void**>(&compositions)))) {
      // 宿主拒绝时返回 S_OK，但不给组字对象
      if (FAILED(compositions->StartComposition(ec, range, sink.get(), &started))) started = nullptr;
      compositions->Release();
    }
    range->Release();
  });
  if (started == nullptr) return false;
  const ComRef<ITfComposition> composition(started);
  started->Release();

  bool replaced = false;
  bool ran = false;
  const ComRef<ITfContext> ctx(context);
  auto finish = [composition, ctx, sink, original, replacement](TfEditCookie ec) -> bool {
    if (sink.get()->terminated) return false;
    bool ok = false;
    ITfRange* range = nullptr;
    if (SUCCEEDED(composition.get()->GetRange(&range)) && range != nullptr) {
      ok = HasText(ec, range, original) &&
           SUCCEEDED(range->SetText(ec, 0, replacement.c_str(), static_cast<LONG>(replacement.size())));
      if (ok) {
        range->Collapse(ec, TF_ANCHOR_END);
        TF_SELECTION sel{};
        sel.range = range;
        sel.style.ase = TF_AE_NONE;
        sel.style.fInterimChar = FALSE;
        ctx.get()->SetSelection(ec, 1, &sel);
      }
      range->Release();
    }
    composition.get()->EndComposition(ec);  // 没换成也要结束，原文保持不变
    return ok;
  };
  const HRESULT hr = RunSession(context, client_id, TF_ES_SYNC, [&](TfEditCookie ec) {
    ran = true;
    replaced = finish(ec);
  });
  if (ran || SUCCEEDED(hr)) return replaced;
  // 宿主此刻不给同步锁：排队补上，不能把组字留在那里。
  return SUCCEEDED(RunSession(context, client_id, TF_ES_ASYNC, [finish](TfEditCookie ec) { finish(ec); }));
}

}  // namespace suzu::win::tip
