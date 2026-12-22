#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <msctf.h>

#include <atomic>
#include <functional>
#include <utility>

namespace suzu::win::tip {

// 持有一个 COM 引用的小工具，可复制（复制时 AddRef），供编辑会话的回调按值捕获。
template <typename T>
class ComRef {
 public:
  explicit ComRef(T* p) noexcept : p_(p) {
    if (p_ != nullptr) p_->AddRef();
  }
  ComRef(const ComRef& o) noexcept : ComRef(o.p_) {}
  ComRef& operator=(const ComRef&) = delete;
  ~ComRef() {
    if (p_ != nullptr) p_->Release();
  }
  T* get() const noexcept { return p_; }

 private:
  T* p_;
};

// 通用编辑会话：DoEditSession 时调用回调。回调按值持有它要用的一切（快照副本、
// COM 引用），所以异步执行时也不会引用已经失效的栈变量。从不在编辑锁内做 IPC。
class LambdaEditSession final : public ITfEditSession {
 public:
  explicit LambdaEditSession(std::function<void(TfEditCookie)> fn)
      : fn_(std::move(fn)) {}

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
      if (fn_) fn_(ec);
      return S_OK;
    } catch (...) {
      return E_FAIL;
    }
  }

 private:
  std::atomic<ULONG> ref_count_{1};
  std::function<void(TfEditCookie)> fn_;
};

}  // namespace suzu::win::tip
