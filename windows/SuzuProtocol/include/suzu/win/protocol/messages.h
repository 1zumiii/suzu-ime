#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <suzu/win/protocol/errors.h>

namespace suzu::win::protocol {

inline constexpr uint16_t kProtocolMajorV1 = 1;
inline constexpr uint16_t kProtocolMinorV0 = 0;
inline constexpr uint16_t kProtocolMinorV1 = 1;
inline constexpr uint16_t kProtocolMinorV2 = 2;

enum class ChannelKind : uint8_t {
  kInput = 1,
  kControl = 2,
  kMenu = 3,
};

enum class ClientArch : uint8_t {
  kUnknown = 0,
  kX86 = 1,
  kX64 = 2,
  kArm64 = 3,
};

inline constexpr uint64_t kCapNone = 0;
inline constexpr uint64_t kCapPing = 1ull << 0;
inline constexpr uint64_t kCapInputSession = 1ull << 1;
inline constexpr uint64_t kCapControlStatus = 1ull << 2;
inline constexpr uint64_t kCapControlManage = 1ull << 3;
// ProcessKey 与 Command 请求可在末尾带 host_edit（SUZU_HOST_EDIT_ARG）：服务先在同一次核心调用里
// 作废上文，再处理按键或命令。只在握手双方都声明此能力时发送，旧服务的严格解码不会见到多出的字段。
inline constexpr uint64_t kCapKeyHostEdit = 1ull << 4;
// 快照末尾可带 page_token 与 commit_id，Command 请求可带 page_token，并可发 CommitResult。
// 同样只在双方都声明时使用：旧 TIP 的严格解码会拒绝多出的字段，服务对它须先清零这两项。
inline constexpr uint64_t kCapPageCommit = 1ull << 5;
// ProcessKey 请求可在 host_edit 之后再带 late_ms；并可发补排命令（SUZU_CMD_REFRESH，arg 为 0）：
// 核心有等着补排的候选时重算并返回，否则快照的 handled 为 false。同样只在双方都声明时使用。
inline constexpr uint64_t kCapCatchUp = 1ull << 6;
// 语音输入：可发 kVoiceRequest。录音和识别都在服务里，TIP 只认按键、取文字。
inline constexpr uint64_t kCapVoice = 1ull << 7;
// 输入菜单状态查询与单会话输入选项命令（仅 kInput 通道）。
inline constexpr uint64_t kCapInputMenuState = 1ull << 8;
// 桌面菜单管理命令（仅非沙盒 kMenu 通道）。
inline constexpr uint64_t kCapDesktopMenu = 1ull << 9;

// 只由服务处理、不进核心的 Command。快照的 english_idle_revert 或 english_focus_hint 为真时才发，旧服务不会收到。
// 停在英文时按了键，arg 是已过去的毫秒数。回复里的 ascii_mode 是现在的状态，闲置够久时已切回中文。
inline constexpr int32_t kCmdEnglishKey = 0x10001;
// 焦点停在输入框里，要不要提示“英”。要提示时回复的 handled 为 true，并算作已经提示。
inline constexpr int32_t kCmdFocusHint = 0x10002;

struct HelloRequest {
  ChannelKind channel = ChannelKind::kInput;
  uint16_t protocol_major = kProtocolMajorV1;
  uint16_t min_minor = kProtocolMinorV0;
  uint16_t max_minor = kProtocolMinorV0;
  uint64_t capabilities = kCapPing;
  ClientArch client_arch = ClientArch::kUnknown;
  std::string client_name;
};

struct HelloResponse {
  uint16_t protocol_major = kProtocolMajorV1;
  uint16_t negotiated_minor = kProtocolMinorV0;
  uint64_t capabilities = kCapNone;
  std::string server_instance_id;
};

struct ServerVersionPolicy {
  uint16_t protocol_major = kProtocolMajorV1;
  uint16_t min_minor = kProtocolMinorV0;
  uint16_t max_minor = kProtocolMinorV0;
  uint64_t input_capabilities = kCapPing;
  uint64_t control_capabilities = kCapPing | kCapControlStatus;
  uint64_t menu_capabilities = kCapPing;
};

struct ErrorResponse {
  ErrorCode code = ErrorCode::kInternalError;
  std::string detail;
};

struct PingRequest {
  uint64_t nonce = 0;
  std::string echo_tag;
};

struct PingResponse {
  uint64_t nonce = 0;
  std::string echo_tag;
  std::string server_instance_id;
};

struct CreateSessionResponse {
  uint64_t session_id = 0;
};

struct DestroySessionRequest {
  uint64_t session_id = 0;
};

struct ActivateSessionRequest {
  uint64_t session_id = 0;
  uint32_t focus_gen = 0;
  bool secure_input = false;
  std::string app_id;
};

struct DeactivateSessionRequest {
  uint64_t session_id = 0;
  uint32_t focus_gen = 0;
};

struct ProcessKeyRequest {
  uint64_t session_id = 0;
  uint32_t focus_gen = 0;
  uint32_t key_seq = 0;
  int32_t keycode = 0;
  int32_t modifiers = 0;
  int32_t host_edit = 0;  // 非 0 时随请求编码，见 kCapKeyHostEdit
  int32_t late_ms = 0;    // 从按下到发出已过的毫秒数，非 0 时随请求编码，见 kCapCatchUp
};

struct CommandRequest {
  uint64_t session_id = 0;
  uint32_t focus_gen = 0;
  uint32_t key_seq = 0;
  int32_t command = 0;
  int32_t arg = 0;
  int32_t host_edit = 0;  // 同 ProcessKeyRequest::host_edit
  // 非 0 时随请求编码（kCapPageCommit）：选词、高亮、删词只对这一页生效，过期则不执行
  uint64_t page_token = 0;
};

// 宿主没能写入某次上屏的文字。只需回报失败：不回报时核心把会话的下一次操作视为上屏成功。
struct CommitResultRequest {
  uint64_t session_id = 0;
  uint64_t commit_id = 0;
  bool ok = false;
};

struct SetHostContextRequest {
  uint64_t session_id = 0;
  uint32_t focus_gen = 0;
  uint64_t generation = 0;
  int32_t source = 0;
  bool secure_input = false;
  std::string text_before_cursor;
};

// 光标换词请求：text 为光标附近的文字（UTF-8），cursor 为光标在其中的位置（Unicode 码位数，从 0 起）。
struct CursorSwapRequest {
  uint32_t cursor = 0;
  std::string text;
};

// 光标换词结果：多行文本，每行“起点 TAB 终点 TAB 分差 TAB 替换成的词”（见 suzu_core.h），没有可列的为空串。
struct CursorSwapResponse {
  std::string lines;
};

enum class VoiceAction : uint32_t {
  kConfig = 0,  // 只问设置：开没开、用哪个键
  kStart = 1,
  kPoll = 2,    // 听写期间定时取结果，顺便让服务知道前端还在
  kFinish = 3,  // 松手了，识别完剩下的
  kCancel = 4,  // 不要了
};

struct VoiceRequest {
  VoiceAction action = VoiceAction::kConfig;
};

struct VoiceResponse {
  // kConfig：vk 为 0 表示没打开。mods 是 RegisterHotKey 的 MOD_* 组合
  uint32_t vk = 0;
  uint32_t mods = 0;
  uint32_t active = 0;      // 听写还没结束
  std::string commit;       // 已经定下来、要上屏的文字
  std::string partial;      // 还会变的文字
  std::string notice;       // 没能听写的原因
};

struct CandidateItem {
  std::string text;
  std::string comment;
  std::string label;
  uint32_t flags = 0;
};

struct SnapshotResponse {
  uint64_t session_id = 0;
  uint32_t focus_gen = 0;
  uint32_t key_seq = 0;
  uint64_t serial = 0;
  uint32_t changed = 0;
  bool handled = false;
  bool composing = false;
  bool ascii_mode = false;
  bool is_last_page = true;
  // 两个英文状态开关是否打开。旧 TIP 忽略，旧服务不带
  bool english_focus_hint = false;
  bool english_idle_revert = false;
  bool ctrl_switch = false;  // 中英切换键设成了单独的 Ctrl，由 TIP 判断短按
  int32_t preedit_caret = 0;
  int32_t preedit_sel_start = 0;
  int32_t preedit_sel_end = 0;
  int32_t highlighted = -1;
  uint32_t page_size = 0;
  uint32_t page_no = 0;
  int32_t ai_state = 0;
  std::string commit_text;
  std::string preedit;
  std::string schema_id;
  std::string schema_name;
  std::vector<CandidateItem> candidates;
  // 两项都为 0 时不编码，见 kCapPageCommit
  uint64_t page_token = 0;  // 本页候选的身份
  uint64_t commit_id = 0;   // commit_text 的提交号，没有上屏时为 0
};

struct ControlRequest {
  std::string action;
  std::string payload_json;
};

struct ControlResponse {
  uint32_t status_code = 0;
  std::string result_json;
};

enum class InputMenuAiState : uint8_t {
  kUnavailable = 0,
  kNoModel = 1,
  kLoading = 2,
  kReady = 3,
  kDisabled = 4,
  kBusy = 5,
  kTripped = 6,
  kTrippedStalled = 7,
};

enum class InputMenuCommand : uint16_t {
  kNone = 0,
  kSetAsciiModeOn = 1,
  kSetAsciiModeOff = 2,
  kSetTraditionalOn = 3,
  kSetTraditionalOff = 4,
  kSetAsciiPunctOn = 5,
  kSetAsciiPunctOff = 6,
  kSetAiEnabledOn = 7,
  kSetAiEnabledOff = 8,
  kRestoreAi = 9,
  kOpenSettings = 10,
  kSyncUserData = 11,
  kOpenUserDir = 12,
};

constexpr bool IsInputOptionMenuCommand(InputMenuCommand cmd) noexcept {
  const uint16_t v = static_cast<uint16_t>(cmd);
  return v >= static_cast<uint16_t>(InputMenuCommand::kSetAsciiModeOn) &&
         v <= static_cast<uint16_t>(InputMenuCommand::kSetAsciiPunctOff);
}

constexpr bool IsDesktopMenuCommand(InputMenuCommand cmd) noexcept {
  const uint16_t v = static_cast<uint16_t>(cmd);
  return v >= static_cast<uint16_t>(InputMenuCommand::kSetAiEnabledOn) &&
         v <= static_cast<uint16_t>(InputMenuCommand::kOpenUserDir);
}

enum class InputMenuExecStatus : uint8_t {
  kApplied = 0,
  kQueued = 1,
  kRejected = 2,
};

inline constexpr uint32_t kMenuAllowInputOptions = 1u << 0;
inline constexpr uint32_t kMenuAllowAiControl = 1u << 1;
inline constexpr uint32_t kMenuAllowOpenSettings = 1u << 2;
inline constexpr uint32_t kMenuAllowSync = 1u << 3;
inline constexpr uint32_t kMenuAllowOpenUserDir = 1u << 4;
inline constexpr uint32_t kMenuAllowAllMask =
    kMenuAllowInputOptions | kMenuAllowAiControl | kMenuAllowOpenSettings |
    kMenuAllowSync | kMenuAllowOpenUserDir;

struct GetInputMenuStateRequest {
  uint64_t session_id = 0;
};

struct InputMenuStateResponse {
  bool has_session = false;
  bool ascii_mode = false;
  bool traditionalization = false;
  bool ascii_punct = false;
  InputMenuAiState ai_state = InputMenuAiState::kUnavailable;
  uint32_t allowed_actions = 0;
};

struct ExecuteInputMenuCommandRequest {
  uint64_t session_id = 0;
  InputMenuCommand command = InputMenuCommand::kNone;
};

struct ExecuteInputMenuCommandResponse {
  InputMenuExecStatus status = InputMenuExecStatus::kRejected;
  bool has_ascii_mode = false;
  bool ascii_mode = false;
  bool composing = false;
};

ErrorCode NegotiateHello(const HelloRequest& request,
                         const ServerVersionPolicy& policy,
                         const std::string& server_instance_id,
                         HelloResponse& out_response);

ErrorCode EncodeHelloRequest(const HelloRequest& msg,
                             std::vector<uint8_t>& out_payload);
ErrorCode DecodeHelloRequest(const std::vector<uint8_t>& payload,
                             HelloRequest& out_msg);

ErrorCode EncodeHelloResponse(const HelloResponse& msg,
                              std::vector<uint8_t>& out_payload);
ErrorCode DecodeHelloResponse(const std::vector<uint8_t>& payload,
                              HelloResponse& out_msg);

ErrorCode EncodeErrorResponse(const ErrorResponse& msg,
                              std::vector<uint8_t>& out_payload);
ErrorCode DecodeErrorResponse(const std::vector<uint8_t>& payload,
                              ErrorResponse& out_msg);

ErrorCode EncodePingRequest(const PingRequest& msg,
                            std::vector<uint8_t>& out_payload);
ErrorCode DecodePingRequest(const std::vector<uint8_t>& payload,
                            PingRequest& out_msg);

ErrorCode EncodePingResponse(const PingResponse& msg,
                             std::vector<uint8_t>& out_payload);
ErrorCode DecodePingResponse(const std::vector<uint8_t>& payload,
                             PingResponse& out_msg);

ErrorCode EncodeCreateSessionResponse(const CreateSessionResponse& msg,
                                      std::vector<uint8_t>& out_payload);
ErrorCode DecodeCreateSessionResponse(const std::vector<uint8_t>& payload,
                                      CreateSessionResponse& out_msg);

ErrorCode EncodeDestroySessionRequest(const DestroySessionRequest& msg,
                                      std::vector<uint8_t>& out_payload);
ErrorCode DecodeDestroySessionRequest(const std::vector<uint8_t>& payload,
                                      DestroySessionRequest& out_msg);

ErrorCode EncodeActivateSessionRequest(const ActivateSessionRequest& msg,
                                       std::vector<uint8_t>& out_payload);
ErrorCode DecodeActivateSessionRequest(const std::vector<uint8_t>& payload,
                                       ActivateSessionRequest& out_msg);

ErrorCode EncodeDeactivateSessionRequest(const DeactivateSessionRequest& msg,
                                         std::vector<uint8_t>& out_payload);
ErrorCode DecodeDeactivateSessionRequest(const std::vector<uint8_t>& payload,
                                         DeactivateSessionRequest& out_msg);

ErrorCode EncodeProcessKeyRequest(const ProcessKeyRequest& msg,
                                  std::vector<uint8_t>& out_payload);
ErrorCode DecodeProcessKeyRequest(const std::vector<uint8_t>& payload,
                                  ProcessKeyRequest& out_msg);

ErrorCode EncodeCommandRequest(const CommandRequest& msg,
                               std::vector<uint8_t>& out_payload);
ErrorCode DecodeCommandRequest(const std::vector<uint8_t>& payload,
                               CommandRequest& out_msg);

ErrorCode EncodeCommitResultRequest(const CommitResultRequest& msg,
                                    std::vector<uint8_t>& out_payload);
ErrorCode DecodeCommitResultRequest(const std::vector<uint8_t>& payload,
                                    CommitResultRequest& out_msg);

ErrorCode EncodeSetHostContextRequest(const SetHostContextRequest& msg,
                                      std::vector<uint8_t>& out_payload);
ErrorCode DecodeSetHostContextRequest(const std::vector<uint8_t>& payload,
                                      SetHostContextRequest& out_msg);

ErrorCode EncodeCursorSwapRequest(const CursorSwapRequest& msg,
                                  std::vector<uint8_t>& out_payload);
ErrorCode DecodeCursorSwapRequest(const std::vector<uint8_t>& payload,
                                  CursorSwapRequest& out_msg);

ErrorCode EncodeCursorSwapResponse(const CursorSwapResponse& msg,
                                   std::vector<uint8_t>& out_payload);
ErrorCode DecodeCursorSwapResponse(const std::vector<uint8_t>& payload,
                                   CursorSwapResponse& out_msg);

void EncodeVoiceRequest(const VoiceRequest& msg, std::vector<uint8_t>& out_payload);
ErrorCode DecodeVoiceRequest(const std::vector<uint8_t>& payload, VoiceRequest& out_msg);
ErrorCode EncodeVoiceResponse(const VoiceResponse& msg, std::vector<uint8_t>& out_payload);
ErrorCode DecodeVoiceResponse(const std::vector<uint8_t>& payload, VoiceResponse& out_msg);

ErrorCode EncodeSnapshotResponse(const SnapshotResponse& msg,
                                 std::vector<uint8_t>& out_payload);
ErrorCode DecodeSnapshotResponse(const std::vector<uint8_t>& payload,
                                 SnapshotResponse& out_msg);

ErrorCode EncodeControlRequest(const ControlRequest& msg,
                               std::vector<uint8_t>& out_payload);
ErrorCode DecodeControlRequest(const std::vector<uint8_t>& payload,
                               ControlRequest& out_msg);

ErrorCode EncodeControlResponse(const ControlResponse& msg,
                                std::vector<uint8_t>& out_payload);
ErrorCode DecodeControlResponse(const std::vector<uint8_t>& payload,
                                ControlResponse& out_msg);

ErrorCode EncodeGetInputMenuStateRequest(const GetInputMenuStateRequest& msg,
                                         std::vector<uint8_t>& out_payload);
ErrorCode DecodeGetInputMenuStateRequest(const std::vector<uint8_t>& payload,
                                         GetInputMenuStateRequest& out_msg);

ErrorCode EncodeInputMenuStateResponse(const InputMenuStateResponse& msg,
                                       std::vector<uint8_t>& out_payload);
ErrorCode DecodeInputMenuStateResponse(const std::vector<uint8_t>& payload,
                                       InputMenuStateResponse& out_msg);

ErrorCode EncodeExecuteInputMenuCommandRequest(
    const ExecuteInputMenuCommandRequest& msg,
    std::vector<uint8_t>& out_payload);
ErrorCode DecodeExecuteInputMenuCommandRequest(
    const std::vector<uint8_t>& payload,
    ExecuteInputMenuCommandRequest& out_msg);

ErrorCode EncodeExecuteInputMenuCommandResponse(
    const ExecuteInputMenuCommandResponse& msg,
    std::vector<uint8_t>& out_payload);
ErrorCode DecodeExecuteInputMenuCommandResponse(
    const std::vector<uint8_t>& payload,
    ExecuteInputMenuCommandResponse& out_msg);

}  // namespace suzu::win::protocol
