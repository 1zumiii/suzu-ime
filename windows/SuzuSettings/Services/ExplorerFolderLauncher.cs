using System.Diagnostics;

namespace SuzuSettings.Services;

public sealed class ExplorerFolderLauncher : IFolderLauncher
{
    public bool TryOpenFolder(string? path)
    {
        if (string.IsNullOrEmpty(path) || !Directory.Exists(path)) return false;
        // 路径加引号：用户名或目录名带空格时，explorer 会把它拆成几个参数。
        // 末尾的反斜杠会和引号连成 \"，补一个 "." 避开。
        string arg = path.EndsWith('\\') ? path + "." : path;
        Process.Start(new ProcessStartInfo("explorer.exe", "\"" + arg + "\"") { UseShellExecute = true });
        return true;
    }
}
