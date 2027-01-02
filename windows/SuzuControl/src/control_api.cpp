#define SUZU_WIN_CONTROL_EXPORTS
#include <suzu/win/control/control_api.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "appearance_config.h"
#include "candidate_renderer.h"
#include "candidate_skin.h"

#include <suzu/win/protocol/errors.h>
#include <suzu/win/protocol/frame.h>
#include <suzu/win/protocol/messages.h>
#include <suzu/win/transport/pipe_client.h>
#include <suzu/win/transport/pipe_endpoint.h>

#include <suzu/win/skin/skin_codec.h>

#include "suzu/appearance/appearance.h"
#include "suzu/render/c_api.h"

namespace {

using namespace suzu::win::protocol;
using namespace suzu::win::transport;

char* DupString(const std::string& s) {
  if (s.empty()) {
    return nullptr;
  }
  char* buf = static_cast<char*>(std::malloc(s.size() + 1));
  if (buf == nullptr) {
    return nullptr;
  }
  std::memcpy(buf, s.data(), s.size());
  buf[s.size()] = '\0';
  return buf;
}

int32_t MapTransportStatus(TransportStatus status) {
  switch (status) {
    case TransportStatus::kOk:
      return SUZU_CONTROL_OK;
    case TransportStatus::kInvalidArgument:
      return SUZU_CONTROL_INVALID_ARGUMENT;
    case TransportStatus::kConnectFailed:
      return SUZU_CONTROL_CONNECT_FAILED;
    case TransportStatus::kTimeout:
      return SUZU_CONTROL_TIMEOUT;
    case TransportStatus::kDisconnected:
      return SUZU_CONTROL_DISCONNECTED;
    case TransportStatus::kAccessDenied:
      return SUZU_CONTROL_UNAUTHORIZED;
    case TransportStatus::kProtocolError:
      return SUZU_CONTROL_PROTOCOL_ERROR;
    case TransportStatus::kIoError:
      return SUZU_CONTROL_INTERNAL_ERROR;
  }
  return SUZU_CONTROL_INTERNAL_ERROR;
}

int32_t MapProtocolError(ErrorCode code) {
  switch (code) {
    case ErrorCode::kOk:
      return SUZU_CONTROL_OK;
    case ErrorCode::kVersionMismatch:
      return SUZU_CONTROL_VERSION_MISMATCH;
    case ErrorCode::kUnauthorized:
      return SUZU_CONTROL_UNAUTHORIZED;
    default:
      return SUZU_CONTROL_PROTOCOL_ERROR;
  }
}

}  // namespace

constexpr uint32_t kNotFoundGraceMs = 300;

extern "C" {

uint32_t suzu_win_control_abi_version(void) {
  return SUZU_WIN_CONTROL_ABI_VERSION;
}

void suzu_win_control_free_string(char* str) { std::free(str); }

int32_t suzu_win_control_ping(const char* pipe_name_utf8,
                              uint32_t timeout_ms,
                              uint64_t nonce,
                              SuzuControlPingResult* out_result) {
  if (out_result == nullptr ||
      out_result->struct_size != sizeof(SuzuControlPingResult)) {
    return SUZU_CONTROL_INVALID_ARGUMENT;
  }

  out_result->protocol_major = 0;
  out_result->negotiated_minor = 0;
  out_result->capabilities = 0;
  out_result->echoed_nonce = 0;
  out_result->server_instance_id = nullptr;
  out_result->error_detail = nullptr;

  try {
    std::wstring pipe_name;
    if (pipe_name_utf8 != nullptr && pipe_name_utf8[0] != '\0') {
      if (!Utf8ToWide(pipe_name_utf8, pipe_name)) {
        return SUZU_CONTROL_INVALID_ARGUMENT;
      }
    } else {
      pipe_name = BuildDefaultControlPipeName();
    }

    const uint32_t eff_timeout = timeout_ms == 0 ? 3000u : timeout_ms;

    PipeClient client;
    // 服务没在运行时 300 ms 内就报连不上，不空等满超时（设置程序会自己拉起服务再试）
    TransportStatus ts = client.Connect(pipe_name, eff_timeout, kNotFoundGraceMs);
    if (ts != TransportStatus::kOk) {
      return MapTransportStatus(ts);
    }

    // 1. Control-channel Hello.
    HelloRequest hello;
    hello.channel = ChannelKind::kControl;
    hello.client_arch = ClientArch::kX64;
    hello.protocol_major = kProtocolMajorV1;
    hello.min_minor = kProtocolMinorV0;
    hello.max_minor = kProtocolMinorV2;
    hello.capabilities = kCapPing | kCapControlStatus | kCapControlManage;
    hello.client_name = "SuzuControl";

    std::vector<uint8_t> payload;
    if (EncodeHelloRequest(hello, payload) != ErrorCode::kOk) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }

    ts = client.SendFrame(static_cast<uint16_t>(MessageType::kHelloRequest), 1,
                          payload, eff_timeout);
    if (ts != TransportStatus::kOk) {
      return MapTransportStatus(ts);
    }

    Frame reply;
    ts = client.RecvFrame(reply, eff_timeout);
    if (ts != TransportStatus::kOk) {
      return MapTransportStatus(ts);
    }
    if (reply.header.request_id != 1) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }

    if (reply.header.message_type ==
        static_cast<uint16_t>(MessageType::kErrorResponse)) {
      ErrorResponse err;
      if (DecodeErrorResponse(reply.payload, err) == ErrorCode::kOk) {
        out_result->error_detail = DupString(err.detail);
        return MapProtocolError(err.code);
      }
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }
    if (reply.header.message_type !=
        static_cast<uint16_t>(MessageType::kHelloResponse)) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }

    HelloResponse hello_resp;
    if (DecodeHelloResponse(reply.payload, hello_resp) != ErrorCode::kOk) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }

    // 2. Ping round-trip.
    PingRequest ping{nonce, "control-ping"};
    if (EncodePingRequest(ping, payload) != ErrorCode::kOk) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }
    ts = client.SendFrame(static_cast<uint16_t>(MessageType::kPingRequest), 2,
                          payload, eff_timeout);
    if (ts != TransportStatus::kOk) {
      return MapTransportStatus(ts);
    }

    ts = client.RecvFrame(reply, eff_timeout);
    if (ts != TransportStatus::kOk) {
      return MapTransportStatus(ts);
    }
    if (reply.header.request_id != 2 ||
        reply.header.message_type !=
            static_cast<uint16_t>(MessageType::kPingResponse)) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }

    PingResponse ping_resp;
    if (DecodePingResponse(reply.payload, ping_resp) != ErrorCode::kOk) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }

    out_result->protocol_major = hello_resp.protocol_major;
    out_result->negotiated_minor = hello_resp.negotiated_minor;
    out_result->capabilities = hello_resp.capabilities;
    out_result->echoed_nonce = ping_resp.nonce;
    out_result->server_instance_id = DupString(ping_resp.server_instance_id);
    return SUZU_CONTROL_OK;
  } catch (...) {
    return SUZU_CONTROL_INTERNAL_ERROR;
  }
}

int32_t suzu_win_control_invoke(const char* pipe_name_utf8,
                                uint32_t timeout_ms,
                                const char* action_utf8,
                                const char* payload_json_utf8,
                                SuzuControlInvokeResult* out_result) {
  if (out_result == nullptr ||
      out_result->struct_size != sizeof(SuzuControlInvokeResult) ||
      action_utf8 == nullptr || action_utf8[0] == '\0') {
    return SUZU_CONTROL_INVALID_ARGUMENT;
  }

  out_result->action_status = 0;
  out_result->result_json = nullptr;
  out_result->error_detail = nullptr;

  try {
    std::wstring pipe_name;
    if (pipe_name_utf8 != nullptr && pipe_name_utf8[0] != '\0') {
      if (!Utf8ToWide(pipe_name_utf8, pipe_name)) {
        return SUZU_CONTROL_INVALID_ARGUMENT;
      }
    } else {
      pipe_name = BuildDefaultControlPipeName();
    }

    const uint32_t eff_timeout = timeout_ms == 0 ? 5000u : timeout_ms;

    PipeClient client;
    // 服务没在运行时 300 ms 内就报连不上，不空等满超时（设置程序会自己拉起服务再试）
    TransportStatus ts = client.Connect(pipe_name, eff_timeout, kNotFoundGraceMs);
    if (ts != TransportStatus::kOk) {
      return MapTransportStatus(ts);
    }

    HelloRequest hello;
    hello.channel = ChannelKind::kControl;
    hello.client_arch = ClientArch::kX64;
    hello.protocol_major = kProtocolMajorV1;
    hello.min_minor = kProtocolMinorV0;
    hello.max_minor = kProtocolMinorV2;
    hello.capabilities = kCapPing | kCapControlStatus | kCapControlManage;
    hello.client_name = "SuzuControl";

    std::vector<uint8_t> payload;
    if (EncodeHelloRequest(hello, payload) != ErrorCode::kOk) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }

    ts = client.SendFrame(static_cast<uint16_t>(MessageType::kHelloRequest), 1,
                          payload, eff_timeout);
    if (ts != TransportStatus::kOk) {
      return MapTransportStatus(ts);
    }

    Frame reply;
    ts = client.RecvFrame(reply, eff_timeout);
    if (ts != TransportStatus::kOk) {
      return MapTransportStatus(ts);
    }
    if (reply.header.request_id != 1) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }
    if (reply.header.message_type ==
        static_cast<uint16_t>(MessageType::kErrorResponse)) {
      ErrorResponse err;
      if (DecodeErrorResponse(reply.payload, err) == ErrorCode::kOk) {
        out_result->error_detail = DupString(err.detail);
        return MapProtocolError(err.code);
      }
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }
    if (reply.header.message_type !=
        static_cast<uint16_t>(MessageType::kHelloResponse)) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }

    HelloResponse hello_resp;
    if (DecodeHelloResponse(reply.payload, hello_resp) != ErrorCode::kOk) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }

    ControlRequest req;
    req.action = action_utf8;
    req.payload_json = payload_json_utf8 ? payload_json_utf8 : "{}";
    if (EncodeControlRequest(req, payload) != ErrorCode::kOk) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }

    ts = client.SendFrame(static_cast<uint16_t>(MessageType::kControlRequest),
                          2, payload, eff_timeout);
    if (ts != TransportStatus::kOk) {
      return MapTransportStatus(ts);
    }

    ts = client.RecvFrame(reply, eff_timeout);
    if (ts != TransportStatus::kOk) {
      return MapTransportStatus(ts);
    }
    if (reply.header.request_id != 2) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }
    if (reply.header.message_type ==
        static_cast<uint16_t>(MessageType::kErrorResponse)) {
      ErrorResponse err;
      if (DecodeErrorResponse(reply.payload, err) == ErrorCode::kOk) {
        out_result->error_detail = DupString(err.detail);
        return MapProtocolError(err.code);
      }
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }
    if (reply.header.message_type !=
        static_cast<uint16_t>(MessageType::kControlResponse)) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }

    ControlResponse ctrl_resp;
    if (DecodeControlResponse(reply.payload, ctrl_resp) != ErrorCode::kOk) {
      return SUZU_CONTROL_PROTOCOL_ERROR;
    }

    out_result->action_status = ctrl_resp.status_code;
    out_result->result_json = DupString(ctrl_resp.result_json);
    return SUZU_CONTROL_OK;
  } catch (...) {
    return SUZU_CONTROL_INTERNAL_ERROR;
  }
}

void suzu_win_control_free_bytes(uint8_t* buf) {
  std::free(buf);
}

namespace {
// 裸指针：线程退出时不析构。线程退出回调里释放 Direct2D 会留下一把没人解开的 dxgi 锁，
// 之后任何线程再创建渲染器都会卡死。由 suzu_win_control_release_preview 释放。
thread_local suzu::win::tip::CandidateRenderer* g_tl_preview_renderer = nullptr;
thread_local std::vector<SuzuControlPreviewRegion> g_tl_preview_regions;
thread_local int32_t g_tl_preview_highlighted = 0;  // 画布上示例选中的是第几个
thread_local bool g_tl_preview_comment = false;  // 示例带不带文字注释
thread_local std::vector<SuzuControlScenePart> g_tl_preview_parts;
thread_local int32_t g_tl_preview_play = -1;             // 下一张预览当作发生了这件事
thread_local suzu::render::SceneStates::Hold g_tl_preview_hold{};
thread_local float g_tl_preview_pager_gap = 0.0f;
thread_local suzu::win::render::Reach g_tl_preview_reach{};

thread_local std::shared_ptr<suzu::win::tip::CandidateSkin::Cache>* g_tl_preview_cache = nullptr;  // 这个线程自己的缓存，没有就用共用的

const std::shared_ptr<suzu::win::tip::CandidateSkin::Cache>& PreviewCache() {
  if (g_tl_preview_cache != nullptr) return *g_tl_preview_cache;
  static const auto cache = std::make_shared<suzu::win::tip::CandidateSkin::Cache>();
  return cache;
}

extern "C++" template <class T>
int32_t CopyOut(const std::vector<T>& from, T* out, int32_t capacity) {
  const int32_t total = static_cast<int32_t>(from.size());
  if (out != nullptr && capacity > 0) std::copy_n(from.begin(), std::min(total, capacity), out);
  return total;
}
}  // namespace

void suzu_win_control_release_preview(void) {
  delete std::exchange(g_tl_preview_renderer, nullptr);
  delete std::exchange(g_tl_preview_cache, nullptr);
  g_tl_preview_regions.clear();
  g_tl_preview_parts.clear();
}

void suzu_win_control_own_preview_cache(void) {
  if (g_tl_preview_cache != nullptr || g_tl_preview_renderer != nullptr) return;
  try {
    g_tl_preview_cache = new std::shared_ptr<suzu::win::tip::CandidateSkin::Cache>(std::make_shared<suzu::win::tip::CandidateSkin::Cache>());
  } catch (...) {
  }
}

int32_t suzu_win_control_preview_regions(SuzuControlPreviewRegion* out_regions, int32_t capacity) {
  return CopyOut(g_tl_preview_regions, out_regions, capacity);
}

int32_t suzu_win_control_preview_scene_parts(SuzuControlScenePart* out_parts, int32_t capacity) {
  return CopyOut(g_tl_preview_parts, out_parts, capacity);
}

void suzu_win_control_set_preview_highlighted(int32_t index) { g_tl_preview_highlighted = std::max(0, index); }

void suzu_win_control_set_preview_comment(int32_t on) { g_tl_preview_comment = on != 0; }

void suzu_win_control_preview_play(int32_t event) { g_tl_preview_play = event; }

void suzu_win_control_preview_hold_state(int32_t part_kind, int32_t part_index, int32_t state) {
  g_tl_preview_hold = {part_kind, part_index, state};
}

float suzu_win_control_preview_pager_gap(void) { return g_tl_preview_pager_gap; }

void suzu_win_control_preview_reach(int32_t out_reach[4]) {
  if (out_reach == nullptr) return;
  out_reach[0] = g_tl_preview_reach.left;
  out_reach[1] = g_tl_preview_reach.top;
  out_reach[2] = g_tl_preview_reach.right;
  out_reach[3] = g_tl_preview_reach.bottom;
}

void suzu_win_control_set_scene_draft(const char* id_utf8, const char* json_utf8) {
  try {
    const bool on = id_utf8 != nullptr && id_utf8[0] != '\0' && json_utf8 != nullptr;
    PreviewCache()->scenes.SetDraft(on ? id_utf8 : "", on ? json_utf8 : "");
  } catch (...) {
  }
}

int32_t suzu_win_control_read_sprite(const char* path_utf8, int32_t max_width, int32_t max_height, int32_t max_frames,
                                     SuzuControlSprite* out) {
  if (path_utf8 == nullptr || max_width <= 0 || max_height <= 0 || max_frames <= 0 || out == nullptr ||
      out->struct_size < sizeof(SuzuControlSprite)) {
    return SUZU_CONTROL_INVALID_ARGUMENT;
  }
  try {
    std::wstring path;
    suzu::win::skin::Animation all;
    if (!Utf8ToWide(path_utf8, path) || !suzu::win::skin::DecodeFile(path, all) || all.frames.empty() || all.width <= 0 ||
        all.height <= 0) {
      return SUZU_CONTROL_INVALID_ARGUMENT;
    }
    const size_t total = all.frames.size(), count = std::min(total, static_cast<size_t>(max_frames));
    double seconds = 0.0;
    for (const double d : all.delays) seconds += d;
    suzu::win::skin::Animation picked;
    picked.width = all.width;
    picked.height = all.height;
    // 帧太多时隔几帧取一帧，整段的长短不变
    for (size_t i = 0; i < count; ++i) {
      picked.frames.push_back(std::move(all.frames[i * total / count]));
      picked.delays.push_back(0.1);
    }
    const double k = std::min({1.0, double(max_width) / picked.width, double(max_height) / picked.height});
    if (k < 1.0) {
      suzu::win::skin::Animation small_one;
      if (!suzu::win::skin::Resize(picked, std::max(1, int(picked.width * k)), std::max(1, int(picked.height * k)), small_one)) {
        return SUZU_CONTROL_INTERNAL_ERROR;
      }
      picked = std::move(small_one);
    }
    const size_t each = static_cast<size_t>(picked.width) * picked.height * 4;
    auto* bytes = static_cast<uint8_t*>(std::malloc(each * count));
    if (bytes == nullptr) return SUZU_CONTROL_INTERNAL_ERROR;
    for (size_t i = 0; i < count; ++i) std::memcpy(bytes + i * each, picked.frames[i].data(), each);
    out->width = picked.width;
    out->height = picked.height;
    out->frames = static_cast<int32_t>(count);
    out->animated = total > 1 ? 1 : 0;
    out->seconds = seconds;
    out->rgba = bytes;
    return SUZU_CONTROL_OK;
  } catch (...) {
    return SUZU_CONTROL_INTERNAL_ERROR;
  }
}

int32_t suzu_win_control_check_model(const uint8_t* data, int32_t size, char* out_error, int32_t capacity) {
  if (out_error == nullptr || capacity <= 0) return SUZU_CONTROL_INVALID_ARGUMENT;
  out_error[0] = '\0';
  try {
    suzu::render::Mesh mesh;
    std::string error;
    if (data != nullptr && size > 0 && suzu::render::LoadGlbMesh(data, static_cast<size_t>(size), mesh, error)) {
      return SUZU_CONTROL_OK;
    }
    const size_t n = std::min(error.size(), static_cast<size_t>(capacity) - 1);
    std::memcpy(out_error, error.data(), n);
    out_error[n] = '\0';
    return SUZU_CONTROL_INVALID_ARGUMENT;
  } catch (...) {
    return SUZU_CONTROL_INTERNAL_ERROR;
  }
}

int32_t suzu_win_control_model_glass(const uint8_t* data, int32_t size, SuzuControlModelGlass* out) {
  if (data == nullptr || size <= 0 || out == nullptr) return SUZU_CONTROL_INVALID_ARGUMENT;
  try {
    SuzuRenderModelGlass g{};
    if (suzu_render_model_glass(data, static_cast<size_t>(size), &g) == 0) return SUZU_CONTROL_INVALID_ARGUMENT;
    *out = {g.transmits, g.amount, g.ior, g.dispersion, g.density, {g.tint[0], g.tint[1], g.tint[2], g.textured}};
    return SUZU_CONTROL_OK;
  } catch (...) {
    return SUZU_CONTROL_INTERNAL_ERROR;
  }
}

char* suzu_win_control_appearance(const char* method_utf8, const char* args_json_utf8) {
  try {
    return DupString(suzu::appearance::Call(method_utf8 != nullptr ? method_utf8 : "",
                                            args_json_utf8 != nullptr ? args_json_utf8 : "{}"));
  } catch (...) {
    return nullptr;
  }
}

namespace {

extern "C++" suzu::win::protocol::SnapshotResponse PreviewSnapshot(int32_t page_size) {
  // 与设置页预览一致的示例候选（含首项推理标识 ◇ 与翻页状态）
  static const char* kWords[9] = {
      "\xE4\xBD\xA0\xE5\xA5\xBD\xE4\xB8\x96\xE7\x95\x8C",  // 你好世界
      "\xE4\xBD\xA0\xE5\xA5\xBD",                          // 你好
      "\xE6\x8B\x9F\xE5\xA5\xBD",                          // 拟好
      "\xE6\xB3\xA5\xE5\x9A\x8E",                          // 泥嚎
      "\xE4\xBD\xA0\xE8\xB1\xAA",                          // 你豪
      "\xE5\xA6\xAE\xE5\xA5\xBD",                          // 妮好
      "\xE9\x9C\x93\xE8\x99\xB9",                          // 霓虹
      "\xE9\x80\x86\xE8\xA1\x8C",                          // 逆行
      "\xE6\xB3\xA5\xE6\xB2\xB3",                          // 泥河
  };
  const int count = std::clamp(page_size <= 0 ? 5 : page_size, 1, 9);
  suzu::win::protocol::SnapshotResponse snap{};
  snap.preedit = "ni hao shi jie";
  snap.highlighted = g_tl_preview_highlighted % count;
  snap.page_no = 0;
  snap.is_last_page = false;
  snap.ai_state = 3;  // SUZU_AI_READY (✦ AI)
  snap.candidates.reserve(static_cast<size_t>(count));
  for (int i = 0; i < count; ++i) {
    suzu::win::protocol::CandidateItem item{};
    item.label = std::to_string(i + 1);
    item.text = kWords[i];
    // 选中和未选中的标识颜色不同，候选够多时各给一个
    if (i == 0 || (i == 2 && count > 3)) item.comment = "\xE2\x97\x87";  // ◇
    // 选中的和旁边一个各带一条，两种状态都看得到
    if (g_tl_preview_comment && (i == snap.highlighted || i == (snap.highlighted + 1) % count)) {
      item.comment += std::string(item.comment.empty() ? "" : " ") + "ni hao";
    }
    snap.candidates.push_back(std::move(item));
  }
  return snap;
}

extern "C++" suzu::win::protocol::SnapshotResponse SampleSnapshot(const SuzuControlSample& sample) {
  suzu::win::protocol::SnapshotResponse snap{};
  if (sample.preedit_utf8 != nullptr) snap.preedit = sample.preedit_utf8;
  snap.highlighted = sample.highlighted;
  snap.ai_state = 3;
  for (int i = 0; i < sample.count; ++i) {
    suzu::win::protocol::CandidateItem item{};
    item.label = std::to_string(i + 1);
    if (sample.words_utf8[i] != nullptr) item.text = sample.words_utf8[i];
    if (i == 1) item.comment = "\xE2\x97\x88";  // ◈
    snap.candidates.push_back(std::move(item));
  }
  return snap;
}

int32_t RenderPreview(const char* appearance_json_utf8, const char* user_dir_utf8, uint32_t dpi, uint8_t system_dark,
                      const suzu::win::protocol::SnapshotResponse& snap, SuzuControlSample* sample,
                      SuzuControlPreviewResult* out_result) {
  if (out_result == nullptr ||
      out_result->struct_size != sizeof(SuzuControlPreviewResult) ||
      appearance_json_utf8 == nullptr || appearance_json_utf8[0] == '\0') {
    return SUZU_CONTROL_INVALID_ARGUMENT;
  }
  out_result->full_w = 0;
  out_result->full_h = 0;
  out_result->panel_x = 0;
  out_result->panel_y = 0;
  out_result->panel_w = 0;
  out_result->panel_h = 0;
  out_result->pbgra_pixels = nullptr;
  out_result->pbgra_size = 0;
  out_result->flags = 0;
  g_tl_preview_regions.clear();
  g_tl_preview_parts.clear();

  try {
    suzu::win::tip::AppearanceConfig ap{};
    if (!suzu::win::tip::ParseAppearanceJson(appearance_json_utf8, ap)) {
      return SUZU_CONTROL_INVALID_ARGUMENT;
    }

    std::wstring user_dir;
    if (user_dir_utf8 != nullptr && user_dir_utf8[0] != '\0') {
      Utf8ToWide(user_dir_utf8, user_dir);
    }

    if (!g_tl_preview_renderer) {
      g_tl_preview_renderer = new suzu::win::tip::CandidateRenderer(L"", PreviewCache());
    }

    g_tl_preview_renderer->SetPreviewTime(sample != nullptr ? sample->seconds : -1.0, sample != nullptr && sample->restart != 0);
    g_tl_preview_renderer->SetPreviewRoomy(sample == nullptr);   // 编辑画布才要，画廊卡片和缩略图照原样
    g_tl_preview_renderer->PlayPreview(std::exchange(g_tl_preview_play, -1));
    g_tl_preview_renderer->HoldPreview(g_tl_preview_hold.kind, g_tl_preview_hold.source, g_tl_preview_hold.state);
    suzu::win::tip::CandidateRenderer::PreviewOutput pv{};
    if (!g_tl_preview_renderer->RenderPreview(ap, user_dir, dpi == 0 ? 96u : dpi, system_dark != 0, snap, pv) ||
        pv.pbgra.empty()) {
      return SUZU_CONTROL_INTERNAL_ERROR;
    }

    auto* buf = static_cast<uint8_t*>(std::malloc(pv.pbgra.size()));
    if (buf == nullptr) {
      return SUZU_CONTROL_INTERNAL_ERROR;
    }
    std::memcpy(buf, pv.pbgra.data(), pv.pbgra.size());
    out_result->full_w = pv.full_w;
    out_result->full_h = pv.full_h;
    out_result->panel_x = pv.panel_x;
    out_result->panel_y = pv.panel_y;
    out_result->panel_w = pv.panel_w;
    out_result->panel_h = pv.panel_h;
    out_result->pbgra_pixels = buf;
    out_result->pbgra_size = static_cast<uint32_t>(pv.pbgra.size());
    for (const auto& r : pv.regions) {
      g_tl_preview_regions.push_back({static_cast<int32_t>(r.kind), r.rect.left, r.rect.top,
                                      r.rect.Width(), r.rect.Height()});
    }
    for (const auto& p : pv.scene_parts) {
      g_tl_preview_parts.push_back({static_cast<int32_t>(p.kind), p.index, p.behind ? 1 : 0, p.x, p.y, p.half_w,
                                    p.half_h, p.tilt, p.stroke, p.anchor.left, p.anchor.top, p.anchor.Width(),
                                    p.anchor.Height()});
    }
    g_tl_preview_pager_gap = pv.pager_gap;
    g_tl_preview_reach = pv.reach;
    out_result->flags = (pv.animated ? SUZU_CONTROL_PREVIEW_ANIMATED : 0u) |
                        (pv.scene_failed ? SUZU_CONTROL_PREVIEW_SCENE_FAILED : 0u) |
                        (pv.clipped ? SUZU_CONTROL_PREVIEW_CLIPPED : 0u);
    if (sample != nullptr) {
      sample->reach[0] = pv.reach.left;
      sample->reach[1] = pv.reach.top;
      sample->reach[2] = pv.reach.right;
      sample->reach[3] = pv.reach.bottom;
    }
    return SUZU_CONTROL_OK;
  } catch (...) {
    return SUZU_CONTROL_INTERNAL_ERROR;
  }
}

}  // namespace

int32_t suzu_win_control_render_preview(
    const char* appearance_json_utf8,
    const char* user_dir_utf8,
    uint32_t dpi,
    uint8_t system_dark,
    int32_t page_size,
    SuzuControlPreviewResult* out_result) {
  try {
    return RenderPreview(appearance_json_utf8, user_dir_utf8, dpi, system_dark, PreviewSnapshot(page_size), nullptr, out_result);
  } catch (...) {
    return SUZU_CONTROL_INTERNAL_ERROR;
  }
}

int32_t suzu_win_control_render_sample(
    const char* appearance_json_utf8,
    const char* user_dir_utf8,
    uint32_t dpi,
    SuzuControlSample* sample,
    SuzuControlPreviewResult* out_result) {
  if (sample == nullptr || sample->struct_size != sizeof(SuzuControlSample) || sample->count < 1 || sample->count > 9 ||
      sample->words_utf8 == nullptr || sample->highlighted < 0 || sample->highlighted >= sample->count ||
      !(sample->seconds >= 0.0)) {
    return SUZU_CONTROL_INVALID_ARGUMENT;
  }
  try {
    return RenderPreview(appearance_json_utf8, user_dir_utf8, dpi, 0, SampleSnapshot(*sample), sample, out_result);
  } catch (...) {
    return SUZU_CONTROL_INTERNAL_ERROR;
  }
}

int32_t suzu_win_control_check_scene(const char* json_utf8, const char* user_dir_utf8, char* out_error, int32_t capacity) {
  if (out_error == nullptr || capacity <= 0) return SUZU_CONTROL_INVALID_ARGUMENT;
  out_error[0] = '\0';
  try {
    std::wstring user_dir;
    if (user_dir_utf8 != nullptr) Utf8ToWide(user_dir_utf8, user_dir);
    std::string error;
    if (suzu::win::tip::SceneLibrary::Check(user_dir, json_utf8 != nullptr ? json_utf8 : "", error)) return SUZU_CONTROL_OK;
    const size_t n = std::min(error.size(), static_cast<size_t>(capacity) - 1);
    std::memcpy(out_error, error.data(), n);
    out_error[n] = '\0';
    return SUZU_CONTROL_INVALID_ARGUMENT;
  } catch (...) {
    return SUZU_CONTROL_INTERNAL_ERROR;
  }
}

}  // extern "C"
