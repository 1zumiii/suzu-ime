#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <msctf.h>

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include <suzu/win/protocol/messages.h>
#include <suzu/win/tip/host_adapter.h>

#include "candidate_ui.h"
#include "ctrl_tap.h"
#include "cursor_swap.h"
#include "ipc_session_client.h"
#include "key_flow.h"
#include "key_lag.h"
#include "mode_button.h"
#include "voice_hold.h"

namespace suzu::win::tip {

// 光标前读多少个 UTF-16 单元。核心清洗后最多留 129 字、模型窗口 96 字，160 与 macOS 一致，留出空白和标点
constexpr LONG kContextReadChars = 160;

// 当前输入焦点所在的顶层窗口的屏幕矩形，取不到时用前台窗口。
bool HostWindowRect(RECT& out) noexcept;

class TextService final : public ITfTextInputProcessorEx,
                          public ITfKeyEventSink,
                          public ITfThreadMgrEventSink,
                          public ITfCompositionSink,
                          public ITfTextLayoutSink,
                          public ITfTextEditSink,
                          private ModeButton::Actions {
 public:
  explicit TextService(std::wstring pipe_override = {});
  ~TextService();

  // IUnknown
  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
  STDMETHODIMP_(ULONG) AddRef() override;
  STDMETHODIMP_(ULONG) Release() override;

  // ITfTextInputProcessor
  STDMETHODIMP Activate(ITfThreadMgr* thread_mgr, TfClientId client_id) override;
  STDMETHODIMP Deactivate() override;

  // 外壳问现在能不能换内核（见 core_api.h 的 can_switch）。
  bool CanSwitch() const noexcept;

  // ITfTextInputProcessorEx
  STDMETHODIMP ActivateEx(ITfThreadMgr* thread_mgr,
                          TfClientId client_id,
                          DWORD flags) override;

  // ITfKeyEventSink：由外壳转发，内核自己不登记。
  STDMETHODIMP OnSetFocus(BOOL foreground) override;
  STDMETHODIMP OnTestKeyDown(ITfContext* context,
                             WPARAM wparam,
                             LPARAM lparam,
                             BOOL* eaten) override;
  STDMETHODIMP OnKeyDown(ITfContext* context,
                         WPARAM wparam,
                         LPARAM lparam,
                         BOOL* eaten) override;
  STDMETHODIMP OnTestKeyUp(ITfContext* context,
                           WPARAM wparam,
                           LPARAM lparam,
                           BOOL* eaten) override;
  STDMETHODIMP OnKeyUp(ITfContext* context,
                       WPARAM wparam,
                       LPARAM lparam,
                       BOOL* eaten) override;
  STDMETHODIMP OnPreservedKey(ITfContext* context,
                              REFGUID rguid,
                              BOOL* eaten) override;

  // ITfThreadMgrEventSink
  STDMETHODIMP OnInitDocumentMgr(ITfDocumentMgr* dim) override;
  STDMETHODIMP OnUninitDocumentMgr(ITfDocumentMgr* dim) override;
  STDMETHODIMP OnSetFocus(ITfDocumentMgr* dim_focus,
                          ITfDocumentMgr* dim_prev_focus) override;
  STDMETHODIMP OnPushContext(ITfContext* context) override;
  STDMETHODIMP OnPopContext(ITfContext* context) override;

  // ITfCompositionSink
  STDMETHODIMP OnCompositionTerminated(TfEditCookie ec_write,
                                       ITfComposition* composition) override;

  // ITfTextLayoutSink
  STDMETHODIMP OnLayoutChange(ITfContext* context,
                              TfLayoutCode lcode,
                              ITfContextView* view) override;

  // ITfTextEditSink：文本没变、只有选区变了（用户点击或按方向键移动光标）时触发光标换词。
  STDMETHODIMP OnEndEdit(ITfContext* context,
                         TfEditCookie ec_read_only,
                         ITfEditRecord* edit_record) override;

  // 光标换词的定时器回调（防抖到点发请求、轮询后台请求的结果）。
  void OnSwapTimer();
  // 上文去抖到点：把记下的宿主编辑与新读到的上文发给服务。
  void OnContextTimer();
  void OnRefreshTimer();
  // 停在英文时按过键：报给服务，重新计时。
  void OnEnglishTimer();
  // 焦点停稳了：停在英文就在光标旁提示。
  void OnHintTimer();

  // 语音输入的定时器：等按够时间、查松没松手、取文字。
  void OnVoiceTimer();

  // Helpers invoked by internal edit sessions (never call IPC inside).
  void RepositionInEditSession(TfEditCookie ec,
                               ITfContext* context,
                               ITfContextView* view);
  void ApplySnapshotInEditSession(TfEditCookie ec,
                                  ITfContext* context,
                                  const protocol::SnapshotResponse& snap,
                                  RECT& out_anchor_rect);
  // 排队的写入轮到时，内核已停用，或那段组字已经不归我们管：只把上屏文字补上，不再组字。
  // composition 是排队时的组字（可为空），closed 记着它是否已结束。
  void WriteDetachedCommit(TfEditCookie ec,
                           ITfContext* context,
                           const protocol::SnapshotResponse& snap,
                           ITfComposition* composition,
                           const std::shared_ptr<bool>& closed);
  // Reads up to 64 UTF-16 code units before the caret and whether the focused
  // field is a password field (InputScope IS_PASSWORD / IS_NUMERIC_PASSWORD,
  // or a Win32 ES_PASSWORD edit). Never reads text from a password field.
  void ReadContextBeforeCursorInEditSession(TfEditCookie ec,
                                            ITfContext* context,
                                            std::string& out_utf8,
                                            bool& out_secure);

 private:
  bool AdviseSinks();
  void UnadviseSinks();
  void AdviseLayoutSink(ITfContext* context);
  void UnadviseLayoutSink();
  static bool IsValidAnchorRect(const RECT& rc) noexcept;
  static bool FallbackCaretRect(RECT& out_rect) noexcept;
  bool QueryCaretAnchor(ITfContext* context, RECT& out_rect);
  // Applies a snapshot to the document (edit session) and the candidate
  // window. An empty snapshot ends any composition we own.
  void ApplySnapshot(ITfContext* context,
                     const protocol::SnapshotResponse& snap);
  // Reads focus info in a read-only edit session. Returns false if the edit
  // session could not run; out_secure is then left as the Win32 check.
  bool ReadFocusInfo(ITfContext* context,
                     std::string& out_before,
                     bool& out_secure);
  void PushHostContext(ITfContext* context);
  // 服务掉线后重新连上（或被重新拉起）时：按服务端当前状态校正中英文镜像，
  // 重发光标前文，并在需要时放掉已经失效的组合。连接正常时只做一次不收发数据的存活检测。
  void RestoreServerSession(ITfContext* context, bool may_edit,
                            bool sync_uncertain = true);
  // 服务卡住或重启，组字接不下去了：把已打的拼音留成普通文字，不清掉。
  void KeepUnfinishedInput(ITfContext* context);
  // 测试阶段已声明吞掉的字符键，服务却没接住：自己把字符写进文档。只认测试结果的宿主
  // （微信、WPS 等）此时不会再输入这个键，退回去就丢了。返回是否已写入。
  bool InsertClaimedChar(ITfContext* context, const KeyStateInput& ks,
                         const TranslatedKey& tk, LPARAM lparam);
  void ResetInputState();
  // 停在英文、开了“闲置切回中文”时的按键。英文键平时不经过服务，这里隔一阵报一次；
  // 歇了一会儿再按的，先按服务的状态校正中英文，再决定这个键怎么处理。
  void NoteEnglishKey();
  void StartHintTimer() noexcept;
  void StopHintTimer() noexcept;
  void StopEnglishTimer() noexcept;

  // ---- 语音输入（见 text_service_voice.cpp）----
  enum class VoiceState { kIdle, kListening, kFinishing };
  // 问一次服务：开没开、用哪个键。
  void LoadVoiceConfig();
  // 两个按下回调的开头调用。返回 true 时到此为止，eaten 已经填好。
  bool VoiceKeyDown(ITfContext* context, WPARAM wparam, LPARAM lparam, BOOL* eaten);
  // 两个松开回调的开头调用。返回 true 表示吞掉。
  bool VoiceKeyUp(WPARAM wparam, LPARAM lparam);
  void VoiceBegin(ITfContext* context);
  void VoiceReleased();
  // 取一次结果，写进文档
  void VoicePoll();
  void VoiceApply(const std::string& commit, const std::string& partial);
  void VoiceShow(RECT anchor);
  // 结束听写。keep：已经显示的文字留下，否则清掉。release：按着的快捷键也作废。
  void VoiceStop(bool keep, bool release = true);
  void StartVoiceTimer() noexcept;
  void StopVoiceTimer() noexcept;

  // ---- 光标换词（见 cursor_swap.h）----
  enum class SwapState { kIdle, kDebounce, kRunning, kShown };
  // 光标刚移动：在只读编辑里读光标两侧文字，是汉字就开始防抖。
  void BeginSwap(ITfContext* context, TfEditCookie ec);
  // 作废进行中的请求，收起已显示的候选。可重复调用。
  void CancelSwap() noexcept;
  void StartRefreshTimer() noexcept;
  void StopRefreshTimer() noexcept;
  // 正在组字（宿主里有组字区，或 Rime 有输入）时不做光标换词
  bool IsComposingForSwap() const noexcept;
  // 记下打字类按键的时间：之后片刻内的光标移动是打字带来的，不触发换词
  void NoteTypingKey(UINT vk) noexcept;
  void NoteShiftPress(UINT vk, LPARAM lparam) noexcept;
  void NoteCtrlPress(const KeyStateInput& ks, LPARAM lparam) noexcept;
  bool MouseUsedSinceLastCheck() noexcept;
  // 交给应用的按键（没在组字）：记下它对宿主文字的影响，让核心在用上文之前先作废或推算。
  // counted：这个键已送到核心，核心自己记过。
  void NotePassthroughKey(const KeyStateInput& ks, LPARAM lparam, bool counted = false);
  // 编辑通知里（只读、不做 IPC）：读光标前文字与选区，记下宿主自己或点击带来的变化。
  void TrackHostEdit(ITfContext* context, TfEditCookie ec, bool text_changed,
                     bool selection_changed);
  void ScheduleContextFlush() noexcept;
  void StopContextTimer() noexcept;
  void ResetHostTracking() noexcept;
  void StartSwapTimer() noexcept;
  void StopSwapTimer() noexcept;
  // 后台结果回来后：核对光标没动，再显示候选窗。
  void ShowSwapOffer();
  // 用第 index 个候选替换光标处的原文。光标动过或原文不在原处时什么也不改。
  bool ChooseSwapOffer(ITfContext* context, size_t index);
  void UpdateCandidateWindow(const protocol::SnapshotResponse& snap,
                             RECT anchor_rect);
  // 只放掉组合及其上下文的引用，不动文档。
  void DropCompositionRef() noexcept;
  // 在组合所在的上下文里清空并结束组合，然后放掉引用。焦点切换、失焦、停用时调用。
  void EndCompositionIfAny();
  // 当前焦点是否密码框。获得焦点时没读到字段类型的，在这里补读一次。
  bool IsSecureFocus(ITfContext* context);
  // 把一个按下的键发给服务，并把结果（组字、候选、上屏、中英状态）落到宿主。返回 Rime 是否
  // 处理了这个键；服务不可用时返回 false，仍显示的组字收掉。OnKeyDown 与组合键共用。
  bool SendKeyToServer(ITfContext* context, const KeyStateInput& ks,
                       const TranslatedKey& tk, bool* delivered = nullptr);
  // OnTestKeyUp 与 OnKeyUp 共用：单按 Shift 在先到的回调里切换中英文，返回是否吞掉。
  bool HandleKeyUp(ITfContext* context, WPARAM wparam, LPARAM lparam,
                   bool is_test);
  HRESULT ToggleInputMode() noexcept override;
  HRESULT ShowInputMenu(POINT pt, const RECT* area) noexcept override;
  bool CanUseIndicatorOnContext(ITfContext* context);
  bool IsMenuInputBusy() const noexcept;
  void CancelActiveMenuIfTracking() noexcept;
  HWND ResolvePopupMenuOwner(ITfContext* context) const noexcept;
  void SetSecureFocus(bool secure);
  void SyncMode(bool composing, bool ascii);
  // 把切换键的按下和松开发给 Rime，按需画中/英提示。
  bool SendModifierTap(ITfContext* context,
                       const KeyStateInput& ks,
                       bool* out_switched = nullptr);
  void ShowModeToast(ITfContext* context, const protocol::SnapshotResponse& release, bool prev_ascii);
  // Caps Lock 按下：OnTestKeyDown 与 OnKeyDown 共用，先到的发给 Rime，返回是否吞掉。
  bool HandleCapsDown(ITfContext* context, const KeyStateInput& ks, LPARAM lparam);
  // 把一次 Caps_Lock 按下发给 Rime，并把结果（清掉的组字、上屏的文字、中英状态）落到宿主。
  // 返回 Rime 是否处理了这个键。modifiers 是发给 Rime 的修饰键。
  bool SendCapsLock(ITfContext* context, int32_t modifiers);
  KeyStateInput BuildKeyStateForEvent(WPARAM wparam,
                                      LPARAM lparam,
                                      bool key_up) const noexcept;
  static bool IsWin32PasswordFocus() noexcept;
  static bool IsKeyboardDisabled(ITfContext* context) noexcept;
  static std::string CurrentHostAppId();

  std::atomic<ULONG> ref_count_{1};
  ITfThreadMgr* thread_mgr_ = nullptr;
  TfClientId client_id_ = TF_CLIENTID_NULL;
  DWORD thread_mgr_sink_cookie_ = TF_INVALID_COOKIE;
  bool active_ = false;  // ActivateEx 之后、Deactivate 之前
  ITfComposition* composition_ = nullptr;
  // composition_ 是否已经结束。排队的编辑会话各持一份，轮到时据此判断那段组字还在不在。
  std::shared_ptr<bool> composition_closed_;
  // composition_ 所在的上下文。组合只能用这个上下文的编辑会话修改。
  ITfContext* composition_context_ = nullptr;
  ITfContext* layout_context_ = nullptr;
  DWORD layout_sink_cookie_ = TF_INVALID_COOKIE;
  // 与 SetSelection 使用同一个 UTF-16 偏移，布局完成后重新计算屏幕坐标。
  LONG composition_caret_offset_ = 0;
  bool measured_caret_ = false;
  RECT last_valid_anchor_rect_{};
  bool has_valid_anchor_ = false;
  IpcSessionClient ipc_client_;
  CandidateUi candidate_window_;
  Microsoft::WRL::ComPtr<ModeButton> mode_button_;
  KeyFlow key_flow_;
  bool menu_open_ = false;
  bool menu_tracking_ = false;
  bool menu_state_uncertain_ = false;
  bool focus_secure_ = false;
#ifdef SUZU_TIP_DIAG
  // 诊断：本次按键回调在哪一道判断提前返回（pass 表示没有提前返回）。
  const char* diag_gate_ = "pass";
#endif
  // 是否已读到当前焦点的字段类型（读失败时为 false，按键时补读）。
  bool focus_info_known_ = false;

  DWORD edit_sink_cookie_ = TF_INVALID_COOKIE;
  SwapState swap_state_ = SwapState::kIdle;
  UINT_PTR swap_timer_ = 0;
  ULONGLONG swap_due_ms_ = 0;       // kDebounce：到点才发请求
  ULONGLONG swap_deadline_ms_ = 0;  // kRunning：超过就放弃
  ITfContext* swap_context_ = nullptr;
  std::shared_ptr<SwapJob> swap_job_;
  // 发请求时光标两侧的文字（UTF-16，已去掉被切开的代理项）；显示和替换前都要与现场核对。
  std::wstring swap_before_;
  std::wstring swap_after_;
  std::vector<char32_t> swap_scalars_;  // before + after 的码位，请求文字
  size_t swap_cursor_cp_ = 0;           // 光标在 swap_scalars_ 中的位置
  uint32_t mouse_toggles_ = 0;
  CtrlTap ctrl_tap_;
  ULONGLONG last_typing_ms_ = 0;        // 最近一次打字类按键（不含移动光标的键），见 NoteTypingKey
  std::vector<SwapOption> swap_options_;
  // 宿主上文跟踪（见 TrackHostEdit）。选区状态未知时 host_sel_known_ 为 false。
  bool host_sel_known_ = false;
  bool host_collapsed_ = true;
  // 本次焦点里读到过选区：宿主可读。可读宿主里选区未知不当作已收拢；读不到的宿主（终端等）按会话历史尽力推算
  bool host_readable_ = false;
  ULONGLONG last_own_edit_ms_ = 0;  // 输入法自己上屏或替换文字的时间
  UINT_PTR ctx_timer_ = 0;
  // 打得比模型快时候选先不经过模型，停手后补排（见 SendKeyToServer）。
  KeyLag key_lag_;
  bool catching_up_ = false;  // 这段组字里排过队或某一键等得久
  UINT_PTR refresh_timer_ = 0;
  UINT_PTR english_timer_ = 0;
  UINT_PTR hint_timer_ = 0;
  VoiceHold voice_hold_;
  VoiceState voice_state_ = VoiceState::kIdle;
  ITfContext* voice_context_ = nullptr;
  std::string voice_partial_;        // 显示在光标处、还会变的文字
  bool voice_lost_ = false;          // 应用自己结束了那段文字
  bool voice_shown_ = false;
  LONG voice_left_ = 0;              // 小条的左边不动
  uint32_t voice_eaten_vk_ = 0;      // 已经吞掉按下的键，重复和松开都吞掉
  LONG voice_eaten_time_ = 0;
  UINT_PTR voice_timer_ = 0;
  uint32_t voice_ticks_ = 0;
  ULONGLONG voice_down_ms_ = 0, voice_began_ms_ = 0;
  ULONGLONG voice_notice_until_ = 0;
  ULONGLONG english_key_ms_ = 0;  // 本次焦点里最近一次英文按键，0 为还没有
  ULONGLONG refresh_until_ms_ = 0;
  // 同一条按键消息 TSF 可能多次调用 OnTestKeyDown：按消息去重
  std::string shown_preedit_;         // 组合里正显示的预编辑
  bool composition_orphaned_ = false;  // 组合属于已经没了的旧会话，下一次按键先收尾
  // 最近一次在测试阶段声明吞掉的按键消息（见 InsertClaimedChar）
  UINT claimed_vk_ = 0;
  LPARAM claimed_lparam_ = 0;
  LONG claimed_time_ = 0;
  UINT noted_vk_ = 0;
  LPARAM noted_lparam_ = 0;
  LONG noted_time_ = 0;
};

}  // namespace suzu::win::tip
