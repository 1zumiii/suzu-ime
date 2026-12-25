using Microsoft.Win32;
using Windows.Management.Deployment;

namespace SuzuSettings.Services.ThemeKit;

/// <summary>本机装的一个 AI 应用。</summary>
/// <param name="Exe">主程序，取图标用。</param>
/// <param name="Launch">要它打开文件时启动哪个程序。</param>
public sealed record AIApp(AIClient Client, string Exe, string Launch)
{
    /// <summary>Codex 自带的命令行。</summary>
    public string? Tool { get; init; }

    /// <summary>找出本机装了哪些：商店版按包名，其余按各自登记的链接协议。</summary>
    public static IReadOnlyList<AIApp> Installed()
    {
        var found = new List<AIApp>();
        foreach (AIClient c in Enum.GetValues<AIClient>())
        {
            AIApp? app = c switch
            {
                AIClient.Claude => Claude(),
                AIClient.Codex => Codex(),
                _ => ByProtocol(c, c.ToString().ToLowerInvariant()),
            };
            if (app != null) found.Add(app);
        }
        return found;
    }

    private static AIApp? Claude()
    {
        if (Package("Claude_pzs8sxrjxfjjc") is not { } dir) return ByProtocol(AIClient.Claude, "claude");
        // 商店版不能直接运行包里的程序，走它登记的命令名
        string alias = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Microsoft", "WindowsApps", "claude-desktop.exe");
        return new(AIClient.Claude, Path.Combine(dir, "app", "Claude.exe"), alias);
    }

    private static AIApp? Codex()
    {
        if (Package("OpenAI.Codex_2p2nqsd0c76g0") is not { } dir) return null;
        string tool = Path.Combine(dir, "app", "resources", "codex.exe"), exe = Path.Combine(dir, "app", "ChatGPT.exe");
        return new(AIClient.Codex, File.Exists(exe) ? exe : tool, exe) { Tool = tool };
    }

    private static string? Package(string family)
    {
        try
        {
            return new PackageManager().FindPackagesForUser("", family).FirstOrDefault()?.InstalledPath;
        }
        catch (Exception ex)
        {
            Models.ErrorLog.Write(nameof(AIApp), ex);   // 查不到就当没装
            return null;
        }
    }

    private static AIApp? ByProtocol(AIClient client, string scheme)
    {
        using RegistryKey? key = Registry.ClassesRoot.OpenSubKey($@"{scheme}\shell\open\command");
        if (key?.GetValue("") is not string command) return null;
        string exe = command.StartsWith('"') ? command[1..].Split('"')[0] : command.Split(' ')[0];
        return File.Exists(exe) ? new(client, exe, exe) : null;
    }
}
