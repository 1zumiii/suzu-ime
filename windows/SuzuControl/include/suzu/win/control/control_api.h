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

typedef struct SuzuControlPreviewResult {
  uint32_t struct_size;
  int32_t full_w;
  int32_t full_h;
  int32_t panel_x;
  int32_t panel_y;
  int32_t panel_w;
  int32_t panel_h;
  // Owned premultiplied BGRA pixels (full_w * full_h * 4); release with suzu_win_control_free_bytes.
  uint8_t* pbgra_pixels;
  uint32_t pbgra_size;
  uint32_t flags;  // SUZU_CONTROL_PREVIEW_*
} SuzuControlPreviewResult;

// The backdrop keeps moving; render again every frame while the preview is visible.
#define SUZU_CONTROL_PREVIEW_ANIMATED 1u
// scene_theme is set but its file is missing or invalid; the plain style was drawn instead.
#define SUZU_CONTROL_PREVIEW_SCENE_FAILED 2u
// The glow around the panel did not fit the canvas limit and was cropped; a lower dpi shows more of it.
#define SUZU_CONTROL_PREVIEW_CLIPPED 4u

SUZU_WIN_CONTROL_API void suzu_win_control_free_string(char* str);
SUZU_WIN_CONTROL_API void suzu_win_control_free_bytes(uint8_t* buf);
// Frees this thread's preview renderer. A thread that rendered previews must call it before it exits;
// otherwise the renderer is leaked.
SUZU_WIN_CONTROL_API void suzu_win_control_release_preview(void);
// 这个线程之后的预览用自己的一份场景和图片缓存。共用的那份只记得住一个场景，几个线程同时画不同的场景会逐帧重读文件。
// 在这个线程画第一张之前调用，由 suzu_win_control_release_preview 一并释放。
SUZU_WIN_CONTROL_API void suzu_win_control_own_preview_cache(void);

// 共享外观配置：外观文件的键表、整理与转换，场景的编辑规则。method 与参数见 core/render/src/appearance/README.md，
// 不连接服务。返回 JSON，用 suzu_win_control_free_string 释放；内存不足时返回空指针。
SUZU_WIN_CONTROL_API char* suzu_win_control_appearance(const char* method_utf8, const char* args_json_utf8);

// Renders a live candidate preview using the exact same Suzu Render Core + Direct2D/DirectWrite
// pipeline as SuzuServer (including skins under user_dir\skins).
SUZU_WIN_CONTROL_API int32_t suzu_win_control_render_preview(
    const char* appearance_json_utf8,
    const char* user_dir_utf8,
    uint32_t dpi,
    uint8_t system_dark,
    int32_t page_size,
    SuzuControlPreviewResult* out_result);

// What a theme tool wants drawn: its own candidates at a fixed moment of the animation, so that the same input
// always gives the same picture. A selection change since the previous frame on this thread animates like the
// candidate window does, unless `restart` is set: that starts with the theme's appear motion already finished.
typedef struct SuzuControlSample {
  uint32_t struct_size;
  int32_t count;                  // 1-9
  const char* const* words_utf8;
  const char* preedit_utf8;       // NULL or empty: no preedit row
  int32_t highlighted;
  int32_t restart;
  double seconds;                 // >= 0
  int32_t reach[4];               // out: how far solid parts stick out of the panel; left, top, right, bottom
} SuzuControlSample;

// Like suzu_win_control_render_preview. The second word carries the AI marker.
SUZU_WIN_CONTROL_API int32_t suzu_win_control_render_sample(
    const char* appearance_json_utf8,
    const char* user_dir_utf8,
    uint32_t dpi,
    SuzuControlSample* sample,
    SuzuControlPreviewResult* out_result);

// Checks a scene theme with the engine. Models are looked up in user_dir\scenes and the installed ones.
// Returns SUZU_CONTROL_OK, or SUZU_CONTROL_INVALID_ARGUMENT with the reason (always NUL-terminated) in out_error.
SUZU_WIN_CONTROL_API int32_t suzu_win_control_check_scene(
    const char* json_utf8,
    const char* user_dir_utf8,
    char* out_error,
    int32_t capacity);

// One clickable element of the preview, in physical pixels of the full image.
typedef struct SuzuControlPreviewRegion {
  int32_t kind;  // suzu::render::HitKind
  float x;
  float y;
  float w;
  float h;
} SuzuControlPreviewRegion;

// Copies the regions of the last preview rendered on this thread, in drawing order (later ones are on top).
// Returns the total count; pass capacity 0 to query it.
SUZU_WIN_CONTROL_API int32_t suzu_win_control_preview_regions(
    SuzuControlPreviewRegion* out_regions,
    int32_t capacity);

// One light, model, ring or halo of the scene theme, in physical pixels of the full image.
typedef struct SuzuControlScenePart {
  int32_t kind;    // suzu::render::ScenePartKind
  int32_t index;   // position in the matching list of the theme file
  int32_t behind;  // drawn behind the panel
  float x;         // centre at rest
  float y;
  float half_w;    // 0 for lights
  float half_h;
  float tilt;      // rings only, radians
  float stroke;    // rings only
  float anchor_x;  // "position" is relative to this rectangle
  float anchor_y;
  float anchor_w;
  float anchor_h;
} SuzuControlScenePart;

// Same calling convention as suzu_win_control_preview_regions. Hidden parts are not listed.
SUZU_WIN_CONTROL_API int32_t suzu_win_control_preview_scene_parts(
    SuzuControlScenePart* out_parts,
    int32_t capacity);

// Which sample candidate the next previews on this thread select (default 0). Changing it plays the scene's
// selection animation.
SUZU_WIN_CONTROL_API void suzu_win_control_set_preview_highlighted(int32_t index);

// Whether the sample candidates of the next previews on this thread carry a text comment (default 0), for
// editing the comment style.
SUZU_WIN_CONTROL_API void suzu_win_control_set_preview_comment(int32_t on);

// The next preview on this thread acts as if this just happened, for trying out a theme's motion:
// 0 the window appeared, 1 the selection moved, 2 the page turned, 3 a key was typed.
SUZU_WIN_CONTROL_API void suzu_win_control_preview_play(int32_t event);

// The next previews on this thread keep one scene part in one of its states. part_kind: 0 model, 1 sprite, 2 halo,
// 3 ring, 4 light. state -1 lets it go.
SUZU_WIN_CONTROL_API void suzu_win_control_preview_hold_state(int32_t part_kind, int32_t part_index, int32_t state);

// Distance between the visible edges of the two page arrows in the last preview on this thread, at 96 DPI.
SUZU_WIN_CONTROL_API float suzu_win_control_preview_pager_gap(void);

// How far solid parts stick out of the panel in the last preview on this thread, in its pixels; left, top, right, bottom.
// Light and shadow do not count.
SUZU_WIN_CONTROL_API void suzu_win_control_preview_reach(int32_t out_reach[4]);

// Previews use this JSON in place of the file of scene theme `id_utf8`, so edits show before they are saved.
// Pass NULL or an empty id to go back to the files.
SUZU_WIN_CONTROL_API void suzu_win_control_set_scene_draft(
    const char* id_utf8,
    const char* json_utf8);

// Reads a picture or an animation (PNG, APNG, GIF, WebP, BMP, JPEG) for use as pixels in a scene: scaled down to fit
// max_width x max_height, at most max_frames frames spread evenly over the whole animation.
typedef struct SuzuControlSprite {
  uint32_t struct_size;
  int32_t width, height;
  int32_t frames;      // in rgba, one after another
  int32_t animated;    // the file has more than one frame
  double seconds;      // length of the whole animation
  uint8_t* rgba;       // not premultiplied; free with suzu_win_control_free_bytes
} SuzuControlSprite;

SUZU_WIN_CONTROL_API int32_t suzu_win_control_read_sprite(
    const char* path_utf8,
    int32_t max_width,
    int32_t max_height,
    int32_t max_frames,
    SuzuControlSprite* out);

// Checks that a .glb can be used as a scene model. Returns SUZU_CONTROL_OK, or SUZU_CONTROL_INVALID_ARGUMENT
// with the reason (English, always NUL-terminated) in out_error.
SUZU_WIN_CONTROL_API int32_t suzu_win_control_check_model(
    const uint8_t* data,
    int32_t size,
    char* out_error,
    int32_t capacity);

// Transmission of the materials in a .glb, as its file says; what it leaves out is the engine's default.
typedef struct SuzuControlModelGlass {
  int32_t transmits;   // some material lets light through
  float amount, ior, dispersion, density;
  uint8_t tint[4];     // r, g, b, then 1 when the file has textures
} SuzuControlModelGlass;

SUZU_WIN_CONTROL_API int32_t suzu_win_control_model_glass(const uint8_t* data, int32_t size, SuzuControlModelGlass* out);

// WebDAV 同步（ime-303）：解出粘贴来的加入信息，得到 {"service","address","account","code"}，只有同步码时另外三项为空。
// 认不出、不完整或抄错时返回 NULL。用 suzu_win_control_free_string 释放。
// 搬运流程的 suzu_remote_* 也从本库导出，接口见 macos/SuzuSettings/Sources/Sync/RemoteBridge.h。
SUZU_WIN_CONTROL_API char* suzu_win_control_parse_invite(const char* text_utf8);

#ifdef __cplusplus
}
#endif
