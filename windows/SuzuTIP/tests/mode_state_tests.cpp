#include "mode_button.h"
#include <olectl.h>
#include <cstdio>
#include <cwchar>

using namespace suzu::win::tip;
using Microsoft::WRL::ComPtr;
#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

namespace {
struct Actions final : ModeButton::Actions {
  int toggles = 0, menus = 0;
  POINT last_pt{};
  RECT last_area{};
  bool had_area = false;
  HRESULT ToggleInputMode() noexcept override { ++toggles; return S_OK; }
  HRESULT ShowInputMenu(POINT pt, const RECT* area) noexcept override {
    ++menus;
    last_pt = pt;
    had_area = (area != nullptr);
    if (area) last_area = *area;
    return S_OK;
  }
};

struct Sink final : ITfLangBarItemSink {
  ULONG refs = 1;
  int updates = 0;
  DWORD flags = 0;
  STDMETHODIMP QueryInterface(REFIID iid, void** out) override {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (iid != IID_IUnknown && iid != __uuidof(ITfLangBarItemSink)) return E_NOINTERFACE;
    *out = static_cast<ITfLangBarItemSink*>(this);
    AddRef();
    return S_OK;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++refs; }
  STDMETHODIMP_(ULONG) Release() override { return --refs; }
  STDMETHODIMP OnUpdate(DWORD value) override { ++updates; flags = value; return S_OK; }
};

bool Matches(ModeButton* button, const wchar_t* mode, bool menu) {
  BSTR text = nullptr, tip = nullptr;
  bool ok = SUCCEEDED(button->GetText(&text)) && SUCCEEDED(button->GetTooltipString(&tip)) &&
            text && tip && wcscmp(text, mode) == 0 && wcsstr(tip, mode) &&
            (wcsstr(tip, L"右键") != nullptr) == menu;
  SysFreeString(text);
  SysFreeString(tip);
  return ok;
}
}  // namespace

int main() {
  Actions actions;
  Sink sink;
  ComPtr<ModeButton> button;
  button.Attach(new ModeButton(&actions, false));
  ComPtr<ITfSource> source;
  CHECK(SUCCEEDED(button.As(&source)));
  DWORD cookie = 0, other = 0;
  CHECK(source->AdviseSink(__uuidof(ITfLangBarItemSink), &sink, &cookie) == S_OK);
  CHECK(source->AdviseSink(__uuidof(ITfLangBarItemSink), &sink, &other) == CONNECT_E_ADVISELIMIT);
  CHECK(source->UnadviseSink(cookie + 1) == CONNECT_E_NOCONNECTION);
  CHECK(Matches(button.Get(), L"中", true));
  button->Update(true);
  button->Update(true);
  CHECK(sink.updates == 1 && sink.flags == (TF_LBI_ICON | TF_LBI_TEXT | TF_LBI_TOOLTIP));
  CHECK(Matches(button.Get(), L"英", true));
  const POINT click_pt{123, 456};
  const RECT click_area{100, 440, 140, 470};
  CHECK(button->OnClick(TF_LBI_CLK_LEFT, click_pt, &click_area) == S_OK && actions.toggles == 1);
  CHECK(button->OnClick(TF_LBI_CLK_RIGHT, click_pt, &click_area) == S_OK && actions.menus == 1);
  CHECK(actions.last_pt.x == 123 && actions.last_pt.y == 456 && actions.had_area &&
        actions.last_area.left == 100 && actions.last_area.right == 140);
  CHECK(button->OnClick(TF_LBI_CLK_RIGHT, POINT{5, 6}, nullptr) == S_OK && actions.menus == 2 &&
        actions.last_pt.x == 5 && actions.last_pt.y == 6 && !actions.had_area);
  button->SetRestricted(true);
  DWORD status = 0;
  CHECK(button->GetStatus(&status) == S_OK && (status & TF_LBI_STATUS_DISABLED));
  CHECK(sink.updates == 2 && sink.flags == (TF_LBI_STATUS | TF_LBI_TOOLTIP));
  CHECK(Matches(button.Get(), L"英", false));
  CHECK(button->OnClick(TF_LBI_CLK_RIGHT, {}, nullptr) == S_FALSE);
  CHECK(button->OnClick(TF_LBI_CLK_LEFT, {}, nullptr) == S_FALSE);
  button->SetRestricted(false);
  CHECK(button->GetStatus(&status) == S_OK && status == 0);
  CHECK(source->UnadviseSink(cookie) == S_OK && sink.refs == 1);
  button->Update(false);
  CHECK(sink.updates == 3);
  button->Detach();
  CHECK(button->OnClick(TF_LBI_CLK_RIGHT, {}, nullptr) == S_FALSE);
  button.Attach(new ModeButton(&actions, true));
  CHECK(Matches(button.Get(), L"中", false));
  CHECK(button->OnClick(TF_LBI_CLK_RIGHT, {}, nullptr) == S_FALSE);
  CHECK(actions.menus == 2 && actions.toggles == 1);
  return 0;
}
