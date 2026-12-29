#pragma once
#include <suzu/win/protocol/render.h>
#include <suzu/win/transport/pipe_server.h>
namespace suzu::win::server {
void RunRenderService(transport::PipeServer& server, const std::wstring& input_pipe,
                      const std::wstring& user_dir, const std::wstring& prefs_path);
}
