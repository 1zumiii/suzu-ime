#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <suzu/win/protocol/messages.h>
#include <suzu/win/transport/pipe_client.h>

namespace suzu::win::tip {

// Manages the TIP's input-channel pipe connection, session lifecycle,
// focus generation fencing, and exponential reconnect backoff.
// Never replays unacknowledged keystrokes.
class IpcSessionClient {
 public:
  explicit IpcSessionClient(std::wstring pipe_override = {});
  ~IpcSessionClient();

  IpcSessionClient(const IpcSessionClient&) = delete;
  IpcSessionClient& operator=(const IpcSessionClient&) = delete;

  void Disconnect();
  void SetSecureMode(bool secure) noexcept { secure_mode_ = secure; }
  bool IsConnected() const noexcept { return pipe_.IsConnected() && session_id_ != 0; }
  uint32_t AdvanceFocusGeneration() noexcept;
  uint32_t focus_generation() const noexcept { return focus_gen_; }
  const std::string& server_instance_id() const noexcept { return server_instance_id_; }

  // Activates the session for the current focus_gen_. Returns false if server
  // is unavailable (caller should let keys pass through).
  bool Activate(const std::string& app_id,
                bool secure_input,
                protocol::SnapshotResponse& out_snap);

  bool Deactivate(protocol::SnapshotResponse& out_snap);

  // 忘掉上次 Activate 的参数（焦点离开时调用），之后重建会话不再补发。
  void ClearActivation() noexcept { have_activation_ = false; }

  // 按键之外也要恢复会话：服务重启后，英文模式下 TIP 不再发键，会一直不重连，
  // 镜像的中英文状态与新服务不一致。这里按退避节奏尝试重连（必要时拉起服务）。
  // 连接还在但服务已退出时先丢掉旧连接。返回 true 表示这次调用建出了新会话
  // （之后可 TakeRebuilt）；已连接且服务还在、或这次没连上，都返回 false。
  bool RestoreIfLost();
  // 会话是重建出来时取走一次：has_snapshot 为真表示补发 Activate 得到了服务端当前状态。
  bool TakeRebuilt(protocol::SnapshotResponse& out_snap, bool& has_snapshot) noexcept;

  // late_ms：这个键晚到了多少毫秒（KeyLag）。旧服务不认，不发。
  bool ProcessKey(int32_t keycode,
                  int32_t modifiers,
                  protocol::SnapshotResponse& out_snap,
                  int32_t late_ms = 0);
  // 停手后要一次补排（SUZU_CMD_REFRESH）。没有要补的时 handled 为 false。
  bool RefreshCandidates(protocol::SnapshotResponse& out_snap);
  // 服务认晚到时间和补排命令。
  bool CanCatchUp() const noexcept { return (server_caps_ & protocol::kCapCatchUp) != 0; }

  // 语音输入（kCapVoice）。服务不支持或没连上时返回 false。
  bool Voice(protocol::VoiceAction action, protocol::VoiceResponse& out);

  // 最近一次快照里的两个英文状态开关。旧服务不带，一直为 false。
  bool english_focus_hint() const noexcept { return english_focus_hint_; }
  bool english_idle_revert() const noexcept { return english_idle_revert_; }
  // 设置里把中英切换键改成了单独的 Ctrl。
  bool ctrl_switch() const noexcept { return ctrl_switch_; }
  // 停在英文时按了键，ms_ago 是已过去的毫秒数。回复里的 ascii_mode 是服务现在的状态。
  bool NoteEnglishKey(uint32_t ms_ago, protocol::SnapshotResponse& out_snap);
  // 焦点停在输入框里，问服务要不要提示“英”。
  bool ClaimFocusHint(protocol::SnapshotResponse& out_snap);

  // 保守判定当前进程是否受限于沙盒（AppContainer、Low-IL 或令牌查询失败均返回 true）。
  // 最终授权仍由服务端 .Menu 管道 DACL 与 Mandatory Label 强制执行。
  static bool IsCurrentProcessRestrictedForDesktopMenu() noexcept;
  // 桌面菜单命令是否会在后台启动或唤醒外部窗口（需要转交前台权限）。
  static bool ShouldAllowForegroundForCommand(
      protocol::InputMenuCommand cmd) noexcept;
  using AllowForegroundFn = void (*)() noexcept;
  static void SetAllowForegroundHookForTest(AllowForegroundFn fn) noexcept;

  // 输入管道菜单状态查询与命令执行；桌面管理命令走短连接 .Menu 管道，失败不影响主输入连接。
  // GetInputMenuState 不隐式重建会话，调用方须先完成 RestoreServerSession。
  bool CanInputMenu() const noexcept {
    return !secure_mode_ && (server_caps_ & protocol::kCapInputMenuState) != 0;
  }
  bool GetInputMenuState(protocol::InputMenuStateResponse& out,
                         uint32_t timeout_ms = 200);
  bool ExecuteInputMenuCommand(
      protocol::InputMenuCommand cmd,
      protocol::ExecuteInputMenuCommandResponse& out);

  bool SendCommand(int32_t command,
                   int32_t arg,
                   protocol::SnapshotResponse& out_snap);

  // 宿主里发生了核心看不到的编辑（SuzuHostEdit）。只记在内存里，不碰命名管道：连按退格只记净次数，
  // 有一次无法推算就整体记为无法推算。下一次按键、命令、推送上文或 FlushPending 时合成一条发出。
  // 新编辑让更早读到、还没发出的上文作废。
  void NoteHostEdit(int32_t kind);
  // 宿主没能写入这次上屏的文字（snap.commit_id）。同样只记在内存里，可在编辑会话里调用：
  // 核心把会话的下一次操作视为上屏成功，所以下一个请求（含切焦点、断开）发出前先回报。
  void NoteCommitFailed(uint64_t commit_id) noexcept {
    if (commit_id != 0) failed_commit_id_ = commit_id;
  }
  // 编辑后读到的光标前文字，等 FlushPending 时推送（新的一次覆盖旧的）。
  void SetPendingHostContext(int32_t source, bool secure_input, std::string text_before_cursor);
  bool HasPending() const noexcept { return HasPendingEdit() || pending_context_; }
  bool HasPendingEdit() const noexcept {
    return pending_backspaces_ > 0 || pending_words_ > 0 || pending_delete_ || pending_unsure_;
  }
  // 发出记下的编辑（至多一条命令），成功后再推上文。只在 TSF 编辑会话之外调用。
  void FlushPending();

  // 光标换词请求：用本对象自己的连接（握手后不建输入会话），一次性发请求收结果再关闭。
  // 与按键用的连接分开，可在后台线程里用（耗时可达数百毫秒）。成功返回 true；
  // out_lines 为空串表示没有可列的候选。被新请求取代、服务忙或没有推理引擎都返回 false。
  bool CursorSwapOnce(const std::string& text,
                      uint32_t cursor,
                      std::string& out_lines,
                      uint32_t timeout_ms);

  bool SetHostContext(int32_t source,
                      bool secure_input,
                      const std::string& text_before_cursor);

  // Error code of the last server ErrorResponse (kOk if the last exchange
  // got a normal reply or failed in transport).
  protocol::ErrorCode last_error() const noexcept { return last_error_; }

 private:
  enum class ExchangeResult { kOk, kServerError, kTransportFailed };

  // Sends one request and reads its reply. A server ErrorResponse is decoded
  // and reported as kServerError without dropping the connection (except
  // kSessionNotFound, which resets the session); transport problems drop the
  // connection and start backoff.
  ExchangeResult Exchange(protocol::MessageType request_type,
                          const std::vector<uint8_t>& payload,
                          protocol::MessageType expected_reply,
                          uint32_t timeout_ms,
                          protocol::Frame& out_reply);
  // reactivate：会话是重建出来的时候，补发上次的 Activate（应用名与密码框标志），
  // 免得服务端重启后新会话按“非密码框”处理。Activate 自己调用时不补发。
  bool EnsureSession(uint64_t now_ms, bool reactivate = true);
  // host_edit 非 0 时随命令带上（kCapKeyHostEdit），收到回复才算送到。
  bool SendCommandNow(int32_t command, int32_t arg, protocol::SnapshotResponse& out_snap,
                      int32_t host_edit = 0, uint32_t timeout_ms = 0);
  bool SetHostContextNow(int32_t source, bool secure_input, const std::string& text_before_cursor);
  // 记下的编辑合成一条发出。没有可发的或发出成功返回 true；失败时保留，不当作已同步。
  bool FlushPendingEdits();
  // 按键或命令之前。服务支持 kCapKeyHostEdit 时不单独发编辑，返回要随请求带上的参数（0 表示没有）；
  // 否则照旧单独发一条，返回 0。
  int32_t FlushBeforeRequest();
  int32_t PendingEditArg() const noexcept;
  // 随请求带上的编辑：送到则清掉；没送到按错误决定保留还是丢弃。
  void SettleCarriedEdit(bool delivered);
  // 编辑没送到：断线、会话失效、回复属于旧焦点时丢弃，服务忙等保留，下次再带。
  void KeepOrDropFailedEdits();
  void DropPending() noexcept;
  void FlushCommitFailure();
  bool SendActivate(protocol::SnapshotResponse& out_snap);
  void NoteEnglishPrefs(const protocol::SnapshotResponse& snap) noexcept;
  void HandleTransportFailure(uint64_t now_ms);
  uint32_t NextRequestId();
  static uint64_t NowMs() noexcept;

  std::wstring pipe_override_;
  bool secure_mode_ = false;
  transport::PipeClient pipe_;
  std::string server_instance_id_;
  bool english_focus_hint_ = false;
  bool english_idle_revert_ = false;
  bool ctrl_switch_ = false;
  uint64_t server_caps_ = 0;  // 握手协商出的能力
  uint64_t session_id_ = 0;
  uint32_t focus_gen_ = 1;
  uint32_t key_seq_ = 0;
  uint64_t context_gen_ = 0;
  uint32_t next_req_id_ = 1;
  uint32_t backoff_ms_ = 100;
  uint64_t next_retry_ms_ = 0;
  protocol::ErrorCode last_error_ = protocol::ErrorCode::kOk;
  // 最近一次 Activate 的参数，会话重建后补发。
  bool have_activation_ = false;
  std::string act_app_id_;
  bool act_secure_ = false;
  // 最近一次会话重建的结果，TakeRebuilt 取走。
  bool rebuilt_ = false;
  bool rebuilt_has_snap_ = false;
  protocol::SnapshotResponse rebuilt_snap_;
  // 还没发出的宿主编辑与上文，见 NoteHostEdit。
  int32_t pending_backspaces_ = 0;
  int32_t pending_words_ = 0;        // Ctrl+退格删了几个词
  bool pending_delete_ = false;
  bool pending_unsure_ = false;
  uint64_t failed_commit_id_ = 0;    // 还没回报的上屏失败，见 NoteCommitFailed
  bool host_edit_rejected_ = false;  // 服务不认这条命令（旧核心）：本连接不再发
  bool pending_context_ = false;
  int32_t pending_source_ = 0;
  bool pending_secure_ = false;
  std::string pending_text_;
};

}  // namespace suzu::win::tip
