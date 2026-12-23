#pragma once

#include <atomic>
#include <string>

#include "core_store.h"

namespace suzu::win::tip {

void DllAddRef() noexcept;
void DllRelease() noexcept;

// 系统看到的输入法对象。自己不处理按键，只做三件事：把激活、停用和按键转给当前内核；
// 发现新内核时在安全的时机换上；换不上就留在旧内核。
//
// 按键回调由外壳向系统登记，换内核时不动它：同一个客户端编号只能登记一个，反复注销再登记
// 一旦失败就收不到按键了。焦点回调系统允许多份，外壳和内核各登记一份。
class ShellService final : public ITfTextInputProcessorEx,
                           public ITfKeyEventSink,
                           public ITfThreadMgrEventSink {
 public:
  ShellService();
  ~ShellService();
  ShellService(const ShellService&) = delete;
  ShellService& operator=(const ShellService&) = delete;

  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
  STDMETHODIMP_(ULONG) AddRef() override;
  STDMETHODIMP_(ULONG) Release() override;

  STDMETHODIMP Activate(ITfThreadMgr* thread_mgr, TfClientId client_id) override;
  STDMETHODIMP Deactivate() override;
  STDMETHODIMP ActivateEx(ITfThreadMgr* thread_mgr, TfClientId client_id, DWORD flags) override;

  STDMETHODIMP OnSetFocus(BOOL foreground) override;
  STDMETHODIMP OnTestKeyDown(ITfContext* context, WPARAM wparam, LPARAM lparam, BOOL* eaten) override;
  STDMETHODIMP OnKeyDown(ITfContext* context, WPARAM wparam, LPARAM lparam, BOOL* eaten) override;
  STDMETHODIMP OnTestKeyUp(ITfContext* context, WPARAM wparam, LPARAM lparam, BOOL* eaten) override;
  STDMETHODIMP OnKeyUp(ITfContext* context, WPARAM wparam, LPARAM lparam, BOOL* eaten) override;
  STDMETHODIMP OnPreservedKey(ITfContext* context, REFGUID rguid, BOOL* eaten) override;

  STDMETHODIMP OnInitDocumentMgr(ITfDocumentMgr*) override { return S_OK; }
  STDMETHODIMP OnUninitDocumentMgr(ITfDocumentMgr*) override { return S_OK; }
  STDMETHODIMP OnSetFocus(ITfDocumentMgr* focus, ITfDocumentMgr* previous) override;
  STDMETHODIMP OnPushContext(ITfContext*) override { return S_OK; }
  STDMETHODIMP OnPopContext(ITfContext*) override { return S_OK; }

 private:
  // 一个线程上正在用的内核对象。
  struct Core {
    std::wstring name;
    SuzuTipCoreApi api{};
    ITfTextInputProcessorEx* tip = nullptr;
    ITfKeyEventSink* keys = nullptr;
    explicit operator bool() const noexcept { return tip != nullptr; }
  };
  static bool Create(const std::wstring& name, Core& out);
  static void Destroy(Core& core) noexcept;
  // 创建并激活指定内核，失败时标记它并清理干净。
  bool Start(const std::wstring& name, Core& out);
  // 本线程第一次激活时选内核：当前版，不行就上一版。
  void StartFirst();

  template <typename Fn>
  HRESULT Forward(BOOL* eaten, Fn&& fn);
  // 看 current.txt 变没变（或上次没换成），需要时给自己发消息，等系统回调返回后再换。
  void CheckForUpdate() noexcept;
  void RequestSwitch() noexcept;
  void TrySwitch();

  bool AdviseSinks();
  void UnadviseSinks();
  bool CreateMessageWindow();
  static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

  std::atomic<ULONG> refs_{1};
  ITfThreadMgr* thread_mgr_ = nullptr;
  TfClientId client_id_ = TF_CLIENTID_NULL;
  DWORD flags_ = 0;
  DWORD focus_cookie_ = TF_INVALID_COOKIE;
  bool key_advised_ = false;
  HWND hwnd_ = nullptr;
  Core core_;

  int depth_ = 0;          // 正在转发的回调层数
  bool switching_ = false;
  // 激活或停用一次加 1。内核停用时会销毁窗口，系统可能就在那时回头停用外壳：
  // 调用内核前后核对它，变了就说明外壳已经不在原来那次激活里，放弃手头的事。
  unsigned epoch_ = 0;
  bool claimed_ = false;   // 测试阶段声明要处理的键，还没等来 OnKeyDown 或松开
  bool pending_ = false;   // 有新内核等着换
  bool posted_ = false;
  ConfigStamp seen_{};
  ULONGLONG checked_ms_ = 0;
};

}  // namespace suzu::win::tip
