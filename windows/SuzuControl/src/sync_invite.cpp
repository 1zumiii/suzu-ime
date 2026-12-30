#define SUZU_WIN_CONTROL_EXPORTS
#include <suzu/win/control/control_api.h>

#include <cstdlib>
#include <cstring>
#include <string>

#include "sync/space_code.h"
#include "util/json_lite.h"

// 与核心的 suzu_sync_offline_parse_invite 相同。设置程序不加载输入核心，所以在这里另有一个入口
extern "C" char* suzu_win_control_parse_invite(const char* text_utf8) {
  namespace sy = suzu::input::sync;
  namespace json = suzu::input::json;
  if (!text_utf8) return nullptr;
  try {
    sy::Invite v;
    if (!sy::parse_invite(text_utf8, &v) && !sy::normalize_space_code(text_utf8, &v.code)) return nullptr;
    const std::string out = "{\"service\":" + json::quote(v.service) + ",\"address\":" + json::quote(v.address) + ",\"account\":" +
                            json::quote(v.account) + ",\"code\":" + json::quote(sy::display_space_code(v.code)) + "}";
    char* p = static_cast<char*>(std::malloc(out.size() + 1));
    if (p) std::memcpy(p, out.c_str(), out.size() + 1);
    return p;
  } catch (...) {
    return nullptr;
  }
}
