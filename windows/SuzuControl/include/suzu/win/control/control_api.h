#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
#if defined(SUZU_WIN_CONTROL_EXPORTS)
#define SUZU_WIN_CONTROL_API __declspec(dllexport)
#else
#define SUZU_WIN_CONTROL_API __declspec(dllimport)
#endif
#else
#define SUZU_WIN_CONTROL_API
#endif

#define SUZU_WIN_CONTROL_ABI_VERSION 1u

typedef enum SuzuControlStatus {
  SUZU_CONTROL_OK = 0,
  SUZU_CONTROL_INVALID_ARGUMENT = 1,
  SUZU_CONTROL_CONNECT_FAILED = 2,
  SUZU_CONTROL_TIMEOUT = 3,
  SUZU_CONTROL_DISCONNECTED = 4,
  SUZU_CONTROL_PROTOCOL_ERROR = 5,
  SUZU_CONTROL_VERSION_MISMATCH = 6,
  SUZU_CONTROL_UNAUTHORIZED = 7,
  SUZU_CONTROL_INTERNAL_ERROR = 8,
} SuzuControlStatus;

typedef struct SuzuControlPingResult {
  uint32_t struct_size;
  uint16_t protocol_major;
  uint16_t negotiated_minor;
  uint64_t capabilities;
  uint64_t echoed_nonce;
  // Owned UTF-8 string; release with suzu_win_control_free_string.
  char* server_instance_id;
  // Owned UTF-8 error detail if any; release with suzu_win_control_free_string.
  char* error_detail;
} SuzuControlPingResult;

typedef struct SuzuControlInvokeResult {
  uint32_t struct_size;
  uint32_t action_status;
  // Owned UTF-8 JSON result; release with suzu_win_control_free_string.
  char* result_json;
  // Owned UTF-8 error detail if any; release with suzu_win_control_free_string.
  char* error_detail;
} SuzuControlInvokeResult;

SUZU_WIN_CONTROL_API uint32_t suzu_win_control_abi_version(void);

// Connects to SuzuServer over the Control channel, performs Hello + Ping,
// and fills out_result. Pass NULL or empty string for pipe_name_utf8 to use
// the current session's default pipe.
SUZU_WIN_CONTROL_API int32_t suzu_win_control_ping(
    const char* pipe_name_utf8,
    uint32_t timeout_ms,
    uint64_t nonce,
    SuzuControlPingResult* out_result);

// Connects to SuzuServer over the Control channel, performs Hello + ControlRequest,
// and returns action_status + result_json.
SUZU_WIN_CONTROL_API int32_t suzu_win_control_invoke(
    const char* pipe_name_utf8,
    uint32_t timeout_ms,
    const char* action_utf8,
    const char* payload_json_utf8,
    SuzuControlInvokeResult* out_result);

SUZU_WIN_CONTROL_API void suzu_win_control_free_string(char* str);

#ifdef __cplusplus
}
#endif
