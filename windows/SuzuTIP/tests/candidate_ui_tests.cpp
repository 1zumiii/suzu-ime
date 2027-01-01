// 由宿主自己画候选框时的约定：宿主拒绝我们的窗口后，能从界面元素读到候选词，随按键更新，结束时收到通知。
// 用真实的 TSF 线程管理器，本程序当宿主，全程不显示窗口。
#include <cstdio>
#include <string>

#include "candidate_ui.h"

using namespace suzu::win;

static int g_failed = 0;
#define EXPECT(x) \
  do { if (!(x)) { std::printf("失败 %d 行：%s\n", __LINE__, #x); ++g_failed; } } while (0)

struct Host final : ITfUIElementSink {
  ITfUIElementMgr* mgr = nullptr;
  int begun = 0, updated = 0, ended = 0, lists = 0;
  std::wstring text;
  UINT selected = 99;

  STDMETHODIMP QueryInterface(REFIID riid, void** out) override {
    if (!IsEqualIID(riid, IID_IUnknown) && !IsEqualIID(riid, IID_ITfUIElementSink)) {
      *out = nullptr;
      return E_NOINTERFACE;
    }
    *out = this;
    return S_OK;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return 2; }
  STDMETHODIMP_(ULONG) Release() override { return 1; }
  STDMETHODIMP BeginUIElement(DWORD id, BOOL* show) override {
    ++begun;
    *show = FALSE;
    Read(id);
    return S_OK;
  }
  STDMETHODIMP UpdateUIElement(DWORD id) override {
    ++updated;
    Read(id);
    return S_OK;
  }
  STDMETHODIMP EndUIElement(DWORD) override {
    ++ended;
    return S_OK;
  }
  void Read(DWORD id) {
    text.clear();
    ITfUIElement* element = nullptr;
    ITfCandidateListUIElement* list = nullptr;
    if (FAILED(mgr->GetUIElement(id, &element)) || element == nullptr) return;
    if (SUCCEEDED(element->QueryInterface(IID_ITfCandidateListUIElement, reinterpret_cast<void**>(&list)))) {
      ++lists;
      UINT count = 0, pages = 0, page = 9;
      list->GetCount(&count);
      list->GetSelection(&selected);
      EXPECT(SUCCEEDED(list->GetPageIndex(&page, 1, &pages)) && pages == 1 && page == 0);
      for (UINT i = 0; i < count; ++i) {
        BSTR s = nullptr;
        if (SUCCEEDED(list->GetString(i, &s))) text += std::wstring(s) + L"|";
        SysFreeString(s);
      }
      list->Release();
    }
    element->Release();
  }
};

int main() {
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  ITfThreadMgrEx* tm = nullptr;
  TfClientId client = 0;
  if (FAILED(CoCreateInstance(CLSID_TF_ThreadMgr, nullptr, CLSCTX_INPROC_SERVER, IID_ITfThreadMgrEx,
                              reinterpret_cast<void**>(&tm))) ||
      FAILED(tm->ActivateEx(&client, TF_TMAE_UIELEMENTENABLEDONLY | TF_TMAE_NOACTIVATETIP))) {
    std::puts("TSF 不可用");
    return 1;
  }
  Host host;
  ITfSource* source = nullptr;
  DWORD cookie = 0;
  tm->QueryInterface(IID_ITfUIElementMgr, reinterpret_cast<void**>(&host.mgr));
  tm->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source));
  EXPECT(SUCCEEDED(source->AdviseSink(IID_ITfUIElementSink, &host, &cookie)));
  {
    tip::CandidateUi ui;
    ui.Attach(tm, /*sandboxed=*/false);
    protocol::SnapshotResponse snap;
    snap.preedit = "ni";
    snap.candidates.resize(2);
    snap.candidates[0].text = "\xE4\xBD\xA0";  // 你
    snap.candidates[1].text = "\xE5\xB0\xBC";  // 尼
    snap.highlighted = 0;
    ui.Update(snap, RECT{});
    EXPECT(host.begun == 1 && host.text == L"\u4F60|\u5C3C|" && host.selected == 0);
    EXPECT(ui.Showing());
    EnumThreadWindows(GetCurrentThreadId(), [](HWND w, LPARAM) -> BOOL { EXPECT(!IsWindowVisible(w)); return TRUE; }, 0);
    snap.candidates.resize(1);
    snap.candidates[0].text = "\xE5\xB0\xBC";
    ui.Update(snap, RECT{});
    EXPECT(host.begun == 1 && host.updated >= 1 && host.text == L"\u5C3C|");
    ui.Hide();
    EXPECT(host.ended == 1 && !ui.Showing());
    const int lists = host.lists;
    ui.ShowModeToast(true, RECT{});  // 提示框不冒充候选列表，宿主不让显示就不显示
    EXPECT(host.begun == 2 && host.ended == 2 && host.lists == lists && !ui.Showing());
  }
  source->UnadviseSink(cookie);
  source->Release();
  host.mgr->Release();
  tm->Deactivate();
  tm->Release();
  if (g_failed == 0) std::puts("通过");
  return g_failed;
}
