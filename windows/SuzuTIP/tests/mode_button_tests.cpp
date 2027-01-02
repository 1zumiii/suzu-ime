#include "core_api.h"
#include "guids.h"
#include "icon_resources.h"
#include "mode_id.h"
#include "shell_version.h"
#include <ctfutb.h>
#include <shellapi.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <initializer_list>

using Microsoft::WRL::ComPtr;
using namespace suzu::win::tip;
#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

// Inspect each exact-size image in the RT_GROUP_ICON directory. LoadImage can
// otherwise make a missing size appear to work by stretching another entry.
bool HasOutlinedIcon(HMODULE module, int id) {
  const auto group = FindResourceW(module, MAKEINTRESOURCEW(id), RT_GROUP_ICON);
  if (!group || SizeofResource(module, group) != 6 + 6 * 14) return false;
  auto entry = static_cast<const BYTE*>(LockResource(LoadResource(module, group)));
  if (!entry || entry[2] != 1 || entry[4] != 6) return false;
  entry += 6;
  for (int size : {16, 20, 24, 32, 40, 48}) {
    if (entry[0] != size || entry[1] != size) return false;
    WORD image_id = 0;
    std::memcpy(&image_id, entry + 12, sizeof(image_id));
    const auto image = FindResourceW(module, MAKEINTRESOURCEW(image_id), RT_ICON);
    if (!image || SizeofResource(module, image) < sizeof(BITMAPINFOHEADER) + 4u * size * size) {
      return false;
    }
    auto pixels = static_cast<const BYTE*>(LockResource(LoadResource(module, image)));
    if (!pixels) return false;
    BITMAPINFOHEADER header{};
    std::memcpy(&header, pixels, sizeof(header));
    if (header.biSize != sizeof(header) || header.biBitCount != 32 ||
        header.biWidth != size || header.biHeight != 2 * size) {
      return false;
    }
    pixels += sizeof(header);
    bool transparent = false;
    bool outline = false;
    int white_pixels = 0;
    for (int i = 0; i < size * size; ++i, pixels += 4) {
      if (pixels[3] && (pixels[0] != pixels[1] || pixels[1] != pixels[2])) return false;
      transparent |= pixels[3] == 0;
      outline |= pixels[3] > 127 && pixels[0] < 64;
      if (pixels[3] > 127 && pixels[0] > 224) ++white_pixels;
    }
    if (!transparent || !outline || !white_pixels) return false;
    entry += 14;
  }
  return true;
}

bool HasBrandIcon(HMODULE module, int id) {
  const auto group = FindResourceW(module, MAKEINTRESOURCEW(id), RT_GROUP_ICON);
  if (!group) return false;
  const DWORD group_size = SizeofResource(module, group);
  if (group_size < 6) return false;
  auto base = static_cast<const BYTE*>(LockResource(LoadResource(module, group)));
  if (!base || base[2] != 1) return false;
  WORD count = 0;
  std::memcpy(&count, base + 4, sizeof(count));
  if (count < 4 || group_size != 6u + 14u * count) return false;
  bool has_16 = false, has_24 = false, has_32 = false, has_48 = false;
  const BYTE* entry = base + 6;
  for (WORD i = 0; i < count; ++i, entry += 14) {
    const int size = entry[0] == 0 ? 256 : entry[0];
    WORD image_id = 0;
    std::memcpy(&image_id, entry + 12, sizeof(image_id));
    const auto image = FindResourceW(module, MAKEINTRESOURCEW(image_id), RT_ICON);
    if (!image || SizeofResource(module, image) == 0) return false;
    if (size == 16) has_16 = true;
    if (size == 24) has_24 = true;
    if (size == 32) has_32 = true;
    if (size == 48) has_48 = true;
  }
  return has_16 && has_24 && has_32 && has_48;
}

// Exercise the real TSF item manager without registering the DLL or changing profiles.
int wmain(int argc, wchar_t** argv) {
  CHECK(argc == 3);
  CHECK(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)));
  HICON brand = nullptr;
  CHECK(ExtractIconExW(argv[2], 0, nullptr, &brand, 1) == 1 && brand);
  DestroyIcon(brand);
  HMODULE shell_resources = LoadLibraryExW(argv[2], nullptr, LOAD_LIBRARY_AS_DATAFILE);
  CHECK(shell_resources && HasBrandIcon(shell_resources, IDI_SUZU_IME));
  FreeLibrary(shell_resources);
  HMODULE core = LoadLibraryW(argv[1]);
  CHECK(core);
  CHECK(HasOutlinedIcon(core, IDI_SUZU_MODE_ZH));
  CHECK(HasOutlinedIcon(core, IDI_SUZU_MODE_EN));
  auto get = reinterpret_cast<SuzuTipCoreGetApiFn>(GetProcAddress(core, kSuzuTipCoreGetApiName));
  CHECK(get);
  SuzuTipShellInfo shell{sizeof(shell), kSuzuTipCoreAbi, SUZU_TIP_SHELL_VERSION};
  SuzuTipCoreApi api{sizeof(api)};
  CHECK(SUCCEEDED(get(&shell, &api)) && api.create);
  {
    ComPtr<ITfThreadMgr> thread;
    CHECK(SUCCEEDED(CoCreateInstance(CLSID_TF_ThreadMgr, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&thread))));
    TfClientId id = TF_CLIENTID_NULL;
    // Keep the active system TIP from registering its own GUID_LBI_INPUTMODE.
    ComPtr<ITfThreadMgrEx> ex;
    CHECK(SUCCEEDED(thread.As(&ex)));
    CHECK(SUCCEEDED(ex->ActivateEx(&id, TF_TMAE_NOACTIVATETIP)));
    ComPtr<ITfLangBarItemMgr> mgr;
    CHECK(SUCCEEDED(thread.As(&mgr)));
    ComPtr<ITfTextInputProcessorEx> service;
    CHECK(SUCCEEDED(api.create(&service)));
    for (DWORD flags : {0ul, static_cast<DWORD>(TF_TMAE_SECUREMODE), 0ul}) {
      CHECK(SUCCEEDED(service->ActivateEx(thread.Get(), id, flags)));
      ComPtr<ITfLangBarItem> item;
      CHECK(SUCCEEDED(mgr->GetItem(kInputModeItem, &item)) && item);
      TF_LANGBARITEMINFO info{};
      CHECK(SUCCEEDED(item->GetInfo(&info)) && info.clsidService == kClsidSuzuTextService);
      CHECK(info.guidItem == kInputModeItem);
      CHECK(info.dwStyle == (TF_LBI_STYLE_BTN_BUTTON | TF_LBI_STYLE_SHOWNINTRAY));
      ComPtr<ITfLangBarItemButton> button;
      CHECK(SUCCEEDED(item.As(&button)));
      HICON mode = nullptr;
      CHECK(SUCCEEDED(button->GetIcon(&mode)) && mode);
      ICONINFO icon_info{};
      CHECK(GetIconInfo(mode, &icon_info));
      BITMAP bitmap{};
      CHECK(GetObjectW(icon_info.hbmColor, sizeof(bitmap), &bitmap));
      DeleteObject(icon_info.hbmMask);
      DeleteObject(icon_info.hbmColor);
      DestroyIcon(mode);
      const HWND taskbar = flags ? nullptr : FindWindowW(L"Shell_TrayWnd", nullptr);
      const UINT dpi = taskbar ? GetDpiForWindow(taskbar) : GetDpiForSystem();
      CHECK(bitmap.bmWidth == bitmap.bmHeight);
      CHECK(bitmap.bmWidth == MulDiv(flags ? 20 : 16, dpi ? dpi : 96, 96));
      BSTR tooltip = nullptr;
      CHECK(SUCCEEDED(button->GetTooltipString(&tooltip)) && tooltip);
      const bool has_menu_hint = std::wcsstr(tooltip, L"右键") != nullptr;
      SysFreeString(tooltip);
      CHECK(has_menu_hint == (flags == 0));
      if (flags) CHECK(button->OnClick(TF_LBI_CLK_RIGHT, POINT{}, nullptr) == S_FALSE);
      CHECK(SUCCEEDED(service->Deactivate()));
      DWORD status = 0;
      CHECK(SUCCEEDED(item->GetStatus(&status)) && (status & TF_LBI_STATUS_DISABLED));
      CHECK(button->OnClick(TF_LBI_CLK_LEFT, POINT{}, nullptr) == S_FALSE);
      CHECK(button->OnClick(TF_LBI_CLK_RIGHT, POINT{}, nullptr) == S_FALSE);
      item.Reset();
      mgr->GetItem(kInputModeItem, &item);
      CHECK(!item);
    }
    thread->Deactivate();
  }
  CoUninitialize();
  return 0;
}
