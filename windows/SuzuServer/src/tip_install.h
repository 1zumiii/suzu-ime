#pragma once

#include <string>

// 安装与升级时替换正在被宿主程序加载的 TIP DLL，不要求用户关闭微信、浏览器等程序。
//
// 输入法 DLL 会被每个打过字的程序加载。MSI 若直接拥有这个文件，InstallValidate 会把它
// 算作“将被覆盖或删除的占用文件”并弹窗要求关闭这些程序；这个检查早于执行序列里的任何
// 自定义动作，无法靠自定义动作绕开。所以 MSI 只安装 payload\<arch>\SuzuTIP.dll（不会被
// 加载），由安装器以 SYSTEM 身份运行 SuzuServer.exe --install-tip，把它复制到宿主实际
// 加载的 tip\<arch>\SuzuTIP.dll 并注册。
//
// 被占用时的替换按微软《Dynamic-Link Library Updates》与小狼毫 WeaselSetup/imesetup.cpp
// 的 copy_file、delete_file：先直接覆盖；失败则把旧文件改名为 .old.N（同卷改名对已加载的
// DLL 也有效），登记为重启后删除，再复制新文件。已打开的程序继续用旧 DLL，之后加载输入法的
// 程序用新 DLL；两者都连同一个新版 SuzuServer，所以服务端必须继续接受旧 TIP 的协议版本。
namespace suzu::win::server {

// 用 src 替换 dst。dst 被占用时改名为 dst.old.N 并登记重启后删除。成功返回 true。
bool ReplaceFileInUse(const std::wstring& src, const std::wstring& dst);

// 删除 path。被占用时改名为 path.old.N 并登记重启后删除。文件不存在也算成功。
bool RemoveFileInUse(const std::wstring& path);

// 删除 dst.old.0 到 dst.old.9 中已不再被占用的文件。返回仍被占用、没删掉的个数。
int CleanStaleOldFiles(const std::wstring& dst);

// 两个文件内容是否完全相同（任一不存在时为 false）。
bool SameFileContent(const std::wstring& a, const std::wstring& b);

// SuzuServer.exe --install-tip [安装目录]：把 payload 下两个架构的 TIP 放到 tip 下并注册。
// 内容没变的 DLL 不替换。安装目录缺省为本程序所在目录。返回 0 表示成功。
// do_register=false（--no-register）只换文件不注册，供安装器机制测试用。
// 从 0.1.25 及以前的结构升级时，还会把旧产品直接安装的 <arch>\SuzuTIP.dll 挪开（见实现里的注释）。
int RunInstallTip(const std::wstring& install_dir, bool do_register = true);

// SuzuServer.exe --rollback-tip [安装目录]：升级失败回滚时，把 --install-tip 挪开的
// <arch>\SuzuTIP.dll 放回原处并重新注册，让仍在的旧产品保持原样。
int RunRollbackTip(const std::wstring& install_dir, bool do_register = true);

// SuzuServer.exe --uninstall-tip [安装目录]：注销并删除 tip 下的 TIP（被占用的重启后删除）。
int RunUninstallTip(const std::wstring& install_dir, bool do_register = true);

}  // namespace suzu::win::server
