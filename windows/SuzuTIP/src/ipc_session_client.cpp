#include "ipc_session_client.h"

#include "core_identity.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <new>
#include <string>
#include <utility>
#include <vector>

#include <suzu/win/protocol/errors.h>
#include <suzu/win/protocol/frame.h>
#include <suzu/win/transport/pipe_endpoint.h>

namespace suzu::win::tip {

namespace {

using namespace suzu::win::protocol;
using namespace suzu::win::transport;

ClientArch CurrentTipArch() noexcept {
#if defined(_M_IX86) || defined(__i386__)
  return ClientArch::kX86;
#elif defined(_M_X64) || defined(__x86_64__)
  return ClientArch::kX64;
#elif defined(_M_ARM64) || defined(__aarch64__)
  return ClientArch::kArm64;
#else
  return ClientArch::kUnknown;
#endif
}

// All calls run on the host's UI thread, so every wait is short. A key that
// misses its deadline is passed to the application unchanged.
// 在宿主 UI 线程上调用：连接只等一下（服务没启动时立即失败），握手各步共用一个总时限。
constexpr uint32_t kConnectTimeoutMs = 30;
constexpr uint32_t kHandshakeTimeoutMs = 500;
constexpr uint32_t kKeyTimeoutMs = 200;
constexpr uint32_t kMinBackoffMs = 100;
constexpr uint32_t kMaxBackoffMs = 5000;
// 服务还没起来（管道不存在）时试一次很便宜，不拉长间隔：装机、重启服务后按键要马上能用。
constexpr uint32_t kNoServerRetryMs = 250;
constexpr uint64_t kAutoLaunchCooldownMs = 5000;

// 低完整性进程，AppContainer 也在内。它启动的服务同样被关在沙盒里，读不了词库。
bool IsCurrentProcessSandboxed() noexcept {
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
    return false;
  }
  alignas(TOKEN_MANDATORY_LABEL) BYTE buf[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE]{};
  DWORD size = 0;
  bool sandboxed = false;
  if (GetTokenInformation(token, TokenIntegrityLevel, buf, sizeof(buf), &size)) {
    PSID sid = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buf)->Label.Sid;
    sandboxed = *GetSidSubAuthority(sid, *GetSidSubAuthorityCount(sid) - 1u) < SECURITY_MANDATORY_MEDIUM_RID;
  }
  CloseHandle(token);
  return sandboxed;
}

bool ExchangeTemporary(PipeClient& pipe,
                       MessageType req_type,
                       uint32_t req_id,
                       const std::vector<uint8_t>& payload,
                       MessageType expected_reply,
                       uint64_t deadline,
                       Frame& out_reply) {
  const uint64_t now0 = GetTickCount64();
  const uint32_t send_ms =
      now0 >= deadline ? 1u : static_cast<uint32_t>(deadline - now0);
  if (pipe.SendFrame(static_cast<uint16_t>(req_type), req_id, payload,
                     send_ms) != TransportStatus::kOk) {
    return false;
  }
  const uint64_t now1 = GetTickCount64();
  const uint32_t recv_ms =
      now1 >= deadline ? 1u : static_cast<uint32_t>(deadline - now1);
  return pipe.RecvFrame(out_reply, recv_ms) == TransportStatus::kOk &&
         out_reply.header.request_id == req_id &&
         out_reply.header.message_type == static_cast<uint16_t>(expected_reply);
}

bool IsCurrentProcessElevated() noexcept {
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
    return false;
  }
  TOKEN_ELEVATION elevation{};
  DWORD size = 0;
  const bool elevated =
      GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation),
                          &size) &&
      elevation.TokenIsElevated != 0;
  CloseHandle(token);
  return elevated;
}

bool TryAutoLaunchServer(uint64_t now_ms) noexcept {
  static std::atomic<uint64_t> last_launch_ms{0};
  uint64_t prev = last_launch_ms.load(std::memory_order_relaxed);
  if (prev != 0 && now_ms - prev < kAutoLaunchCooldownMs) {
    return false;
  }
  if (!last_launch_ms.compare_exchange_strong(prev, now_ms,
                                              std::memory_order_acq_rel)) {
    return false;
  }

  HMODULE self_mod = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCWSTR>(&TryAutoLaunchServer),
                          &self_mod) ||
      self_mod == nullptr) {
    return false;
  }

  wchar_t dll_path[MAX_PATH * 4]{};
  const DWORD n = GetModuleFileNameW(
      self_mod, dll_path, static_cast<DWORD>(std::size(dll_path)));
  if (n == 0 || n >= std::size(dll_path)) {
    return false;
  }

  // 布局：<install>\tip\x64\SuzuTIP.dll（0.1.26 起，由安装器复制）或
  // <install>\x64\SuzuTIP.dll（0.1.25 及以前）-> <install>\SuzuServer.exe。
  // 从 DLL 所在目录往上找两级。
  std::wstring install_dir(dll_path, n);
  std::wstring server_exe;
  for (int up = 0; up < 3 && server_exe.empty(); ++up) {
    const size_t slash = install_dir.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return false;
    install_dir.resize(slash);
    if (up == 0) continue;   // 第一次只去掉文件名
    const std::wstring candidate = install_dir + L"\\SuzuServer.exe";
    const DWORD attrs = GetFileAttributesW(candidate.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
      server_exe = candidate;
    }
  }
  if (server_exe.empty()) return false;

  // An elevated host would start the server elevated too; leave that case to
  // login autostart or the next normal-privilege app that types.
  // 沙盒里的程序同样留给它们去启动。
  if (IsCurrentProcessElevated() || IsCurrentProcessSandboxed()) {
    return false;
  }

  // CreateProcessW 可能要几十到几百毫秒，不在宿主 UI 线程上做。后台线程持有
  // 本 DLL 的一个引用，跑完用 FreeLibraryAndExitThread 释放，DLL 不会中途被卸载。
  struct LaunchArgs {
    std::wstring exe;
    std::wstring dir;
  };
  auto* args = new (std::nothrow) LaunchArgs{server_exe, install_dir};
  if (args == nullptr) return false;
  HMODULE pinned = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                          reinterpret_cast<LPCWSTR>(&TryAutoLaunchServer),
                          &pinned)) {
    delete args;
    return false;
  }
  HANDLE th = CreateThread(
      nullptr, 0,
      [](LPVOID p) -> DWORD {
        auto* a = static_cast<LaunchArgs*>(p);
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        const DWORD base_flags = DETACHED_PROCESS | CREATE_NO_WINDOW;
        // Break away from the host's job object so the server outlives the
        // host (some hosts use KILL_ON_JOB_CLOSE). Not every job allows
        // breakaway, so retry without the flag.
        BOOL ok = CreateProcessW(a->exe.c_str(), nullptr, nullptr, nullptr,
                                 FALSE, base_flags | CREATE_BREAKAWAY_FROM_JOB,
                                 nullptr, a->dir.c_str(), &si, &pi);
        if (!ok) {
          ok = CreateProcessW(a->exe.c_str(), nullptr, nullptr, nullptr, FALSE,
                              base_flags, nullptr, a->dir.c_str(), &si, &pi);
        }
        if (ok) {
          CloseHandle(pi.hThread);
          CloseHandle(pi.hProcess);
        }
        delete a;
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&TryAutoLaunchServer),
                           &self);
        FreeLibraryAndExitThread(self, 0);
      },
      args, 0, nullptr);
  if (th == nullptr) {
    delete args;
    FreeLibrary(pinned);
    return false;
  }
  CloseHandle(th);
  return true;
}

}  // namespace

IpcSessionClient::IpcSessionClient(std::wstring pipe_override)
    : pipe_override_(std::move(pipe_override)) {}

IpcSessionClient::~IpcSessionClient() { Disconnect(); }

uint64_t IpcSessionClient::NowMs() noexcept { return GetTickCount64(); }

uint32_t IpcSessionClient::AdvanceFocusGeneration() noexcept {
  ++focus_gen_;
  key_seq_ = 0;
  DropPending();  // 换了焦点：旧文档里的编辑与上文不再有意义
  return focus_gen_;
}

uint32_t IpcSessionClient::NextRequestId() {
  // Request ids are never reused within a connection. 2^32 requests on one
  // connection is not reachable in practice; wrap to 1 rather than tearing
  // the connection down in the middle of a request.
  if (next_req_id_ == 0 || next_req_id_ == 0xFFFFFFFFu) {
    next_req_id_ = 1;
  }
  return next_req_id_++;
}

void IpcSessionClient::Disconnect() {
  DropPending();
  FlushCommitFailure();
  if (pipe_.IsConnected() && session_id_ != 0) {
    std::vector<uint8_t> payload;
    if (EncodeDestroySessionRequest(DestroySessionRequest{session_id_},
                                    payload) == ErrorCode::kOk) {
      // Fire and forget: the server also destroys sessions when the pipe closes.
      pipe_.SendFrame(static_cast<uint16_t>(MessageType::kDestroySessionRequest),
                      NextRequestId(), payload, 50);
    }
  }
  pipe_.Close();
  session_id_ = 0;
  next_req_id_ = 1;
}

void IpcSessionClient::HandleTransportFailure(uint64_t now_ms) {
  pipe_.Close();
  session_id_ = 0;
  next_req_id_ = 1;
  next_retry_ms_ = now_ms + backoff_ms_;
  backoff_ms_ = std::min(backoff_ms_ * 2u, kMaxBackoffMs);
}

IpcSessionClient::ExchangeResult IpcSessionClient::Exchange(
    MessageType request_type,
    const std::vector<uint8_t>& payload,
    MessageType expected_reply,
    uint32_t timeout_ms,
    Frame& out_reply) {
  last_error_ = ErrorCode::kOk;
  const uint32_t req_id = NextRequestId();
  // timeout_ms 是发送加接收的总时限，不是各自的时限。
  const uint64_t deadline = NowMs() + timeout_ms;
  if (pipe_.SendFrame(static_cast<uint16_t>(request_type), req_id, payload,
                      timeout_ms) != TransportStatus::kOk) {
    HandleTransportFailure(NowMs());
    return ExchangeResult::kTransportFailed;
  }
  const uint64_t now = NowMs();
  const uint32_t recv_ms =
      now >= deadline ? 1u : static_cast<uint32_t>(deadline - now);
  if (pipe_.RecvFrame(out_reply, recv_ms) != TransportStatus::kOk ||
      out_reply.header.request_id != req_id) {
    HandleTransportFailure(NowMs());
    return ExchangeResult::kTransportFailed;
  }
  if (out_reply.header.message_type ==
      static_cast<uint16_t>(MessageType::kErrorResponse)) {
    ErrorResponse err;
    if (DecodeErrorResponse(out_reply.payload, err) != ErrorCode::kOk) {
      HandleTransportFailure(NowMs());
      return ExchangeResult::kTransportFailed;
    }
    last_error_ = err.code;
    if (err.code == ErrorCode::kSessionNotFound) {
      // The server lost our session (e.g. it restarted its core). Reconnect
      // on the next call without backoff; the stream itself is fine.
      pipe_.Close();
      session_id_ = 0;
      next_req_id_ = 1;
    }
    // Other server errors (not ready while deploying, queue full, ...) keep
    // the connection: the key is simply not handled this time.
    return ExchangeResult::kServerError;
  }
  if (out_reply.header.message_type != static_cast<uint16_t>(expected_reply)) {
    HandleTransportFailure(NowMs());
    return ExchangeResult::kTransportFailed;
  }
  return ExchangeResult::kOk;
}

bool IpcSessionClient::EnsureSession(uint64_t now_ms, bool reactivate) {
  if (pipe_.IsConnected() && session_id_ != 0) {
    return true;
  }
  if (now_ms < next_retry_ms_) {
    return false;
  }

  rebuilt_ = false;
  rebuilt_has_snap_ = false;
  pipe_.Close();
  session_id_ = 0;
  next_req_id_ = 1;

  const std::wstring target = pipe_override_.empty()
                                  ? BuildDefaultInputPipeName()
                                  : pipe_override_;
  if (target.empty()) {
    HandleTransportFailure(now_ms);
    return false;
  }

  const TransportStatus conn_st = pipe_.Connect(target, kConnectTimeoutMs);
  if (conn_st != TransportStatus::kOk) {
    // 拒绝访问说明服务在跑、只是这个进程连不上，拉起新服务没有用。
    if (!secure_mode_ && conn_st != TransportStatus::kAccessDenied && pipe_override_.empty() &&
        TryAutoLaunchServer(now_ms)) {
      pipe_.Close();
      session_id_ = 0;
      next_req_id_ = 1;
      // Server just launched asynchronously; retry shortly on the next key.
      next_retry_ms_ = now_ms + 250;
      backoff_ms_ = kMinBackoffMs;
      return false;
    }
    HandleTransportFailure(now_ms);
    if (conn_st == TransportStatus::kConnectFailed) {
      next_retry_ms_ = now_ms + kNoServerRetryMs;
      backoff_ms_ = kMinBackoffMs;
    }
    return false;
  }

  // 1. Hello handshake (v1.1 with kCapInputSession).
  HelloRequest hello;
  hello.channel = ChannelKind::kInput;
  hello.client_arch = CurrentTipArch();
  hello.protocol_major = kProtocolMajorV1;
  hello.min_minor = kProtocolMinorV1;
  hello.max_minor = kProtocolMinorV1;
  hello.capabilities = kCapPing | kCapInputSession | kCapKeyHostEdit | kCapPageCommit | kCapCatchUp | kCapVoice;
  if (!secure_mode_) hello.capabilities |= kCapInputMenuState;
  hello.client_name = ClientName();

  std::vector<uint8_t> payload;
  if (EncodeHelloRequest(hello, payload) != ErrorCode::kOk) {
    HandleTransportFailure(now_ms);
    return false;
  }
  // 握手两步共用 kHandshakeTimeoutMs。
  const uint64_t hs_deadline = NowMs() + kHandshakeTimeoutMs;
  auto hs_remaining = [hs_deadline]() -> uint32_t {
    const uint64_t t = NowMs();
    return t >= hs_deadline ? 1u : static_cast<uint32_t>(hs_deadline - t);
  };
  Frame reply;
  ExchangeResult r = Exchange(MessageType::kHelloRequest, payload,
                              MessageType::kHelloResponse, hs_remaining(),
                              reply);
  if (r != ExchangeResult::kOk) {
    // Transport failures already closed the pipe and started backoff.
    if (r == ExchangeResult::kServerError) HandleTransportFailure(now_ms);
    return false;
  }
  HelloResponse hello_resp;
  if (DecodeHelloResponse(reply.payload, hello_resp) != ErrorCode::kOk ||
      (hello_resp.capabilities & kCapInputSession) == 0) {
    HandleTransportFailure(now_ms);
    return false;
  }

  // 2. Create a fresh session on the connected server instance.
  r = Exchange(MessageType::kCreateSessionRequest, {},
               MessageType::kCreateSessionResponse, hs_remaining(), reply);
  if (r != ExchangeResult::kOk) {
    if (r == ExchangeResult::kServerError) HandleTransportFailure(now_ms);
    return false;
  }
  CreateSessionResponse create_resp;
  if (DecodeCreateSessionResponse(reply.payload, create_resp) !=
          ErrorCode::kOk ||
      create_resp.session_id == 0) {
    HandleTransportFailure(now_ms);
    return false;
  }

  server_instance_id_ = hello_resp.server_instance_id;
  server_caps_ = hello_resp.capabilities;
  session_id_ = create_resp.session_id;
  failed_commit_id_ = 0;        // 提交号属于旧会话
  host_edit_rejected_ = false;  // 新会话：服务可能已换成新核心
  backoff_ms_ = kMinBackoffMs;
  next_retry_ms_ = 0;
  rebuilt_ = true;
  rebuilt_has_snap_ = false;
  if (reactivate && have_activation_) {
    SnapshotResponse snap;
    if (!SendActivate(snap)) {
      // 补发失败就不用这个会话：密码框标志没送到，不能按普通输入框打字。
      rebuilt_ = false;
      HandleTransportFailure(NowMs());
      return false;
    }
    rebuilt_snap_ = std::move(snap);
    rebuilt_has_snap_ = true;
  }
  return true;
}

bool IpcSessionClient::RestoreIfLost() {
  if (IsConnected()) {
    if (pipe_.IsPeerAlive()) {
      return false;
    }
    // 服务已退出，句柄却还像连着：不等下一次收发才发现。不加退避，立刻重连或拉起。
    pipe_.Close();
    session_id_ = 0;
    next_req_id_ = 1;
  }
  return EnsureSession(NowMs());
}

bool IpcSessionClient::TakeRebuilt(SnapshotResponse& out_snap,
                                   bool& has_snapshot) noexcept {
  if (!rebuilt_) return false;
  rebuilt_ = false;
  has_snapshot = rebuilt_has_snap_;
  if (rebuilt_has_snap_) out_snap = std::move(rebuilt_snap_);
  rebuilt_has_snap_ = false;
  return true;
}

bool IpcSessionClient::Activate(const std::string& app_id,
                                bool secure_input,
                                SnapshotResponse& out_snap) {
  // 先记下参数：这次连不上，下次按键重建会话时也会按它补发。
  have_activation_ = true;
  act_app_id_ = app_id;
  act_secure_ = secure_input;
  if (!EnsureSession(NowMs(), /*reactivate=*/false)) {
    return false;
  }
  const bool ok = SendActivate(out_snap);
  rebuilt_ = false;  // 调用方自己处理 Activate 的结果
  rebuilt_has_snap_ = false;
  return ok;
}

bool IpcSessionClient::SendActivate(SnapshotResponse& out_snap) {
  FlushCommitFailure();
  if (!IsConnected()) {
    return false;
  }
  ActivateSessionRequest req;
  req.session_id = session_id_;
  req.focus_gen = focus_gen_;
  req.secure_input = act_secure_;
  req.app_id = act_app_id_;

  std::vector<uint8_t> payload;
  if (EncodeActivateSessionRequest(req, payload) != ErrorCode::kOk) {
    return false;
  }
  Frame reply;
  if (Exchange(MessageType::kActivateSessionRequest, payload,
               MessageType::kSnapshotResponse, kKeyTimeoutMs,
               reply) != ExchangeResult::kOk) {
    return false;
  }
  SnapshotResponse snap;
  if (DecodeSnapshotResponse(reply.payload, snap) != ErrorCode::kOk ||
      snap.focus_gen != focus_gen_) {
    return false;
  }
  NoteEnglishPrefs(snap);
  out_snap = std::move(snap);
  return true;
}

bool IpcSessionClient::Deactivate(SnapshotResponse& out_snap) {
  have_activation_ = false;
  FlushCommitFailure();
  if (!IsConnected()) {
    return false;
  }
  DeactivateSessionRequest req{session_id_, focus_gen_};
  std::vector<uint8_t> payload;
  if (EncodeDeactivateSessionRequest(req, payload) != ErrorCode::kOk) {
    return false;
  }
  Frame reply;
  if (Exchange(MessageType::kDeactivateSessionRequest, payload,
               MessageType::kSnapshotResponse, kKeyTimeoutMs,
               reply) != ExchangeResult::kOk) {
    return false;
  }
  return DecodeSnapshotResponse(reply.payload, out_snap) == ErrorCode::kOk;
}

bool IpcSessionClient::ProcessKey(int32_t keycode,
                                  int32_t modifiers,
                                  SnapshotResponse& out_snap,
                                  int32_t late_ms) {
  if (!EnsureSession(NowMs())) {
    return false;
  }

  // 先让核心知道按键之前宿主里发生的编辑，再处理这个键。服务支持时编辑随按键一起发：
  // 两者在服务端同一次核心调用里处理，要么都生效要么都没生效，按键不会落到仍信任旧上文的会话里。
  const int32_t edit = FlushBeforeRequest();
  if (!IsConnected()) {
    return false;
  }
  const uint32_t gen = focus_gen_;
  const uint32_t seq = ++key_seq_;
  ProcessKeyRequest req{session_id_, gen, seq, keycode, modifiers, edit,
                        CanCatchUp() ? late_ms : 0};
  std::vector<uint8_t> payload;
  if (EncodeProcessKeyRequest(req, payload) != ErrorCode::kOk) {
    return false;
  }
  // A timed-out key is never replayed: the connection is dropped and the key
  // goes to the application.
  Frame reply;
  const bool delivered = Exchange(MessageType::kProcessKeyRequest, payload,
                                  MessageType::kSnapshotResponse, kKeyTimeoutMs,
                                  reply) == ExchangeResult::kOk;
  if (edit != 0) SettleCarriedEdit(delivered);
  if (!delivered) {
    return false;
  }
  SnapshotResponse snap;
  if (DecodeSnapshotResponse(reply.payload, snap) != ErrorCode::kOk) {
    return false;
  }
  // Discard stale responses if focus changed while waiting.
  if (snap.focus_gen != focus_gen_ || snap.key_seq != seq) {
    return false;
  }
  NoteEnglishPrefs(snap);
  out_snap = std::move(snap);
  return true;
}

bool IpcSessionClient::SendCommand(int32_t command,
                                   int32_t arg,
                                   SnapshotResponse& out_snap) {
  const int32_t edit = FlushBeforeRequest();
  return SendCommandNow(command, arg, out_snap, edit);
}

bool IpcSessionClient::RefreshCandidates(SnapshotResponse& out_snap) {
  // 超时会断开连接、放弃正在打的拼音。补排要等模型，慢电脑上可能比一个键的时限久，放宽一些。
  constexpr int32_t kCmdRefresh = 9;  // SUZU_CMD_REFRESH
  constexpr uint32_t kRefreshTimeoutMs = 1000;
  const int32_t edit = FlushBeforeRequest();
  return SendCommandNow(kCmdRefresh, 0, out_snap, edit, kRefreshTimeoutMs);
}

void IpcSessionClient::NoteEnglishPrefs(const SnapshotResponse& snap) noexcept {
  english_focus_hint_ = snap.english_focus_hint;
  english_idle_revert_ = snap.english_idle_revert;
  ctrl_switch_ = snap.ctrl_switch;
}

bool IpcSessionClient::Voice(VoiceAction action, VoiceResponse& out) {
  out = {};
  if (!IsConnected() || (server_caps_ & kCapVoice) == 0) return false;
  std::vector<uint8_t> payload;
  Frame reply;
  EncodeVoiceRequest(VoiceRequest{action}, payload);
  // 开始时可能要拉起识别进程，比一个键的时限放宽一些
  const uint32_t timeout_ms = action == VoiceAction::kStart ? 1500 : 500;
  return Exchange(MessageType::kVoiceRequest, payload, MessageType::kVoiceResponse, timeout_ms, reply) ==
             ExchangeResult::kOk &&
         DecodeVoiceResponse(reply.payload, out) == ErrorCode::kOk;
}

bool IpcSessionClient::NoteEnglishKey(uint32_t ms_ago, SnapshotResponse& out_snap) {
  return SendCommandNow(kCmdEnglishKey, static_cast<int32_t>(ms_ago), out_snap);
}

bool IpcSessionClient::IsCurrentProcessRestrictedForDesktopMenu() noexcept {
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
    return true;  // fail-closed
  }
  DWORD is_ac = 0;
  DWORD len = 0;
  const bool got_ac =
      GetTokenInformation(token, TokenIsAppContainer, &is_ac, sizeof(is_ac),
                          &len) != FALSE;
  alignas(TOKEN_MANDATORY_LABEL)
      BYTE buf[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE]{};
  DWORD il_size = 0;
  const bool got_il =
      GetTokenInformation(token, TokenIntegrityLevel, buf, sizeof(buf),
                          &il_size) != FALSE;
  CloseHandle(token);
  if (!got_ac || is_ac != 0 || !got_il) {
    return true;  // fail-closed
  }
  PSID sid = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buf)->Label.Sid;
  if (!sid) return true;
  const UCHAR count = *GetSidSubAuthorityCount(sid);
  if (count == 0) return true;
  const DWORD rid = *GetSidSubAuthority(sid, count - 1u);
  return rid < SECURITY_MANDATORY_MEDIUM_RID;
}

namespace {
std::atomic<IpcSessionClient::AllowForegroundFn> g_allow_foreground_hook{
    nullptr};

void GrantForegroundForDesktopLaunch() noexcept {
  if (auto hook = g_allow_foreground_hook.load(std::memory_order_acquire)) {
    hook();
    return;
  }
  (void)::AllowSetForegroundWindow(ASFW_ANY);
}
}  // namespace

bool IpcSessionClient::ShouldAllowForegroundForCommand(
    InputMenuCommand cmd) noexcept {
  return cmd == InputMenuCommand::kOpenSettings ||
         cmd == InputMenuCommand::kOpenUserDir;
}

void IpcSessionClient::SetAllowForegroundHookForTest(
    AllowForegroundFn fn) noexcept {
  g_allow_foreground_hook.store(fn, std::memory_order_release);
}

bool IpcSessionClient::GetInputMenuState(InputMenuStateResponse& out,
                                         uint32_t timeout_ms) {
  out = {};
  if (secure_mode_ || !IsConnected() ||
      (server_caps_ & kCapInputMenuState) == 0) {
    return false;
  }
  std::vector<uint8_t> payload;
  if (EncodeGetInputMenuStateRequest(GetInputMenuStateRequest{session_id_},
                                     payload) != ErrorCode::kOk) {
    return false;
  }
  Frame reply;
  return Exchange(MessageType::kGetInputMenuStateRequest, payload,
                  MessageType::kInputMenuStateResponse, timeout_ms,
                  reply) == ExchangeResult::kOk &&
         DecodeInputMenuStateResponse(reply.payload, out) == ErrorCode::kOk;
}

bool IpcSessionClient::ExecuteInputMenuCommand(
    InputMenuCommand cmd,
    ExecuteInputMenuCommandResponse& out) {
  out = {};
  if (secure_mode_) return false;

  if (IsInputOptionMenuCommand(cmd)) {
    if (!IsConnected() || (server_caps_ & kCapInputMenuState) == 0) {
      return false;
    }
    std::vector<uint8_t> payload;
    if (EncodeExecuteInputMenuCommandRequest(
            ExecuteInputMenuCommandRequest{session_id_, cmd}, payload) !=
        ErrorCode::kOk) {
      return false;
    }
    Frame reply;
    return Exchange(MessageType::kExecuteInputMenuCommandRequest, payload,
                    MessageType::kExecuteInputMenuCommandResponse,
                    kKeyTimeoutMs, reply) == ExchangeResult::kOk &&
           DecodeExecuteInputMenuCommandResponse(reply.payload, out) ==
               ErrorCode::kOk;
  }

  if (IsDesktopMenuCommand(cmd)) {
    if (IsCurrentProcessRestrictedForDesktopMenu()) {
      return false;
    }
    const std::wstring base = pipe_override_.empty()
                                  ? BuildDefaultInputPipeName()
                                  : pipe_override_;
    if (base.empty()) return false;
    const std::wstring menu_pipe_name = base + L".Menu";

    constexpr uint32_t kMenuConnectTimeoutMs = 50;
    constexpr uint32_t kMenuTotalTimeoutMs = 300;
    PipeClient menu_pipe;
    if (menu_pipe.Connect(menu_pipe_name, kMenuConnectTimeoutMs, 0) !=
        TransportStatus::kOk) {
      return false;
    }
    const uint64_t deadline = NowMs() + kMenuTotalTimeoutMs;

    HelloRequest hello;
    hello.channel = ChannelKind::kMenu;
    hello.client_arch = CurrentTipArch();
    hello.protocol_major = kProtocolMajorV1;
    hello.min_minor = kProtocolMinorV1;
    hello.max_minor = kProtocolMinorV1;
    hello.capabilities = kCapPing | kCapDesktopMenu;
    hello.client_name = ClientName();

    std::vector<uint8_t> payload;
    Frame reply;
    if (EncodeHelloRequest(hello, payload) != ErrorCode::kOk ||
        !ExchangeTemporary(menu_pipe, MessageType::kHelloRequest, 1, payload,
                           MessageType::kHelloResponse, deadline, reply)) {
      return false;
    }
    HelloResponse hello_resp;
    if (DecodeHelloResponse(reply.payload, hello_resp) != ErrorCode::kOk ||
        (hello_resp.capabilities & kCapDesktopMenu) == 0) {
      return false;
    }

    if (ShouldAllowForegroundForCommand(cmd)) {
      GrantForegroundForDesktopLaunch();
    }

    payload.clear();
    if (EncodeExecuteInputMenuCommandRequest(
            ExecuteInputMenuCommandRequest{0, cmd}, payload) !=
        ErrorCode::kOk ||
        !ExchangeTemporary(menu_pipe,
                           MessageType::kExecuteInputMenuCommandRequest, 2,
                           payload,
                           MessageType::kExecuteInputMenuCommandResponse,
                           deadline, reply)) {
      return false;
    }
    return DecodeExecuteInputMenuCommandResponse(reply.payload, out) ==
           ErrorCode::kOk;
  }

  return false;
}

bool IpcSessionClient::ClaimFocusHint(SnapshotResponse& out_snap) {
  return SendCommandNow(kCmdFocusHint, 0, out_snap);
}

void IpcSessionClient::FlushCommitFailure() {
  const uint64_t commit_id = std::exchange(failed_commit_id_, 0);
  if (commit_id == 0 || !IsConnected() || (server_caps_ & kCapPageCommit) == 0) {
    return;
  }
  std::vector<uint8_t> payload;
  Frame reply;
  if (EncodeCommitResultRequest(CommitResultRequest{session_id_, commit_id, false}, payload) ==
      ErrorCode::kOk) {
    Exchange(MessageType::kCommitResultRequest, payload, MessageType::kAckResponse,
             kKeyTimeoutMs, reply);
  }
}

int32_t IpcSessionClient::FlushBeforeRequest() {
  FlushCommitFailure();
  // 有编辑时只发编辑：编辑之后读到的上文可能早于编辑落地，不随请求发出，
  // 交给去抖定时器或上屏后的重读。没有编辑时把记下的上文先推上去。
  if (!HasPendingEdit()) {
    FlushPending();
    return 0;
  }
  pending_context_ = false;
  pending_text_.clear();
  if ((server_caps_ & kCapKeyHostEdit) != 0) {
    return PendingEditArg();  // 随请求带上，不多一次往返
  }
  FlushPendingEdits();  // 旧服务：单独发一条（这样的服务也不认这条命令，见 FlushPendingEdits）
  return 0;
}

bool IpcSessionClient::SendCommandNow(int32_t command,
                                      int32_t arg,
                                      SnapshotResponse& out_snap,
                                      int32_t host_edit,
                                      uint32_t timeout_ms) {
  if (!IsConnected()) {
    return false;
  }
  const uint32_t gen = focus_gen_;
  const uint32_t seq = ++key_seq_;
  CommandRequest req{session_id_, gen, seq, command, arg, host_edit};
  std::vector<uint8_t> payload;
  if (EncodeCommandRequest(req, payload) != ErrorCode::kOk) {
    return false;
  }
  Frame reply;
  const bool delivered = Exchange(MessageType::kCommandRequest, payload,
                                  MessageType::kSnapshotResponse,
                                  timeout_ms != 0 ? timeout_ms : kKeyTimeoutMs,
                                  reply) == ExchangeResult::kOk;
  if (host_edit != 0) SettleCarriedEdit(delivered);
  if (!delivered) {
    return false;
  }
  SnapshotResponse snap;
  if (DecodeSnapshotResponse(reply.payload, snap) != ErrorCode::kOk ||
      snap.focus_gen != focus_gen_) {
    return false;
  }
  NoteEnglishPrefs(snap);
  out_snap = std::move(snap);
  return true;
}

bool IpcSessionClient::CursorSwapOnce(const std::string& text,
                                      uint32_t cursor,
                                      std::string& out_lines,
                                      uint32_t timeout_ms) {
  out_lines.clear();
  const std::wstring target = pipe_override_.empty()
                                  ? BuildDefaultInputPipeName()
                                  : pipe_override_;
  if (target.empty() ||
      pipe_.Connect(target, kConnectTimeoutMs) != TransportStatus::kOk) {
    pipe_.Close();
    return false;
  }
  const uint64_t deadline = NowMs() + timeout_ms;
  auto remaining = [deadline]() -> uint32_t {
    const uint64_t t = NowMs();
    return t >= deadline ? 1u : static_cast<uint32_t>(deadline - t);
  };

  HelloRequest hello;
  hello.channel = ChannelKind::kInput;
  hello.client_arch = CurrentTipArch();
  hello.protocol_major = kProtocolMajorV1;
  hello.min_minor = kProtocolMinorV1;
  hello.max_minor = kProtocolMinorV1;
  hello.capabilities = kCapPing | kCapInputSession;
  hello.client_name = ClientName();

  bool ok = false;
  std::vector<uint8_t> payload;
  Frame reply;
  if (EncodeHelloRequest(hello, payload) == ErrorCode::kOk &&
      Exchange(MessageType::kHelloRequest, payload,
               MessageType::kHelloResponse, remaining(), reply) ==
          ExchangeResult::kOk) {
    CursorSwapRequest req;
    req.cursor = cursor;
    req.text = text;
    if (EncodeCursorSwapRequest(req, payload) == ErrorCode::kOk &&
        Exchange(MessageType::kCursorSwapRequest, payload,
                 MessageType::kCursorSwapResponse, remaining(), reply) ==
            ExchangeResult::kOk) {
      CursorSwapResponse resp;
      if (DecodeCursorSwapResponse(reply.payload, resp) == ErrorCode::kOk) {
        out_lines = std::move(resp.lines);
        ok = true;
      }
    }
  }
  pipe_.Close();
  session_id_ = 0;
  next_req_id_ = 1;
  return ok;
}

namespace {
// SUZU_CMD_HOST_EDIT、SuzuHostEdit 与 SUZU_HOST_EDIT_ARG，见 suzu_core.h（TIP 不依赖核心头文件）
constexpr int32_t kCmdHostEdit = 10;
constexpr int32_t kHostEditBackspace = 1;
constexpr int32_t kHostEditDelete = 2;
constexpr int32_t kHostEditOther = 3;
constexpr int32_t kHostEditWord = 4;
constexpr int32_t kHostEditMaxRepeat = 64;
constexpr int32_t HostEditArg(int32_t kind, int32_t count) { return kind | ((count - 1) << 8); }
}  // namespace

void IpcSessionClient::NoteHostEdit(int32_t kind) {
  if (!IsConnected() || host_edit_rejected_) {
    return;
  }
  // 早先读到的上文不覆盖这次编辑，不能再发
  pending_context_ = false;
  pending_text_.clear();
  if (kind == kHostEditBackspace) {
    if (pending_backspaces_ < kHostEditMaxRepeat) ++pending_backspaces_;  // 再多核心也推算不了上文
  } else if (kind == kHostEditWord) {
    if (pending_words_ < kHostEditMaxRepeat) ++pending_words_;
  } else if (kind == kHostEditDelete) {
    pending_delete_ = true;  // 选区已收拢时光标前的文字不变，只需让快照作废
  } else {
    pending_unsure_ = true;
  }
}

void IpcSessionClient::SetPendingHostContext(int32_t source,
                                             bool secure_input,
                                             std::string text_before_cursor) {
  if (!IsConnected()) {
    return;
  }
  pending_context_ = true;
  pending_source_ = source;
  pending_secure_ = secure_input;
  pending_text_ = std::move(text_before_cursor);
}

void IpcSessionClient::DropPending() noexcept {
  pending_backspaces_ = pending_words_ = 0;
  pending_delete_ = false;
  pending_unsure_ = false;
  pending_context_ = false;
  pending_text_.clear();
}

int32_t IpcSessionClient::PendingEditArg() const noexcept {
  if (pending_unsure_) return HostEditArg(kHostEditOther, 1);
  if (pending_words_ > 0) return HostEditArg(kHostEditWord, pending_words_);  // 与退格混着按时，说得准的只有这么多
  if (pending_backspaces_ > 0) return HostEditArg(kHostEditBackspace, pending_backspaces_);
  return HostEditArg(kHostEditDelete, 1);
}

void IpcSessionClient::SettleCarriedEdit(bool delivered) {
  if (delivered) {
    pending_backspaces_ = pending_words_ = 0;
    pending_delete_ = false;
    pending_unsure_ = false;
  } else {
    KeepOrDropFailedEdits();
  }
}

bool IpcSessionClient::FlushPendingEdits() {
  FlushCommitFailure();
  if (!HasPendingEdit()) {
    return true;
  }
  SnapshotResponse ignored;
  if (SendCommandNow(kCmdHostEdit, PendingEditArg(), ignored)) {
    pending_backspaces_ = pending_words_ = 0;
    pending_delete_ = false;
    pending_unsure_ = false;
    return true;
  }
  KeepOrDropFailedEdits();
  return false;
}

void IpcSessionClient::KeepOrDropFailedEdits() {
  if (!IsConnected()) {
    DropPending();  // 重连后是新会话，没有旧上文可用
    return;
  }
  switch (last_error()) {
    case ErrorCode::kMalformedPayload:
      // 服务不认这条命令（旧核心）：本连接不再发，免得每个键白跑一趟
      host_edit_rejected_ = true;
      DropPending();
      break;
    case ErrorCode::kOk:              // 回复属于旧焦点
    case ErrorCode::kSessionNotFound:  // 会话会重建，新会话没有旧上文
      DropPending();
      break;
    default:
      break;  // 服务忙、没准备好等：保留，下次再发
  }
}

void IpcSessionClient::FlushPending() {
  if (!HasPending()) {
    return;
  }
  if (!IsConnected()) {
    DropPending();
    return;
  }
  if (!FlushPendingEdits()) {
    return;  // 编辑没送到：上文留着，不能抢在编辑前面
  }
  if (pending_context_ && IsConnected()) {
    pending_context_ = false;
    std::string text;
    text.swap(pending_text_);
    SetHostContextNow(pending_source_, pending_secure_, text);
  }
}

bool IpcSessionClient::SetHostContext(int32_t source,
                                      bool secure_input,
                                      const std::string& text_before_cursor) {
  // 这次读到的上文比记下的新：记下的上文作废。编辑没送到时不推，免得之后补发的编辑盖掉这份新上文
  pending_context_ = false;
  pending_text_.clear();
  if (!FlushPendingEdits()) {
    return false;
  }
  return SetHostContextNow(source, secure_input, text_before_cursor);
}

bool IpcSessionClient::SetHostContextNow(int32_t source,
                                         bool secure_input,
                                         const std::string& text_before_cursor) {
  if (!IsConnected()) {
    return false;
  }
  SetHostContextRequest req;
  req.session_id = session_id_;
  req.focus_gen = focus_gen_;
  req.generation = ++context_gen_;
  req.source = secure_input ? 0 : source;
  req.secure_input = secure_input;
  req.text_before_cursor = secure_input ? std::string() : text_before_cursor;

  std::vector<uint8_t> payload;
  if (EncodeSetHostContextRequest(req, payload) != ErrorCode::kOk) {
    return false;
  }
  Frame reply;
  return Exchange(MessageType::kSetHostContextRequest, payload,
                  MessageType::kAckResponse, kKeyTimeoutMs,
                  reply) == ExchangeResult::kOk;
}

}  // namespace suzu::win::tip
