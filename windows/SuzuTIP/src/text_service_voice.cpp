#include "text_service.h"

// 语音输入“千言万语”：按住快捷键说话，松开结束。录音、识别和声波都在服务里，
// 这里只认按键、定时取文字、写进文档。

#include <climits>
#include <new>

#include "candidate_anchor.h"
#include "edit_session.h"
#include "input_watch.h"

namespace suzu::win::tip {

using protocol::VoiceAction;
using protocol::VoiceResponse;

namespace {

constexpr UINT kVoiceTimerMs = 25;
constexpr ULONGLONG kNoticeMs = 2500;
constexpr int32_t kHostEditOtherVoice = 3;  // SUZU_HOST_EDIT_OTHER：这些字不是核心上屏的

thread_local TextService* t_voice_owner = nullptr;

void CALLBACK VoiceTimerProc(HWND, UINT, UINT_PTR, DWORD) {
  if (t_voice_owner != nullptr) t_voice_owner->OnVoiceTimer();
}

// TSF 不分左右地报修饰键，由扫描码和扩展键标志分辨
uint32_t SidedVk(WPARAM wparam, LPARAM lparam) noexcept {
  const bool extended = ((static_cast<ULONG_PTR>(lparam) >> 24) & 1) != 0;
  const uint32_t scan = static_cast<uint32_t>((static_cast<ULONG_PTR>(lparam) >> 16) & 0xFF);
  switch (wparam) {
    case VK_SHIFT: return scan == 0x36 ? VK_RSHIFT : VK_LSHIFT;
    case VK_CONTROL: return extended ? VK_RCONTROL : VK_LCONTROL;
    case VK_MENU: return extended ? VK_RMENU : VK_LMENU;
    default: return static_cast<uint32_t>(wparam);
  }
}

unsigned PlainVk(uint32_t vk) noexcept {
  return vk == VK_LSHIFT || vk == VK_RSHIFT ? VK_SHIFT : vk == VK_LCONTROL || vk == VK_RCONTROL ? VK_CONTROL
         : vk == VK_LMENU || vk == VK_RMENU ? VK_MENU : vk;
}

void TapBlankKey() noexcept {
  INPUT inputs[2] = {};
  for (INPUT& in : inputs) {
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = static_cast<WORD>(VoiceHold::kBlankVk);
  }
  inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
  ::SendInput(2, inputs, sizeof(INPUT));
}

}  // namespace

void TextService::LoadVoiceConfig() {
  VoiceResponse config;
  const bool known = ipc_client_.Voice(VoiceAction::kConfig, config);
  voice_hold_.Configure(known ? config.vk : 0, config.mods);
}

void TextService::StartVoiceTimer() noexcept {
  t_voice_owner = this;
  if (voice_timer_ == 0) voice_timer_ = SetTimer(nullptr, 0, kVoiceTimerMs, VoiceTimerProc);
}

void TextService::StopVoiceTimer() noexcept {
  if (voice_timer_ != 0) KillTimer(nullptr, voice_timer_);
  voice_timer_ = 0;
  if (t_voice_owner == this) t_voice_owner = nullptr;
}

bool TextService::VoiceKeyDown(ITfContext* context, WPARAM wparam, LPARAM lparam, BOOL* eaten) {
  KeyStateInput ks = BuildKeyStateForEvent(wparam, lparam, false);
  ks.vk = SidedVk(wparam, lparam);
  if (ks.vk == VoiceHold::kBlankVk) return true;  // 自己补按的
  const bool repeat = ((static_cast<ULONG_PTR>(lparam) >> 30) & 1) != 0;
  if (voice_eaten_vk_ == ks.vk) {
    if (repeat || GetMessageTime() == voice_eaten_time_) {
      *eaten = TRUE;
      return true;
    }
    voice_eaten_vk_ = 0;  // 松开后又按了一次
    voice_hold_.Release();
  }
  if (voice_state_ != VoiceState::kIdle && ks.vk == VK_ESCAPE) {
    VoiceStop(/*keep=*/false);
    voice_eaten_vk_ = ks.vk;
    voice_eaten_time_ = GetMessageTime();
    *eaten = TRUE;
    return true;
  }
  const bool busy = composition_ != nullptr || key_flow_.composing();
  switch (voice_hold_.OnKeyDown(ks, repeat)) {
    case VoiceHold::Down::kPass:
      return false;
    case VoiceHold::Down::kArm:
      if (busy && voice_state_ == VoiceState::kIdle) return false;  // 正在打拼音
      voice_down_ms_ = GetTickCount64();
      InputWatch::Start(PlainVk(ks.vk));
      StartVoiceTimer();
      return false;
    case VoiceHold::Down::kBegin:
      if (busy && voice_state_ == VoiceState::kIdle) {  // 照常当作按键
        voice_hold_.Release();
        return false;
      }
      voice_eaten_vk_ = ks.vk;
      voice_eaten_time_ = GetMessageTime();
      *eaten = TRUE;
      StartVoiceTimer();
      VoiceBegin(context);
      return true;
    case VoiceHold::Down::kSwallow:
      *eaten = TRUE;
      return true;
    case VoiceHold::Down::kInterrupt:
      // 先把显示着的文字定下来，再处理这个键
      if (voice_state_ != VoiceState::kIdle) VoiceStop(/*keep=*/true);
      voice_hold_.Release();
      if (voice_notice_until_ != 0) {
        voice_notice_until_ = 0;
        candidate_window_.Hide();
      }
      return false;
  }
  return false;
}

bool TextService::VoiceKeyUp(WPARAM wparam, LPARAM lparam) {
  const uint32_t vk = SidedVk(wparam, lparam);
  if (voice_hold_.down() && vk == voice_hold_.vk()) VoiceReleased();
  return voice_eaten_vk_ != 0 && vk == voice_eaten_vk_;  // 两个松开回调都吞，下次按下时再清
}

void TextService::VoiceBegin(ITfContext* context) {
  if (context == nullptr || IsKeyboardDisabled(context) || IsSecureFocus(context)) return;
  if (voice_state_ != VoiceState::kIdle && context != voice_context_) VoiceStop(/*keep=*/true);
  RestoreServerSession(context, /*may_edit=*/true);  // 服务重启过而还没打过字
  VoiceResponse reply;
  if (!ipc_client_.Voice(VoiceAction::kStart, reply)) return;
  if (swap_state_ != SwapState::kIdle) CancelSwap();
  if (voice_hold_.lone()) TapBlankKey();
  RECT anchor{}, host{};
  const bool located = (QueryCaretAnchor(context, anchor) || FallbackCaretRect(anchor)) &&
                       (!HostWindowRect(host) || IsUsableToastAnchor(anchor, host));
  if (!located) {
    if (has_valid_anchor_) anchor = last_valid_anchor_rect_;
    else if (HostWindowRect(host)) anchor = WindowToastAnchor(host);
  }
  if (reply.active == 0) {
    if (reply.notice.empty()) return;
    // 没能开始的原因借候选框显示一会儿
    protocol::SnapshotResponse notice;
    protocol::CandidateItem item;
    item.text = reply.notice;
    item.label = " ";
    notice.candidates.push_back(std::move(item));
    notice.highlighted = -1;
    notice.is_last_page = true;
    candidate_window_.Update(notice, anchor, true);
    voice_notice_until_ = GetTickCount64() + kNoticeMs;
    StartVoiceTimer();
    return;
  }
  if (voice_context_ != context) {
    if (voice_context_ != nullptr) voice_context_->Release();
    voice_context_ = context;
    voice_context_->AddRef();
  }
  voice_notice_until_ = 0;
  voice_lost_ = false;
  voice_state_ = VoiceState::kListening;
  voice_began_ms_ = GetTickCount64();
  voice_ticks_ = 0;
  VoiceShow(anchor);
  StartVoiceTimer();
}

// 文字变长、换行时小条跟着往下走，左边不动
void TextService::VoiceShow(RECT anchor) {
  if (!voice_shown_) voice_left_ = anchor.left;
  anchor.right += voice_left_ - anchor.left;
  anchor.left = voice_left_;
  if (voice_shown_) candidate_window_.Reposition(anchor);
  else candidate_window_.ShowVoice(anchor);
  voice_shown_ = true;
}

void TextService::VoiceReleased() {
  voice_hold_.Release();
  if (!ctrl_tap_.pending()) InputWatch::Stop();
  if (voice_state_ != VoiceState::kListening) return;
  if (GetTickCount64() - voice_began_ms_ < VoiceHold::kBriefMs) {
    VoiceStop(/*keep=*/false);
    return;
  }
  VoiceResponse reply;
  if (!ipc_client_.Voice(VoiceAction::kFinish, reply)) {
    VoiceStop(/*keep=*/true);
    return;
  }
  voice_state_ = VoiceState::kFinishing;
  VoiceApply(reply.commit, reply.partial);
}

void TextService::OnVoiceTimer() {
  try {
    const ULONGLONG now = GetTickCount64();
    if (voice_notice_until_ != 0 && now >= voice_notice_until_) {
      voice_notice_until_ = 0;
      candidate_window_.Hide();
    }
    if (voice_lost_) VoiceStop(/*keep=*/false);
    if (voice_hold_.down()) {
      if ((GetAsyncKeyState(static_cast<int>(voice_hold_.vk())) & 0x8000) == 0) {
        VoiceReleased();
      } else if (voice_hold_.lone() && InputWatch::Used()) {  // 滚轮、点击，或应用自己先处理了的快捷键
        voice_hold_.Release();
        if (voice_state_ == VoiceState::kListening) VoiceStop(/*keep=*/true);
      } else if (voice_hold_.lone() && voice_state_ != VoiceState::kListening &&
                 now - voice_down_ms_ >= VoiceHold::kHoldMs) {
        ITfDocumentMgr* doc = nullptr;
        ITfContext* context = nullptr;
        if (thread_mgr_ != nullptr && SUCCEEDED(thread_mgr_->GetFocus(&doc)) && doc != nullptr) doc->GetTop(&context);
        if (doc != nullptr) doc->Release();
        if (context != nullptr) {
          VoiceBegin(context);
          context->Release();
        }
        if (voice_state_ != VoiceState::kListening) voice_hold_.Release();  // 没能开始，不反复重试
      }
    }
    if (voice_state_ != VoiceState::kIdle && ++voice_ticks_ % 3 == 0) VoicePoll();
    if (voice_state_ == VoiceState::kIdle && !voice_hold_.down() && voice_notice_until_ == 0) StopVoiceTimer();
  } catch (...) {
    StopVoiceTimer();
  }
}

void TextService::VoicePoll() {
  VoiceResponse reply;
  if (!ipc_client_.Voice(VoiceAction::kPoll, reply)) {
    VoiceStop(/*keep=*/true);
    return;
  }
  VoiceApply(reply.commit, reply.partial);
  if (reply.active != 0) return;
  ITfContext* const context = voice_context_;
  if (context != nullptr) context->AddRef();
  VoiceStop(/*keep=*/true, /*release=*/voice_state_ == VoiceState::kListening);  // 松手后又按下的留给下一段
  if (!reply.notice.empty() && context != nullptr) {
    protocol::SnapshotResponse notice;
    protocol::CandidateItem item;
    item.text = reply.notice;
    item.label = " ";
    notice.candidates.push_back(std::move(item));
    notice.highlighted = -1;
    notice.is_last_page = true;
    RECT anchor{};
    if (!QueryCaretAnchor(context, anchor) && has_valid_anchor_) anchor = last_valid_anchor_rect_;
    candidate_window_.Update(notice, anchor, IsValidAnchorRect(anchor));
    voice_notice_until_ = GetTickCount64() + kNoticeMs;
  }
  if (context != nullptr) context->Release();
}

void TextService::VoiceApply(const std::string& commit, const std::string& partial) {
  if (voice_context_ == nullptr || (commit.empty() && partial == voice_partial_)) return;
  voice_partial_ = partial;
  // 借用打字的写入路径：定下来的文字上屏，其余放在组字区
  protocol::SnapshotResponse snap;
  snap.commit_text = commit;
  snap.preedit = partial;
  snap.preedit_caret = INT32_MAX;  // 光标在末尾
  if (!commit.empty()) ipc_client_.NoteHostEdit(kHostEditOtherVoice);
  auto* const session = new (std::nothrow) LambdaEditSession(
      [self = ComRef<TextService>(this), ctx = ComRef<ITfContext>(voice_context_),
       comp = ComRef<ITfComposition>(composition_), closed = composition_closed_, snap](TfEditCookie ec) {
        TextService* const s = self.get();
        // 排队期间停用了，或焦点切走时已放掉那段文字：只把定下来的补上（同 ApplySnapshot）
        if (!s->active_ || (comp.get() != nullptr && closed && !*closed && s->composition_ != comp.get())) {
          s->WriteDetachedCommit(ec, ctx.get(), snap, comp.get(), closed);
          return;
        }
        RECT anchor{};
        s->ApplySnapshotInEditSession(ec, ctx.get(), snap, anchor);
        if (s->voice_shown_ && IsValidAnchorRect(anchor)) s->VoiceShow(anchor);
      });
  // 定时器里宿主不一定给同步锁，不给就排队，次序由 TSF 保证
  HRESULT done = E_FAIL;
  if (session != nullptr) {
    const HRESULT hr = voice_context_->RequestEditSession(client_id_, session, TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, &done);
    if (FAILED(hr)) done = hr;
    session->Release();
  }
  if (!commit.empty()) ScheduleContextFlush();
}

void TextService::VoiceStop(bool keep, bool release) {
  const bool was = voice_state_ != VoiceState::kIdle;
  voice_state_ = VoiceState::kIdle;
  if (release) voice_hold_.Release();
  if (!was) return;
  VoiceResponse ignored;
  ipc_client_.Voice(VoiceAction::kCancel, ignored);
  if (!voice_lost_ && !voice_partial_.empty()) VoiceApply(keep ? std::string(voice_partial_) : std::string(), {});
  voice_lost_ = false;
  voice_partial_.clear();
  if (voice_shown_) candidate_window_.Hide();
  voice_shown_ = false;
  if (voice_context_ != nullptr) {
    voice_context_->Release();
    voice_context_ = nullptr;
  }
}

}  // namespace suzu::win::tip
