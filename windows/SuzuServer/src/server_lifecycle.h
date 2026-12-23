#pragma once

#include <string>

// 服务进程的生命周期，服务端与安装程序（SuzuSetup.exe）共用。
namespace suzu::win::server {

// 安装期间暂停自启。安装程序停掉服务后，任何打字的程序里的输入法会在一秒内把服务重新拉起来，
// 新起的服务又占住安装目录里的文件。SetInstallHold 写下一个 3 分钟期限的标记
// （%LOCALAPPDATA%\Suzu\install.hold），期限内以默认身份启动的服务直接退出；安装结束时
// ClearInstallHold 删掉它。安装失败或取消时没人删，靠期限自动失效。
void SetInstallHold();
void ClearInstallHold();
bool InstallHoldActive();

// 安装程序启动服务后等它能接收按键（词库索引已建好）。安装程序先建事件再启动服务，服务就绪时
// 点亮它。事件在登录会话的命名空间里，管理员账号与登录账号不同也能用。
void* CreateInstallReadyEvent();
void SignalInstallReady();

// 请本用户、本会话正在运行的服务正常退出（写干净退出标记，AI 熔断器不会记成崩溃），
// 最多等 8 秒。返回 0 表示没有服务在运行或服务已退出，1 表示等超时。
int RequestServerShutdown();

}  // namespace suzu::win::server
