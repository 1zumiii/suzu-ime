#include "render_service.h"
#include "candidate_renderer.h"

namespace suzu::win::server {
namespace {
struct SharedFrame {
  render::Surface* view = nullptr;
  HANDLE handle = nullptr;
  ~SharedFrame() {
    if (view) UnmapViewOfFile(view);
    if (handle) CloseHandle(handle);
  }
  bool Create(GUID& id) {
    if (FAILED(CoCreateGuid(&id))) return false;
    handle = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                                0, sizeof(render::Surface), render::Name(id).c_str());
    if (!handle) return false;
    if (GetLastError() == ERROR_ALREADY_EXISTS) return false;
    // A mapped view alone does not keep the name available to OpenFileMapping.
    view = static_cast<render::Surface*>(
        MapViewOfFile(handle, FILE_MAP_WRITE, 0, 0, sizeof(render::Surface)));
    return view != nullptr;
  }
};
struct Apartment {
  HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  ~Apartment() { if (SUCCEEDED(hr)) CoUninitialize(); }
};
}  // namespace

void HandleRender(transport::PipeConnection& conn, const std::wstring& user_dir) {
  using transport::TransportStatus;
  Apartment apartment;
  SharedFrame frame;
  tip::CandidateRenderer renderer(user_dir);
  render::Reply info{};
  std::vector<uint8_t> reply(sizeof(info));
  while (!conn.IsStopRequested()) {
    protocol::Frame msg;
    if (conn.RecvFrame(msg, frame.view ? INFINITE : 1000, true) != TransportStatus::kOk ||
        msg.header.message_type != render::kDraw ||
        msg.payload.size() < sizeof(render::Request)) return;
    render::Request options{};
    auto& payload = msg.payload;
    memcpy(&options, payload.data() + payload.size() - sizeof(options), sizeof(options));
    payload.resize(payload.size() - sizeof(options));
    protocol::SnapshotResponse snapshot;
    if (options.dpi < 48 || options.dpi > 768 || options.toast > 2 ||
        protocol::DecodeSnapshotResponse(payload, snapshot) != protocol::ErrorCode::kOk ||
        snapshot.candidates.size() > 64) return;
    if (!frame.view && !frame.Create(info.mapping)) return;
    if (!renderer.Draw(*frame.view, msg.header.request_id, options, snapshot)) return;
    info.visible = renderer.Visible();
    info.poll = renderer.MayAnimate();
    memcpy(reply.data(), &info, sizeof(info));
    if (conn.SendFrame(render::kReady, msg.header.request_id, reply, 250) !=
        TransportStatus::kOk) return;
  }
}
}  // namespace suzu::win::server
