using System.Diagnostics;

namespace SuzuSettings.Services;

public sealed class ExplorerFolderLauncher : IFolderLauncher
{
    public bool TryOpenFolder(string? path)
    {
        if (string.IsNullOrEmpty(path) || !Directory.Exists(path)) return false;
        Process.Start(new ProcessStartInfo("explorer.exe", path) { UseShellExecute = true });
        return true;
    }
}
