namespace SuzuSettings.Models;

/// <summary>
/// 把界面层捕获的异常完整写入 %LOCALAPPDATA%\Suzu\logs\settings-errors.log，
/// 反馈条只显示一句话，排查时看这里的堆栈。写日志失败不影响界面。
/// </summary>
public static class ErrorLog
{
    private const long MaxBytes = 512 * 1024;
    private static readonly object Gate = new();
    private static readonly LogRepeat Repeat = new();

    public static string PathOnDisk => System.IO.Path.Combine(DiagnosticsLog.LogDirectory, "settings-errors.log");

    public static void Write(string source, Exception ex)
    {
        try
        {
            lock (Gate)
            {
                if (!Repeat.Allow($"{source} {ex.HResult:X8} {ex.GetType()} {FirstLine(ex.Message)}", Environment.TickCount64, out string more)) return;
                Directory.CreateDirectory(System.IO.Path.GetDirectoryName(PathOnDisk)!);
                var info = new FileInfo(PathOnDisk);
                if (info.Exists && info.Length > MaxBytes)
                {
                    File.Delete(PathOnDisk);
                }
                File.AppendAllText(PathOnDisk,
                    $"[{DateTime.Now:yyyy-MM-dd HH:mm:ss}] {source} HRESULT=0x{ex.HResult:X8}{more}{Environment.NewLine}{ex}{Environment.NewLine}{Environment.NewLine}");
            }
        }
        catch
        {
            // 日志只是辅助，写不进去就算了。
        }
    }

    /// <summary>WinRT 异常的 Message 常把同一句话重复两遍，界面只取第一行。</summary>
    public static string FirstLine(string message)
    {
        string trimmed = message.Trim();
        int nl = trimmed.IndexOfAny(new[] { '\r', '\n' });
        return nl < 0 ? trimmed : trimmed[..nl];
    }
}
