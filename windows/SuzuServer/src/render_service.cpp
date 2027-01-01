#include "render_service.h"
#include "candidate_renderer.h"

#include <sddl.h>

#include <suzu/win/transport/pipe_endpoint.h>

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
    // 开始菜单搜索框、UWP 应用等沙盒程序也要能读画面，默认权限不含它们：
    // AC 是所有应用包，S-1-15-2-2 是受限应用包，都只给读取。
    std::wstring user;
    if (!transport::GetCurrentUserSid(user)) return false;
    SECURITY_ATTRIBUTES sa{sizeof(sa)};
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            (L"D:(A;;GA;;;" + user + L")(A;;GR;;;AC)(A;;GR;;;S-1-15-2-2)").c_str(),
            SDDL_REVISION_1, &sa.lpSecurityDescriptor, nullptr)) return false;
    handle = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE,
                                0, sizeof(render::Surface), render::Name(id).c_str());
    const DWORD error = GetLastError();
    LocalFree(sa.lpSecurityDescriptor);
    if (!handle) return false;
    if (error == ERROR_ALREADY_EXISTS) return false;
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

static void HandleRender(transport::PipeConnection& conn, const std::wstring& user_dir,
                         const std::wstring& prefs_path,
                         const std::shared_ptr<tip::CandidateSkin::Cache>& cache) {
  using transport::TransportStatus;
  Apartment apartment;
  SharedFrame frame;
  tip::CandidateRenderer renderer(user_dir, cache, prefs_path);
  render::Reply info{};
  std::vector<uint8_t> reply(sizeof(info));
  while (!conn.IsStopRequested()) {
    protocol::Frame msg;
    // 输入法不等绘制完成就会发来下一条；积压时只画最新的。
    if (conn.RecvLatestFrame(msg, frame.view ? INFINITE : 1000, true) != TransportStatus::kOk ||
        msg.header.message_type != render::kDraw ||
        msg.payload.size() < sizeof(render::Request)) return;
    render::Request options{};
    auto& payload = msg.payload;
    memcpy(&options, payload.data() + payload.size() - sizeof(options), sizeof(options));
    payload.resize(payload.size() - sizeof(options));
    protocol::SnapshotResponse snapshot;
    if (options.dpi < 48 || options.dpi > 768 || options.toast > 3 ||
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

void RunRenderService(transport::PipeServer& server, const std::wstring& input_pipe,
                      const std::wstring& user_dir, const std::wstring& prefs_path) {
  auto cache = std::make_shared<tip::CandidateSkin::Cache>();
  // 在首次按键前异步预解码。临时对象不创建窗口，任务只向缓存发布像素。
  tip::CandidateRenderer(user_dir, cache).Preload();
  server.Run(input_pipe + render::kSuffix, [&](transport::PipeConnection& conn) {
    HandleRender(conn, user_dir, prefs_path, cache);
  });
}
}  // namespace suzu::win::server
