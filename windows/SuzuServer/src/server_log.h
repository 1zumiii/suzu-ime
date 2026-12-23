#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdarg>
#include <cstdio>

namespace suzu::win::server {

// 服务日志，每行带本地时间。整行一次写出，多个线程同时写也不会混在一起。
// 只记状态变化和异常：每次连接都记一行的话，真正有用的几行会被淹掉。
inline void ServerLog(const char* fmt, ...) {
  char text[1024];
  va_list args;
  va_start(args, fmt);
  std::vsnprintf(text, sizeof text, fmt, args);
  va_end(args);
  SYSTEMTIME t;
  GetLocalTime(&t);
  std::fprintf(stderr, "%04u-%02u-%02u %02u:%02u:%02u.%03u [suzu_server] %s\n", t.wYear, t.wMonth, t.wDay,
               t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, text);
  std::fflush(stderr);
}

}  // namespace suzu::win::server
