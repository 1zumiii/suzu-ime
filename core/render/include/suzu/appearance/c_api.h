#pragma once

// 共享外观配置：外观文件的键表、校验、默认值与迁移，场景的编辑规则和草稿。各端的设置界面只负责显示和传递操作。
// 与渲染器分开：这里不画东西，渲染器只收算好的结果。
//
// 全部是 JSON 进、JSON 出，没有状态，可以在任何线程调用。method 与参数见 core/render/src/appearance/README.md。
// 出错时返回 {"error":"…"}。返回的字符串用 suzu_appearance_free 释放；内存不足时返回空指针。

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

char* suzu_appearance_call(const char* method_utf8, const char* args_json_utf8);
void suzu_appearance_free(char* text);

#ifdef __cplusplus
}
#endif
