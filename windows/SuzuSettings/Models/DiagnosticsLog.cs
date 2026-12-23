namespace SuzuSettings.Models;

/// <summary>
/// 设置程序的诊断日志 %LOCALAPPDATA%\Suzu\logs\settings-diagnostics.log：慢请求、失败请求和界面卡顿。
/// 超过上限时把当前文件改名为 .old 再重写，最多留两份。写不进去不影响界面。
/// </summary>
public static class DiagnosticsLog
{
    private const long MaxBytes = 512 * 1024;
    private static readonly object Gate = new();
    internal static LogRepeat Repeat { get; set; } = new();

    public static string LogDirectory { get; internal set; } = System.IO.Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Suzu", "logs");

    public static string PathOnDisk => System.IO.Path.Combine(LogDirectory, "settings-diagnostics.log");

    /// <summary>测试时改到临时目录；为空时用 PathOnDisk。</summary>
    internal static string? PathOverride { get; set; }

    public static void Write(string kind, string message)
    {
        string path = PathOverride ?? PathOnDisk;
        try
        {
            lock (Gate)
            {
                if (kind == "fail")
                {
                    if (!Repeat.Allow(message, Environment.TickCount64, out string more)) return;
                    message += more;
                }
                Directory.CreateDirectory(System.IO.Path.GetDirectoryName(path)!);
                var info = new FileInfo(path);
                if (info.Exists && info.Length > MaxBytes)
                {
                    File.Move(path, path + ".old", overwrite: true);
                }
                File.AppendAllText(path,
                    $"[{DateTime.Now:yyyy-MM-dd HH:mm:ss.fff}] {kind} {message}{Environment.NewLine}");
            }
        }
        catch
        {
            // 日志只是辅助，写不进去就算了。
        }
    }
}
