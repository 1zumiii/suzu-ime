#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <msctf.h>

#include <atomic>
#include <functional>
#include <memory>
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

// 本线程还没销毁的编辑会话数。宿主不给同步锁时会话要排队，此时换内核或停用，旧会话会在之后才写入，
// 与新内核的写入错开顺序。宿主丢弃会话时对象同样会销毁，所以按对象的生死计数，不按是否执行过。
inline const std::shared_ptr<std::atomic<long>>& LiveEditSessions() {
  thread_local const auto count = std::make_shared<std::atomic<long>>(0);
  return count;
}

// 每个编辑会话类放一个。计数器随它走：即使在别的线程上释放，减的也是创建线程的计数。
class EditSessionToken {
 public:
  EditSessionToken() : count_(LiveEditSessions()) { count_->fetch_add(1); }
  ~EditSessionToken() { count_->fetch_sub(1); }
  EditSessionToken(const EditSessionToken&) = delete;
  EditSessionToken& operator=(const EditSessionToken&) = delete;

 private:
  std::shared_ptr<std::atomic<long>> count_;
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
  EditSessionToken token_;
  std::function<void(TfEditCookie)> fn_;
};

}  // namespace suzu::win::tip
