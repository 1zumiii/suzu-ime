// 不丢字测试：加载真实的 TIP，在一个不抢焦点的富文本框里打字，让服务卡住或中途重启，看字还在不在。
// strict 模拟微信、WPS 这类宿主：OnTestKeyDown 说吞了，就不再把这个键交给控件，也不看 OnKeyDown 的结果。
//
//   win_strict_host_test <外壳目录里的 SuzuTIP.dll，也可以是 3.0 及以前的单个 DLL> <服务 1 的 pid> <服务 1 的输入管道> <服务 2 的输入管道>
//
// 只连测试服务：TIP 打开默认管道的调用在本进程内改接过去，不影响正在使用的 Suzu。
#include <windows.h>
#include <msctf.h>
#include <richedit.h>
#include <cstdio>
#include <string>
#include "guids.h"
#define kTip suzu::win::tip::kClsidSuzuTextService
#define kProfile suzu::win::tip::kGuidSuzuProfile
using NtFn = LONG(NTAPI*)(HANDLE);
static HANDLE g_srv; static NtFn g_sus, g_res;
static HWND g_edit; static bool g_claimed; static ITfKeystrokeMgr* g_ks; static ITfKeyEventSink* g_sink; static ITfContext* g_ctx;
static std::wstring g_pipe; static int g_redirected;
static std::wstring Map(LPCWSTR n) { std::wstring s = n ? n : L""; if (s.find(L"\\pipe\\Suzu.Input.") == std::wstring::npos) return s; g_redirected++; const size_t r = s.find(L".Render"); return g_pipe + (r == std::wstring::npos ? L"" : s.substr(r)); }
static HANDLE WINAPI MyCreate(LPCWSTR n, DWORD a, DWORD sh, LPSECURITY_ATTRIBUTES sa, DWORD d, DWORD f, HANDLE t) { return CreateFileW(Map(n).c_str(), a, sh, sa, d, f, t); }
static BOOL WINAPI MyWait(LPCWSTR n, DWORD t) { return WaitNamedPipeW(Map(n).c_str(), t); }
static int Patch(HMODULE m, const char* name, void* to) {
  BYTE* b = (BYTE*)m; auto* nt = (IMAGE_NT_HEADERS*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew); int n = 0;
  auto* d = (IMAGE_IMPORT_DESCRIPTOR*)(b + nt->OptionalHeader.DataDirectory[1].VirtualAddress);
  for (; d->Name; d++) { auto* o = (IMAGE_THUNK_DATA*)(b + d->OriginalFirstThunk); auto* t = (IMAGE_THUNK_DATA*)(b + d->FirstThunk);
    for (; o->u1.AddressOfData; o++, t++) if (!IMAGE_SNAP_BY_ORDINAL(o->u1.Ordinal) && !strcmp(((IMAGE_IMPORT_BY_NAME*)(b + o->u1.AddressOfData))->Name, name)) {
      DWORD p; VirtualProtect(t, sizeof *t, PAGE_READWRITE, &p); t->u1.Function = (ULONGLONG)to; VirtualProtect(t, sizeof *t, p, &p); n++; } }
  return n; }
static void Pump(DWORD ms) { ULONGLONG e = GetTickCount64() + ms; MSG m; do { while (PeekMessageW(&m, 0, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); } Sleep(5); } while (GetTickCount64() < e); }
static std::wstring Text() { wchar_t b[256]{}; GetWindowTextW(g_edit, b, 256); return b; }
// 按键由本程序直接交给输入法，所以按键登记只需应答成功；其余全部转给系统的线程管理器
struct KsStub : ITfKeystrokeMgr {
  STDMETHODIMP QueryInterface(REFIID, void** p) override { *p = this; return S_OK; } STDMETHODIMP_(ULONG) AddRef() override { return 2; } STDMETHODIMP_(ULONG) Release() override { return 1; }
  STDMETHODIMP AdviseKeyEventSink(TfClientId, ITfKeyEventSink*, BOOL) override { return S_OK; } STDMETHODIMP UnadviseKeyEventSink(TfClientId) override { return S_OK; }
  STDMETHODIMP GetForeground(CLSID*) override { return E_NOTIMPL; } STDMETHODIMP TestKeyDown(WPARAM, LPARAM, BOOL*) override { return E_NOTIMPL; } STDMETHODIMP TestKeyUp(WPARAM, LPARAM, BOOL*) override { return E_NOTIMPL; }
  STDMETHODIMP KeyDown(WPARAM, LPARAM, BOOL*) override { return E_NOTIMPL; } STDMETHODIMP KeyUp(WPARAM, LPARAM, BOOL*) override { return E_NOTIMPL; } STDMETHODIMP GetPreservedKey(ITfContext*, const TF_PRESERVEDKEY*, GUID*) override { return E_NOTIMPL; }
  STDMETHODIMP IsPreservedKey(REFGUID, const TF_PRESERVEDKEY*, BOOL*) override { return E_NOTIMPL; } STDMETHODIMP PreserveKey(TfClientId, REFGUID, const TF_PRESERVEDKEY*, const WCHAR*, ULONG) override { return S_OK; } STDMETHODIMP UnpreserveKey(REFGUID, const TF_PRESERVEDKEY*) override { return S_OK; }
  STDMETHODIMP SetPreservedKeyDescription(REFGUID, const WCHAR*, ULONG) override { return S_OK; } STDMETHODIMP GetPreservedKeyDescription(REFGUID, BSTR*) override { return E_NOTIMPL; } STDMETHODIMP SimulatePreservedKey(ITfContext*, REFGUID, BOOL*) override { return E_NOTIMPL; }
} g_stub;
struct TmProxy : ITfThreadMgr {
  ITfThreadMgr* r;
  STDMETHODIMP QueryInterface(REFIID i, void** p) override { if (i == IID_ITfKeystrokeMgr) { *p = &g_stub; return S_OK; } if (i == IID_ITfThreadMgr || i == IID_IUnknown) { *p = this; return S_OK; } return r->QueryInterface(i, p); }
  STDMETHODIMP_(ULONG) AddRef() override { return 2; } STDMETHODIMP_(ULONG) Release() override { return 1; }
  STDMETHODIMP Activate(TfClientId* c) override { return r->Activate(c); } STDMETHODIMP Deactivate() override { return r->Deactivate(); } STDMETHODIMP CreateDocumentMgr(ITfDocumentMgr** d) override { return r->CreateDocumentMgr(d); }
  STDMETHODIMP EnumDocumentMgrs(IEnumTfDocumentMgrs** e) override { return r->EnumDocumentMgrs(e); } STDMETHODIMP GetFocus(ITfDocumentMgr** d) override { return r->GetFocus(d); } STDMETHODIMP SetFocus(ITfDocumentMgr* d) override { return r->SetFocus(d); }
  STDMETHODIMP AssociateFocus(HWND h, ITfDocumentMgr* n, ITfDocumentMgr** p) override { return r->AssociateFocus(h, n, p); } STDMETHODIMP IsThreadFocus(BOOL* b) override { return r->IsThreadFocus(b); }
  STDMETHODIMP GetFunctionProvider(REFCLSID c, ITfFunctionProvider** f) override { return r->GetFunctionProvider(c, f); } STDMETHODIMP EnumFunctionProviders(IEnumTfFunctionProviders** e) override { return r->EnumFunctionProviders(e); } STDMETHODIMP GetGlobalCompartment(ITfCompartmentMgr** c) override { return r->GetGlobalCompartment(c); }
} g_tm;
// 返回：测试阶段是否吞、按键阶段是否吞
static void Key(char c, bool strict) {
  const WPARAM vk = toupper(c); const LPARAM lp = 1 | (MapVirtualKeyW((UINT)vk, 0) << 16);
  BOOL t = FALSE, d = FALSE; ULONGLONG a = GetTickCount64();
  g_sink->OnTestKeyDown(g_ctx, vk, lp, &t); if (t) g_sink->OnKeyDown(g_ctx, vk, lp, &d);
  if (t) g_claimed = true;
  if (!t || (!strict && !d)) SendMessageW(g_edit, c == '\b' ? WM_KEYDOWN : WM_CHAR, c, lp);  // 富文本框在 WM_KEYDOWN 里处理退格
  (void)a;
  BOOL u; g_sink->OnTestKeyUp(g_ctx, vk, lp | 0xC0000000, &u); if (u) g_sink->OnKeyUp(g_ctx, vk, lp | 0xC0000000, &u); Pump(30);
}
static void Esc() { BOOL t = 0, d; LPARAM lp = 1 | (1 << 16); g_sink->OnTestKeyDown(g_ctx, VK_ESCAPE, lp, &t); if (t) g_sink->OnKeyDown(g_ctx, VK_ESCAPE, lp, &d); Pump(50); }
// Ctrl+字母。输入法放行后由宿主执行：全选、粘贴一个“贴”、撤销（这里当作清空）
static void Ctrl(char c, bool strict) {
  BYTE old[256], ks[256]; GetKeyboardState(old); memcpy(ks, old, 256); ks[VK_CONTROL] = ks[VK_LCONTROL] = 0x80; SetKeyboardState(ks);
  const LPARAM lp = 1 | (MapVirtualKeyW(c, 0) << 16); BOOL t = FALSE, d = FALSE;
  g_sink->OnTestKeyDown(g_ctx, c, lp, &t); if (t) g_sink->OnKeyDown(g_ctx, c, lp, &d);
  SetKeyboardState(old);
  if (!t || (!strict && !d)) {
    if (c == 'A') SendMessageW(g_edit, EM_SETSEL, 0, -1);
    if (c == 'V') SendMessageW(g_edit, EM_REPLACESEL, TRUE, (LPARAM)L"贴");
    if (c == 'Z') SetWindowTextW(g_edit, L"");
  }
  Pump(30);
}
static int g_bad; static std::wstring g_want;
static void Case(const char* name, const wchar_t* want) { Pump(600); SetWindowTextW(g_edit, L""); Pump(50); printf("  %s：", name); g_want = want; }
// 组字里的空格只是显示用
static void Done() { std::wstring s; for (wchar_t c : Text()) if (c != L' ' && c != L'\r') s += c; const bool ok = s == g_want; if (!ok) g_bad++; char u[1024]{}; WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, u, 1023, 0, 0); printf("[%s]%s\n", u, ok ? "" : "  失败"); }
int wmain(int argc, wchar_t** argv) {
  setvbuf(stdout, 0, _IONBF, 0);
  if (argc < 5) return 87;
  SetConsoleOutputCP(65001); CoInitializeEx(0, COINIT_APARTMENTTHREADED); LoadLibraryW(L"msftedit.dll");
  const DWORD pid = _wtoi(argv[2]); g_pipe = argv[3];
  g_srv = OpenProcess(PROCESS_SUSPEND_RESUME | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
  g_sus = (NtFn)GetProcAddress(GetModuleHandleW(L"ntdll"), "NtSuspendProcess"); g_res = (NtFn)GetProcAddress(GetModuleHandleW(L"ntdll"), "NtResumeProcess");
  CreateThread(0, 0, [](LPVOID) -> DWORD { Sleep(35000); g_res(g_srv); g_res(g_srv); puts("看门狗：超时退出"); ExitProcess(9); }, 0, 0, 0);
  HMODULE m = LoadLibraryW(argv[1]); IUnknown* f = 0; DWORD ck;   // 只在本进程内用指定的输入法 DLL，不动系统注册
  auto gco = (HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, void**))GetProcAddress(m, "DllGetClassObject");
  gco(kTip, IID_IUnknown, (void**)&f); CoRegisterClassObject(kTip, f, CLSCTX_INPROC_SERVER, REGCLS_MULTIPLEUSE, &ck);
  // 连服务的是内核：外壳激活时才加载它，这里先加载好改接。同目录没有内核时，它就是原来的单个 DLL
  std::wstring core = argv[1]; core.resize(core.find_last_of(L"\\/") + 1); WIN32_FIND_DATAW fd; HMODULE worker = m;
  if (HANDLE fh = FindFirstFileW((core + L"SuzuTipCore-*.dll").c_str(), &fd); fh != INVALID_HANDLE_VALUE) { worker = LoadLibraryW((core + fd.cFileName).c_str()); FindClose(fh); }
  if (!worker) { puts("内核加载失败"); return 2; }
  printf("改接测试服务：%d 处\n", Patch(worker, "CreateFileW", (void*)MyCreate) + Patch(worker, "WaitNamedPipeW", (void*)MyWait));
  ITfThreadMgr* tm = 0; CoCreateInstance(CLSID_TF_ThreadMgr, 0, CLSCTX_INPROC_SERVER, IID_ITfThreadMgr, (void**)&tm); TfClientId cid; tm->Activate(&cid);
  tm->QueryInterface(IID_ITfKeystrokeMgr, (void**)&g_ks);
  HWND top = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"strict", WS_POPUP | WS_VISIBLE, -3000, -3000, 400, 100, 0, 0, 0, 0);
  g_edit = CreateWindowExW(0, L"RICHEDIT50W", L"", WS_CHILD | WS_VISIBLE | ES_MULTILINE, 0, 0, 400, 100, top, 0, 0, 0);
  SendMessageW(g_edit, EM_SETEDITSTYLE, SES_USECTF, SES_USECTF); SetFocus(g_edit); Pump(100);
  // 窗口不抢前台，系统不会替我们激活输入法，所以按系统的做法直接创建并激活它
  ITfClientId* ci = 0; tm->QueryInterface(IID_ITfClientId, (void**)&ci); TfClientId tid = 0; HRESULT hc = ci->GetClientId(kTip, &tid);
  IClassFactory* cf = 0; f->QueryInterface(IID_IClassFactory, (void**)&cf); ITfTextInputProcessorEx* tipx = 0; cf->CreateInstance(0, IID_ITfTextInputProcessorEx, (void**)&tipx);
  HRESULT hr = (g_tm.r = tm, tipx->ActivateEx(&g_tm, tid, 0)); tipx->QueryInterface(IID_ITfKeyEventSink, (void**)&g_sink);
  BOOL tf = 0; tm->IsThreadFocus(&tf); printf("GetClientId=0x%08lx id=%lu 线程焦点=%d\n", hc, tid, tf);
  Pump(400); ITfDocumentMgr* dm = 0; tm->GetFocus(&dm); if (dm) dm->GetTop(&g_ctx); wchar_t path[MAX_PATH]{}; HMODULE tip = GetModuleHandleW(L"SuzuTIP.dll"); if (tip) GetModuleFileNameW(tip, path, MAX_PATH);
  printf("激活 hr=0x%08lx 焦点文档=%d 输入法=%ls 服务pid=%lu\n", hr, dm != 0, path, pid);
  printf("转接次数=%d\n", g_redirected);
  if (!tip || !dm || !g_srv || !g_redirected) return 1;
  Pump(500);
  Case("服务正常", L"ni"); Key('n', true); Key('i', true); Done();
  if (!g_claimed) { puts("无效：输入法没有收键"); return 8; }
  Esc();
  for (const bool strict : {true, false}) {
    Case(strict ? "会丢键的宿主，空闲时卡住" : "普通宿主，空闲时卡住", L"hi");
    g_sus(g_srv); Key('h', strict); Key('i', strict); g_res(g_srv); Done();
    Case(strict ? "会丢键的宿主，打到一半时卡住" : "普通宿主，打到一半时卡住", L"nihaoma");
    for (char c : std::string("nihao")) Key(c, strict);
    g_sus(g_srv); Key('m', strict); Key('a', strict); g_res(g_srv); Done();
    Case("卡住时按 Esc 仍是取消", L"");
    Key('n', strict); Key('i', strict); g_sus(g_srv); Esc(); g_res(g_srv); Done();
  }
  for (const bool strict : {true, false}) {
    printf(strict ? "  会丢键的宿主，打字中按快捷键\n" : "  普通宿主，打字中按快捷键\n");
    auto typed = [&](const char* name, const wchar_t* want) { Case(name, want); SetWindowTextW(g_edit, L"已上屏"); SendMessageW(g_edit, EM_SETSEL, 3, 3); Key('n', strict); Key('i', strict); };
    typed("全选后退格，全部删掉", L""); Ctrl('A', strict); CHARRANGE sel{}; SendMessageW(g_edit, EM_EXGETSEL, 0, (LPARAM)&sel); printf("选中 %ld～%ld，", sel.cpMin, sel.cpMax); Key('\b', strict); Done(); Esc();
    typed("粘贴，拼音取消", L"已上屏贴"); Ctrl('V', strict); Done(); Esc();
    typed("撤销，只取消拼音", L"已上屏"); Ctrl('Z', strict); Done(); Esc();
    typed("复制，拼音还在", L"已上屏ni"); Ctrl('C', strict); Done(); Esc();
  }
  Case("打到一半时服务重启，接着打", L"nihao");
  Key('n', true); Key('i', true);
  TerminateProcess(g_srv, 1); WaitForSingleObject(g_srv, 3000); g_pipe = argv[4];
  for (char c : std::string("hao")) Key(c, true);
  Done(); Esc();
  printf("  再按 Esc 只取消新拼音，旧拼音已是普通文字："); g_want = L"ni"; Done();
  tipx->Deactivate(); tm->Deactivate(); printf(g_bad ? "失败 %d 项\n" : "不丢字测试通过\n", g_bad); return g_bad;
}
