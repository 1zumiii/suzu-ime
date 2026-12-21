#pragma once

#include <cstdint>
#include <string>

#include <suzu/win/protocol/messages.h>
#include <suzu/win/transport/pipe_server.h>

namespace suzu::win::server {

std::string GenerateInstanceId();
std::wstring GetServerExeDir();
std::wstring GetDefaultSharedDir();
void SendError(suzu::win::transport::PipeConnection& conn,
               uint32_t request_id,
               suzu::win::protocol::ErrorCode code,
               const std::string& detail);

}  // namespace suzu::win::server
