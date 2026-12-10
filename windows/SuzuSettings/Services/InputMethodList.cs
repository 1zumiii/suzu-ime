using System.Runtime.InteropServices;
using Microsoft.Win32;
using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>
/// 当前用户的输入法列表（“设置 > 时间和语言 > 语言和区域”里各语言下的键盘）。
/// 安装程序已用同样的办法把 Suzu 加进列表（SuzuSetup SetImeListed），这里供引导页检测和补加。
/// </summary>
public static class InputMethodList
{
    /// <summary>zh-CN 语言下 SuzuTIP 的配置（CLSID 与语言配置 GUID，见 SuzuTIP/src/guids.h）。</summary>
    private const string SuzuProfile =
        "0804:{8E4A6D53-9F72-4C6B-9E8F-3C2A1B5E7D01}{8E4A6D53-9F72-4C6B-9E8F-3C2A1B5E7D02}";

    private const string UserProfileKey = @"Control Panel\International\User Profile";

    /// <summary>Suzu 在不在当前用户的输入法列表里。读的是系统设置和 Get-WinUserLanguageList 用的同一份记录。</summary>
    public static bool IsSuzuListed()
    {
        try
        {
            using RegistryKey? root = Registry.CurrentUser.OpenSubKey(UserProfileKey);
            if (root == null) return false;
            foreach (string language in root.GetSubKeyNames())
            {
                using RegistryKey? key = root.OpenSubKey(language);
                if (key?.GetValueNames().Any(n => string.Equals(n, SuzuProfile, StringComparison.OrdinalIgnoreCase)) == true)
                {
                    return true;
                }
            }
        }
        catch (Exception ex) when (ex is System.Security.SecurityException or UnauthorizedAccessException or IOException)
        {
            ErrorLog.Write(nameof(InputMethodList), ex);
        }
        return false;
    }

    /// <summary>把 Suzu 加进当前用户的输入法列表。只添加，不设为默认输入法；不需要管理员权限。</summary>
    public static bool TryAddSuzu()
    {
        try
        {
            return InstallLayoutOrTip(SuzuProfile, 0) && IsSuzuListed();
        }
        catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException)
        {
            ErrorLog.Write(nameof(InputMethodList), ex);
            return false;
        }
    }

    [DllImport("input.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool InstallLayoutOrTip(string profile, uint flags);
}
