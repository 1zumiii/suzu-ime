#pragma once

#include <string>

// 安装与升级时替换正在被宿主程序加载的 TIP DLL，不要求用户关闭微信、浏览器等程序。
//
// 输入法 DLL 会被每个打过字的程序加载，覆盖和删除都会失败。安装包只把它放到
// payload\<arch>\SuzuTIP.dll（不会被加载），由 SuzuSetup.exe 复制到宿主实际加载的
// tip\<arch>\SuzuTIP.dll 并注册。
//
// 被占用时的替换按微软《Dynamic-Link Library Updates》与小狼毫 WeaselSetup/imesetup.cpp
// 的 copy_file、delete_file：先直接覆盖；失败则把旧文件改名为 .old.N（同卷改名对已加载的
// DLL 也有效），登记为重启后删除，再复制新文件。已打开的程序继续用旧 DLL，之后加载输入法的
// 程序用新 DLL；两者都连同一个新版 SuzuServer，所以服务端必须继续接受旧 TIP 的协议版本。
namespace suzu::win::setup {

// 用 src 替换 dst。dst 被占用时改名为 dst.old.N 并登记重启后删除。成功返回 true。
bool ReplaceFileInUse(const std::wstring& src, const std::wstring& dst);

// 删除 path。被占用时改名为 path.old.N 并登记重启后删除。文件不存在也算成功。
bool RemoveFileInUse(const std::wstring& path);

// 删除 dst.old.0 到 dst.old.9 中已不再被占用的文件。返回仍被占用、没删掉的个数。
int CleanStaleOldFiles(const std::wstring& dst);

// 两个文件内容是否完全相同（任一不存在时为 false）。
bool SameFileContent(const std::wstring& a, const std::wstring& b);

// 0.1.25 及以前的 MSI 直接安装 <arch>\SuzuTIP.dll。迁移时先把它挪开，旧 MSI 卸载时
// 就查不到占用，不会弹出关闭程序的对话框，也不会静默关掉它们。返回 false 表示有文件挪不开。
bool MoveLegacyTipsAside(const std::wstring& install_dir);

// 把 payload 下两个架构的 TIP 放到 tip 下并注册（regsvr32）。内容没变的 DLL 不替换。
// 顺带清理旧结构的 <arch>\SuzuTIP.dll。do_register=false 只换文件，供测试用。返回 0 表示成功。
int InstallTip(const std::wstring& install_dir, bool do_register = true);

// 注销并删除 tip 下的 TIP（被占用的重启后删除）。
int UninstallTip(const std::wstring& install_dir, bool do_register = true);

}  // namespace suzu::win::setup
