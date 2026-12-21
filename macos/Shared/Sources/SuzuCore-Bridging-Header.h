// Swift 只通过这份纯 C 头文件调用输入核心与跨端渲染核心
#include "suzu_core.h"
// 输入法进程用 dlopen 打开核心，经函数表调用
#include "SuzuCoreApi.h"
// Suzu Render Core 跨端共享渲染核心 C ABI
#include "suzu/render/c_api.h"
