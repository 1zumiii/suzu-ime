#pragma once
#include <suzu/win/protocol/render.h>
#include <suzu/win/transport/pipe_server.h>
namespace suzu::win::server {
void HandleRender(transport::PipeConnection& conn, const std::wstring& user_dir);
}
