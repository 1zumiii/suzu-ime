// Swift 只通过这份纯 C 头文件调用输入核心
#include "suzu_core.h"
// 输入法进程用 dlopen 打开核心，经函数表调用
#include "SuzuCoreApi.h"
