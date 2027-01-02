#include <suzu/win/protocol/errors.h>
#include <suzu/win/protocol/frame.h>
#include <suzu/win/protocol/messages.h>

#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace {

using namespace suzu::win::protocol;

int g_failures = 0;

void Expect(bool condition, const char* expr, int line) {
  if (!condition) {
    std::cerr << "FAIL line " << line << ": " << expr << "\n";
    ++g_failures;
  }
}

#define EXPECT(expr) Expect((expr), #expr, __LINE__)

void TestGoldenHelloFrame() {
  HelloRequest req;
  req.channel = ChannelKind::kInput;
  req.client_arch = ClientArch::kX86;
  req.protocol_major = 1;
  req.min_minor = 0;
  req.max_minor = 2;
  req.capabilities = kCapPing | kCapInputSession;
  req.client_name = "TIP";

  std::vector<uint8_t> payload;
  EXPECT(EncodeHelloRequest(req, payload) == ErrorCode::kOk);

  // Expected payload bytes (little-endian):
  // channel=1, arch=1, major=1(01 00), min=0(00 00), max=2(02 00),
  // caps=3(03 00 00 00 00 00 00 00), len=3(03 00 00 00), "TIP"(54 49 50)
  const std::vector<uint8_t> expected_payload = {
      0x01, 0x01,
      0x01, 0x00,
      0x00, 0x00,
      0x02, 0x00,
      0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x03, 0x00, 0x00, 0x00,
      0x54, 0x49, 0x50,
  };
  EXPECT(payload == expected_payload);

  std::vector<uint8_t> wire;
  EXPECT(EncodeFrame(static_cast<uint16_t>(MessageType::kHelloRequest),
                     42,
                     payload,
                     wire) == ErrorCode::kOk);

  // Expected 16-byte header:
  // "SZP1", frame_ver=1(01 00), msg_type=1(01 00),
  // payload_size=23(17 00 00 00), request_id=42(2A 00 00 00)
  const std::vector<uint8_t> expected_header = {
      'S',  'Z',  'P',  '1',
      0x01, 0x00,
      0x01, 0x00,
      0x17, 0x00, 0x00, 0x00,
      0x2A, 0x00, 0x00, 0x00,
  };
  EXPECT(wire.size() == expected_header.size() + expected_payload.size());
  EXPECT(std::equal(expected_header.begin(), expected_header.end(), wire.begin()));

  FrameDecoder decoder;
  EXPECT(decoder.Feed(wire.data(), wire.size()) == ErrorCode::kOk);
  auto frame = decoder.PopFrame();
  EXPECT(frame.has_value());
  EXPECT(frame->header.frame_version == kFrameFormatVersion);
  EXPECT(frame->header.message_type ==
         static_cast<uint16_t>(MessageType::kHelloRequest));
  EXPECT(frame->header.request_id == 42u);
  EXPECT(frame->payload == expected_payload);

  HelloRequest decoded;
  EXPECT(DecodeHelloRequest(frame->payload, decoded) == ErrorCode::kOk);
  EXPECT(decoded.channel == ChannelKind::kInput);
  EXPECT(decoded.client_arch == ClientArch::kX86);
  EXPECT(decoded.protocol_major == 1);
  EXPECT(decoded.min_minor == 0);
  EXPECT(decoded.max_minor == 2);
  EXPECT(decoded.capabilities == (kCapPing | kCapInputSession));
  EXPECT(decoded.client_name == "TIP");
}

void TestPartialAndBackToBackFrames() {
  PingRequest ping1{0x1122334455667788ull, "one"};
  PingResponse ping2{0x1122334455667788ull, "one", "srv-abc"};

  std::vector<uint8_t> p1, p2, w1, w2;
  EXPECT(EncodePingRequest(ping1, p1) == ErrorCode::kOk);
  EXPECT(EncodePingResponse(ping2, p2) == ErrorCode::kOk);
  EXPECT(EncodeFrame(static_cast<uint16_t>(MessageType::kPingRequest), 1, p1, w1) ==
         ErrorCode::kOk);
  EXPECT(EncodeFrame(static_cast<uint16_t>(MessageType::kPingResponse), 1, p2, w2) ==
         ErrorCode::kOk);

  std::vector<uint8_t> combined = w1;
  combined.insert(combined.end(), w2.begin(), w2.end());

  // Feed 1 byte at a time to test partial headers and partial payloads.
  FrameDecoder decoder;
  std::vector<Frame> frames;
  for (size_t i = 0; i < combined.size(); ++i) {
    EXPECT(decoder.Feed(&combined[i], 1) == ErrorCode::kOk);
    while (auto f = decoder.PopFrame()) {
      frames.push_back(std::move(*f));
    }
  }
  EXPECT(frames.size() == 2u);
  if (frames.size() == 2u) {
    PingRequest d1;
    PingResponse d2;
    EXPECT(DecodePingRequest(frames[0].payload, d1) == ErrorCode::kOk);
    EXPECT(d1.nonce == ping1.nonce && d1.echo_tag == ping1.echo_tag);
    EXPECT(DecodePingResponse(frames[1].payload, d2) == ErrorCode::kOk);
    EXPECT(d2.nonce == ping2.nonce && d2.echo_tag == ping2.echo_tag &&
           d2.server_instance_id == ping2.server_instance_id);
  }
}

void TestInvalidFramesRejectedBeforeAllocation() {
  // 1. Oversized frame (> 1 MiB) in header.
  {
    const uint32_t huge_size = kMaxFramePayloadSize + 1u;
    std::vector<uint8_t> bad_hdr = {
        'S', 'Z', 'P', '1',
        0x01, 0x00,
        0x04, 0x00,
        static_cast<uint8_t>(huge_size & 0xFFu),
        static_cast<uint8_t>((huge_size >> 8) & 0xFFu),
        static_cast<uint8_t>((huge_size >> 16) & 0xFFu),
        static_cast<uint8_t>((huge_size >> 24) & 0xFFu),
        0x01, 0x00, 0x00, 0x00,
    };
    FrameDecoder decoder;
    EXPECT(decoder.Feed(bad_hdr.data(), bad_hdr.size()) ==
           ErrorCode::kFrameTooLarge);
    EXPECT(!decoder.PopFrame().has_value());
  }

  // 2. Bad magic.
  {
    std::vector<uint8_t> bad_magic(16, 0);
    bad_magic[0] = 'X';
    FrameDecoder decoder;
    EXPECT(decoder.Feed(bad_magic.data(), bad_magic.size()) ==
           ErrorCode::kBadMagic);
  }

  // 3. Unsupported frame format version.
  {
    std::vector<uint8_t> bad_ver = {
        'S', 'Z', 'P', '1',
        0x02, 0x00,
        0x01, 0x00,
        0x00, 0x00, 0x00, 0x00,
        0x01, 0x00, 0x00, 0x00,
    };
    FrameDecoder decoder;
    EXPECT(decoder.Feed(bad_ver.data(), bad_ver.size()) ==
           ErrorCode::kUnsupportedFrameVersion);
  }

  // 4. Unknown message type is framed cleanly, then flagged by IsKnownMessageType.
  {
    std::vector<uint8_t> wire;
    EXPECT(EncodeFrame(0x9999, 7, {}, wire) == ErrorCode::kOk);
    FrameDecoder decoder;
    EXPECT(decoder.Feed(wire.data(), wire.size()) == ErrorCode::kOk);
    auto frame = decoder.PopFrame();
    EXPECT(frame.has_value());
    EXPECT(!IsKnownMessageType(frame->header.message_type));
  }
}

void TestVersionNegotiation() {
  ServerVersionPolicy policy;
  policy.protocol_major = 1;
  policy.min_minor = 1;
  policy.max_minor = 3;
  policy.input_capabilities = kCapPing | kCapInputSession;
  policy.control_capabilities = kCapPing | kCapControlStatus;

  // Overlap: [0, 2] vs [1, 3] -> minor 2, intersection of capabilities.
  {
    HelloRequest req;
    req.channel = ChannelKind::kInput;
    req.protocol_major = 1;
    req.min_minor = 0;
    req.max_minor = 2;
    req.capabilities = kCapPing | kCapControlStatus;

    HelloResponse resp;
    EXPECT(NegotiateHello(req, policy, "inst-1", resp) == ErrorCode::kOk);
    EXPECT(resp.protocol_major == 1);
    EXPECT(resp.negotiated_minor == 2);
    EXPECT(resp.capabilities == kCapPing);
    EXPECT(resp.server_instance_id == "inst-1");
  }

  // Major mismatch.
  {
    HelloRequest req;
    req.protocol_major = 2;
    req.min_minor = 1;
    req.max_minor = 3;
    HelloResponse resp;
    EXPECT(NegotiateHello(req, policy, "inst-1", resp) ==
           ErrorCode::kVersionMismatch);
  }

  // Disjoint minor ranges: [4, 5] vs [1, 3].
  {
    HelloRequest req;
    req.protocol_major = 1;
    req.min_minor = 4;
    req.max_minor = 5;
    HelloResponse resp;
    EXPECT(NegotiateHello(req, policy, "inst-1", resp) ==
           ErrorCode::kVersionMismatch);
  }

  // Inverted range: min > max.
  {
    HelloRequest req;
    req.protocol_major = 1;
    req.min_minor = 3;
    req.max_minor = 1;
    HelloResponse resp;
    EXPECT(NegotiateHello(req, policy, "inst-1", resp) ==
           ErrorCode::kVersionMismatch);
  }
}

void TestErrorResponseRoundTrip() {
  ErrorResponse err{ErrorCode::kUnauthorized, "channel mismatch"};
  std::vector<uint8_t> payload;
  EXPECT(EncodeErrorResponse(err, payload) == ErrorCode::kOk);
  ErrorResponse decoded;
  EXPECT(DecodeErrorResponse(payload, decoded) == ErrorCode::kOk);
  EXPECT(decoded.code == ErrorCode::kUnauthorized);
  EXPECT(decoded.detail == "channel mismatch");

  // Trailing garbage must be rejected.
  payload.push_back(0xFF);
  EXPECT(DecodeErrorResponse(payload, decoded) == ErrorCode::kMalformedPayload);
}

void TestInputSessionMessagesRoundTrip() {
  {
    ActivateSessionRequest req{99, 7, true, "notepad.exe"};
    std::vector<uint8_t> buf;
    EXPECT(EncodeActivateSessionRequest(req, buf) == ErrorCode::kOk);
    ActivateSessionRequest out;
    EXPECT(DecodeActivateSessionRequest(buf, out) == ErrorCode::kOk);
    EXPECT(out.session_id == 99 && out.focus_gen == 7 && out.secure_input &&
           out.app_id == "notepad.exe");
  }
  {
    ProcessKeyRequest req{99, 7, 15, 'a', 0x01};
    std::vector<uint8_t> buf;
    EXPECT(EncodeProcessKeyRequest(req, buf) == ErrorCode::kOk);
    ProcessKeyRequest out;
    EXPECT(DecodeProcessKeyRequest(buf, out) == ErrorCode::kOk);
    EXPECT(out.session_id == 99 && out.focus_gen == 7 && out.key_seq == 15 &&
           out.keycode == 'a' && out.modifiers == 0x01);
    // 没有晚到时与旧格式逐字节相同
    const size_t plain = buf.size();
    for (const int32_t edit : {0, 257}) {
      for (const int32_t late : {0, 120}) {
        req.host_edit = edit;
        req.late_ms = late;
        EXPECT(EncodeProcessKeyRequest(req, buf) == ErrorCode::kOk);
        EXPECT(buf.size() == plain + (late ? 8u : edit ? 4u : 0u));
        EXPECT(DecodeProcessKeyRequest(buf, out) == ErrorCode::kOk &&
               out.host_edit == edit && out.late_ms == late);
      }
    }
    buf.pop_back();
    EXPECT(DecodeProcessKeyRequest(buf, out) == ErrorCode::kMalformedPayload);
  }
  {
    SetHostContextRequest req{99, 7, 3, 3, false, "今天天气"};
    std::vector<uint8_t> buf;
    EXPECT(EncodeSetHostContextRequest(req, buf) == ErrorCode::kOk);
    SetHostContextRequest out;
    EXPECT(DecodeSetHostContextRequest(buf, out) == ErrorCode::kOk);
    EXPECT(out.session_id == 99 && out.generation == 3 && out.source == 3 &&
           !out.secure_input && out.text_before_cursor == "今天天气");
  }
  {
    CursorSwapRequest req;
    req.cursor = 2;
    req.text = "今天天气";
    std::vector<uint8_t> buf;
    EXPECT(EncodeCursorSwapRequest(req, buf) == ErrorCode::kOk);
    CursorSwapRequest out;
    EXPECT(DecodeCursorSwapRequest(buf, out) == ErrorCode::kOk);
    EXPECT(out.cursor == 2 && out.text == "今天天气");
    buf.push_back(0);  // 多出的字节
    EXPECT(DecodeCursorSwapRequest(buf, out) == ErrorCode::kMalformedPayload);

    CursorSwapResponse resp;
    resp.lines = "0\t2\t0.5\t在试\n";
    EXPECT(EncodeCursorSwapResponse(resp, buf) == ErrorCode::kOk);
    CursorSwapResponse rout;
    EXPECT(DecodeCursorSwapResponse(buf, rout) == ErrorCode::kOk);
    EXPECT(rout.lines == resp.lines);
    CursorSwapResponse empty;
    EXPECT(EncodeCursorSwapResponse(empty, buf) == ErrorCode::kOk);
    EXPECT(DecodeCursorSwapResponse(buf, rout) == ErrorCode::kOk && rout.lines.empty());
    VoiceRequest ask, asked;
    ask.action = VoiceAction::kFinish;
    EncodeVoiceRequest(ask, buf);
    EXPECT(DecodeVoiceRequest(buf, asked) == ErrorCode::kOk && asked.action == VoiceAction::kFinish);
    buf[0] = 9;
    EXPECT(DecodeVoiceRequest(buf, asked) == ErrorCode::kMalformedPayload);
    VoiceResponse said, heard;
    said.vk = 0xA3;
    said.active = 1;
    said.commit = "今天";
    said.partial = "天气";
    EXPECT(EncodeVoiceResponse(said, buf) == ErrorCode::kOk);
    EXPECT(DecodeVoiceResponse(buf, heard) == ErrorCode::kOk && heard.vk == 0xA3 && heard.active == 1 &&
           heard.commit == "今天" && heard.partial == "天气" && heard.notice.empty());
    buf.pop_back();
    EXPECT(DecodeVoiceResponse(buf, heard) == ErrorCode::kMalformedPayload);
    EXPECT(IsKnownMessageType(static_cast<uint16_t>(MessageType::kVoiceResponse)));
    EXPECT(IsKnownMessageType(static_cast<uint16_t>(MessageType::kCursorSwapRequest)));
    EXPECT(IsKnownMessageType(static_cast<uint16_t>(MessageType::kCursorSwapResponse)));
  }
  {
    SnapshotResponse snap;
    snap.session_id = 99;
    snap.focus_gen = 7;
    snap.key_seq = 15;
    snap.serial = 42;
    snap.changed = 0x0F;
    snap.handled = true;
    snap.composing = true;
    snap.ascii_mode = false;
    snap.english_idle_revert = true;
    snap.ctrl_switch = true;
    snap.is_last_page = false;
    snap.preedit_caret = 5;
    snap.preedit_sel_start = 0;
    snap.preedit_sel_end = 5;
    snap.highlighted = 0;
    snap.page_size = 5;
    snap.page_no = 0;
    snap.ai_state = 3;
    snap.commit_text = "";
    snap.preedit = "ni hao";
    snap.schema_id = "rime_ice";
    snap.schema_name = "雾凇拼音";
    snap.candidates.push_back({"你好", "ai", "1", 0});
    snap.candidates.push_back({"拟好", "", "2", 0});

    std::vector<uint8_t> buf;
    EXPECT(EncodeSnapshotResponse(snap, buf) == ErrorCode::kOk);
    SnapshotResponse out;
    EXPECT(DecodeSnapshotResponse(buf, out) == ErrorCode::kOk);
    EXPECT(out.session_id == 99 && out.focus_gen == 7 && out.key_seq == 15 &&
           out.serial == 42 && out.handled && out.composing && !out.is_last_page);
    EXPECT(out.preedit == "ni hao" && out.schema_id == "rime_ice" &&
           out.candidates.size() == 2 && out.candidates[0].text == "你好");
    EXPECT(out.page_token == 0 && out.commit_id == 0);
    EXPECT(out.english_idle_revert && !out.english_focus_hint && out.ctrl_switch);

    // 页令牌与提交号：都为 0 时不占字节，旧 TIP 照常解码；截断则报错。
    SnapshotResponse paged = snap;
    paged.page_token = 0x1122334455667788ull;
    std::vector<uint8_t> paged_buf;
    EXPECT(EncodeSnapshotResponse(paged, paged_buf) == ErrorCode::kOk);
    EXPECT(paged_buf.size() == buf.size() + 16);
    EXPECT(DecodeSnapshotResponse(paged_buf, out) == ErrorCode::kOk &&
           out.page_token == paged.page_token && out.commit_id == 0);
    paged.commit_id = 9;
    EXPECT(EncodeSnapshotResponse(paged, paged_buf) == ErrorCode::kOk);
    EXPECT(DecodeSnapshotResponse(paged_buf, out) == ErrorCode::kOk && out.commit_id == 9);
    paged_buf.pop_back();
    EXPECT(DecodeSnapshotResponse(paged_buf, out) == ErrorCode::kMalformedPayload);

    // Truncated snapshot must fail cleanly.
    buf.pop_back();
    EXPECT(DecodeSnapshotResponse(buf, out) == ErrorCode::kMalformedPayload);
  }
}

void TestPageCommandAndCommitResult() {
  std::vector<uint8_t> buf;
  CommandRequest out;
  CommandRequest req{7, 3, 5, 1, 2};
  EXPECT(EncodeCommandRequest(req, buf) == ErrorCode::kOk);
  const size_t plain = buf.size();
  for (const int32_t edit : {0, 257}) {
    for (const uint64_t token : {uint64_t{0}, uint64_t{1} << 40}) {
      req.host_edit = edit;
      req.page_token = token;
      EXPECT(EncodeCommandRequest(req, buf) == ErrorCode::kOk);
      EXPECT(buf.size() == plain + (token ? 12u : edit ? 4u : 0u));
      EXPECT(DecodeCommandRequest(buf, out) == ErrorCode::kOk && out.arg == 2 &&
             out.host_edit == edit && out.page_token == token);
    }
  }
  buf.pop_back();
  EXPECT(DecodeCommandRequest(buf, out) == ErrorCode::kMalformedPayload);

  CommitResultRequest result{7, 42, false}, got;
  got.ok = true;
  EXPECT(EncodeCommitResultRequest(result, buf) == ErrorCode::kOk);
  EXPECT(DecodeCommitResultRequest(buf, got) == ErrorCode::kOk &&
         got.session_id == 7 && got.commit_id == 42 && !got.ok);
  buf.push_back(0);
  EXPECT(DecodeCommitResultRequest(buf, got) == ErrorCode::kMalformedPayload);
  EXPECT(IsKnownMessageType(static_cast<uint16_t>(MessageType::kCommitResultRequest)));
}

void TestInputMenuMessagesAndChannel() {
  EXPECT(IsKnownMessageType(
      static_cast<uint16_t>(MessageType::kGetInputMenuStateRequest)));
  EXPECT(IsKnownMessageType(
      static_cast<uint16_t>(MessageType::kInputMenuStateResponse)));
  EXPECT(IsKnownMessageType(
      static_cast<uint16_t>(MessageType::kExecuteInputMenuCommandRequest)));
  EXPECT(IsKnownMessageType(
      static_cast<uint16_t>(MessageType::kExecuteInputMenuCommandResponse)));

  EXPECT(IsInputOptionMenuCommand(InputMenuCommand::kSetAsciiModeOn));
  EXPECT(IsInputOptionMenuCommand(InputMenuCommand::kSetAsciiPunctOff));
  EXPECT(!IsInputOptionMenuCommand(InputMenuCommand::kNone));
  EXPECT(!IsInputOptionMenuCommand(InputMenuCommand::kSetAiEnabledOn));
  EXPECT(IsDesktopMenuCommand(InputMenuCommand::kSetAiEnabledOn));
  EXPECT(IsDesktopMenuCommand(InputMenuCommand::kOpenUserDir));
  EXPECT(!IsDesktopMenuCommand(InputMenuCommand::kSetAsciiModeOff));

  // ChannelKind::kMenu negotiation picks policy.menu_capabilities.
  {
    ServerVersionPolicy policy;
    policy.protocol_major = kProtocolMajorV1;
    policy.min_minor = kProtocolMinorV0;
    policy.max_minor = kProtocolMinorV2;
    policy.input_capabilities = kCapPing | kCapInputSession | kCapInputMenuState;
    policy.control_capabilities = kCapPing | kCapControlManage;
    policy.menu_capabilities = kCapPing | kCapDesktopMenu;

    HelloRequest req;
    req.channel = ChannelKind::kMenu;
    req.protocol_major = kProtocolMajorV1;
    req.min_minor = kProtocolMinorV1;
    req.max_minor = kProtocolMinorV1;
    req.capabilities = kCapPing | kCapDesktopMenu | kCapInputMenuState | kCapControlManage;
    std::vector<uint8_t> buf;
    EXPECT(EncodeHelloRequest(req, buf) == ErrorCode::kOk);
    HelloRequest decoded;
    EXPECT(DecodeHelloRequest(buf, decoded) == ErrorCode::kOk &&
           decoded.channel == ChannelKind::kMenu);

    HelloResponse resp;
    EXPECT(NegotiateHello(decoded, policy, "menu-inst", resp) == ErrorCode::kOk);
    EXPECT(resp.capabilities == (kCapPing | kCapDesktopMenu));
  }

  // GetInputMenuStateRequest round-trip + trailing/truncation.
  {
    GetInputMenuStateRequest req{42}, out{};
    std::vector<uint8_t> buf;
    EXPECT(EncodeGetInputMenuStateRequest(req, buf) == ErrorCode::kOk);
    EXPECT(DecodeGetInputMenuStateRequest(buf, out) == ErrorCode::kOk &&
           out.session_id == 42);
    buf.push_back(0);
    EXPECT(DecodeGetInputMenuStateRequest(buf, out) == ErrorCode::kMalformedPayload);
    buf.resize(4);
    EXPECT(DecodeGetInputMenuStateRequest(buf, out) == ErrorCode::kMalformedPayload);
  }

  // InputMenuStateResponse round-trip + invalid flags/enum/bits.
  {
    InputMenuStateResponse resp;
    resp.has_session = true;
    resp.ascii_mode = true;
    resp.traditionalization = false;
    resp.ascii_punct = true;
    resp.ai_state = InputMenuAiState::kTrippedStalled;
    resp.allowed_actions = kMenuAllowInputOptions | kMenuAllowOpenSettings;
    std::vector<uint8_t> buf;
    EXPECT(EncodeInputMenuStateResponse(resp, buf) == ErrorCode::kOk);
    InputMenuStateResponse out;
    EXPECT(DecodeInputMenuStateResponse(buf, out) == ErrorCode::kOk);
    EXPECT(out.has_session && out.ascii_mode && !out.traditionalization &&
           out.ascii_punct && out.ai_state == InputMenuAiState::kTrippedStalled &&
           out.allowed_actions == resp.allowed_actions);
    auto bad = buf;
    bad[0] |= 0x80u;
    EXPECT(DecodeInputMenuStateResponse(bad, out) == ErrorCode::kMalformedPayload);
    bad = buf;
    bad[1] = 99;
    EXPECT(DecodeInputMenuStateResponse(bad, out) == ErrorCode::kMalformedPayload);
    bad = buf;
    bad[5] = 0x80u;
    EXPECT(DecodeInputMenuStateResponse(bad, out) == ErrorCode::kMalformedPayload);
    bad = buf;
    bad.push_back(0);
    EXPECT(DecodeInputMenuStateResponse(bad, out) == ErrorCode::kMalformedPayload);
    bad = buf;
    bad.pop_back();
    EXPECT(DecodeInputMenuStateResponse(bad, out) == ErrorCode::kMalformedPayload);
  }

  // ExecuteInputMenuCommandRequest rejects kNone and out-of-range commands.
  {
    ExecuteInputMenuCommandRequest req{7, InputMenuCommand::kSetAsciiModeOff}, out{};
    std::vector<uint8_t> buf;
    EXPECT(EncodeExecuteInputMenuCommandRequest(req, buf) == ErrorCode::kOk);
    EXPECT(DecodeExecuteInputMenuCommandRequest(buf, out) == ErrorCode::kOk &&
           out.session_id == 7 && out.command == InputMenuCommand::kSetAsciiModeOff);
    auto bad = buf;
    bad[8] = 0;
    bad[9] = 0;
    EXPECT(DecodeExecuteInputMenuCommandRequest(bad, out) == ErrorCode::kMalformedPayload);
    bad[8] = 99;
    EXPECT(DecodeExecuteInputMenuCommandRequest(bad, out) == ErrorCode::kMalformedPayload);
    EXPECT(EncodeExecuteInputMenuCommandRequest(
               ExecuteInputMenuCommandRequest{1, InputMenuCommand::kNone}, buf) ==
           ErrorCode::kMalformedPayload);
    buf.clear();
    EXPECT(EncodeExecuteInputMenuCommandRequest(req, buf) == ErrorCode::kOk);
    buf.push_back(1);
    EXPECT(DecodeExecuteInputMenuCommandRequest(buf, out) == ErrorCode::kMalformedPayload);
  }

  // ExecuteInputMenuCommandResponse round-trip + invalid status/flags.
  {
    ExecuteInputMenuCommandResponse resp{InputMenuExecStatus::kApplied, true, true, false}, out{};
    std::vector<uint8_t> buf;
    EXPECT(EncodeExecuteInputMenuCommandResponse(resp, buf) == ErrorCode::kOk);
    EXPECT(DecodeExecuteInputMenuCommandResponse(buf, out) == ErrorCode::kOk &&
           out.status == InputMenuExecStatus::kApplied && out.has_ascii_mode &&
           out.ascii_mode && !out.composing);
    auto bad = buf;
    bad[0] = 5;
    EXPECT(DecodeExecuteInputMenuCommandResponse(bad, out) == ErrorCode::kMalformedPayload);
    bad = buf;
    bad[1] |= 0x40u;
    EXPECT(DecodeExecuteInputMenuCommandResponse(bad, out) == ErrorCode::kMalformedPayload);
    bad = buf;
    bad.push_back(0);
    EXPECT(DecodeExecuteInputMenuCommandResponse(bad, out) == ErrorCode::kMalformedPayload);
    bad = buf;
    bad.pop_back();
    EXPECT(DecodeExecuteInputMenuCommandResponse(bad, out) == ErrorCode::kMalformedPayload);
  }
}

void TestControlMessagesRoundTrip() {
  {
    ControlRequest req{"settings.write", "{\"llm_rerank/max_candidates\":8}"};
    std::vector<uint8_t> buf;
    EXPECT(EncodeControlRequest(req, buf) == ErrorCode::kOk);
    ControlRequest out;
    EXPECT(DecodeControlRequest(buf, out) == ErrorCode::kOk);
    EXPECT(out.action == req.action && out.payload_json == req.payload_json);
    buf.push_back(0x01);
    EXPECT(DecodeControlRequest(buf, out) == ErrorCode::kMalformedPayload);
  }
  {
    ControlResponse resp{0, "{\"saved\":true}"};
    std::vector<uint8_t> buf;
    EXPECT(EncodeControlResponse(resp, buf) == ErrorCode::kOk);
    ControlResponse out;
    EXPECT(DecodeControlResponse(buf, out) == ErrorCode::kOk);
    EXPECT(out.status_code == 0 && out.result_json == "{\"saved\":true}");
    buf.pop_back();
    EXPECT(DecodeControlResponse(buf, out) == ErrorCode::kMalformedPayload);
  }
}

}  // namespace

int main() {
  TestGoldenHelloFrame();
  TestPartialAndBackToBackFrames();
  TestInvalidFramesRejectedBeforeAllocation();
  TestVersionNegotiation();
  TestErrorResponseRoundTrip();
  TestInputSessionMessagesRoundTrip();
  TestPageCommandAndCommitResult();
  TestInputMenuMessagesAndChannel();
  TestControlMessagesRoundTrip();

  if (g_failures > 0) {
    std::cerr << g_failures << " test assertion(s) failed.\n";
    return 1;
  }
  std::cout << "All suzu_win_protocol tests passed.\n";
  return 0;
}
