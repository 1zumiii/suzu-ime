using System.Diagnostics;
using System.IO.Compression;
using System.Text;

namespace SuzuSettings.Services;

/// <summary>
/// 反馈问题时附上的诊断包：最近的日志、版本和运行状态、外观和输入设置、系统记下的崩溃。
/// 只收这里点名的文件，不收输入记录（input_log*）、词库、个人习惯和内存转储；路径里的用户名换成 %USERPROFILE%。
/// </summary>
public static class DiagnosticsBundle
{
    /// <summary>每个日志最多收最后这么多。</summary>
    public const int MaxLogBytes = 2 * 1024 * 1024;
    private static readonly TimeSpan Recent = TimeSpan.FromDays(7);

    private static readonly string[] Logs = { "suzu_server.log", "tip_diag.log", "settings-diagnostics.log", "settings-diagnostics.log.old", "settings-errors.log" };
    private static readonly string[] UserFiles = { "suzu_appearance.json", "suzu_settings.yaml", "rime_llm_log.txt" };

    public static string SuggestedFileName => $"Suzu 诊断日志 {DateTime.Now:yyyyMMdd-HHmm}";

    /// <summary>summary 是版本和运行状态，写成“说明.txt”。读不了的文件跳过，并在说明里列出。</summary>
    public static void Write(string outputPath, string logsDir, string userDir, string summary)
    {
        string tmp = outputPath + ".tmp";
        try
        {
            using (ZipArchive zip = ZipFile.Open(tmp, ZipArchiveMode.Create))
            {
                var skipped = new List<string>();
                foreach (string file in Files(logsDir, userDir))
                {
                    try
                    {
                        Add(zip, Path.GetFileName(file), Tail(file));
                    }
                    catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
                    {
                        skipped.Add($"{Path.GetFileName(file)}：{ex.Message}");
                    }
                }
                if (Crashes() is { Length: > 0 } crashes) Add(zip, "crashes.txt", crashes);
                if (skipped.Count > 0) summary += "\n没能收进来的文件：\n" + string.Join("\n", skipped) + "\n";
                Add(zip, "说明.txt", summary);
            }
            File.Move(tmp, outputPath, overwrite: true);
        }
        finally
        {
            File.Delete(tmp);   // 已经改名或没建成时什么也不做
        }
    }

    private static IEnumerable<string> Files(string logsDir, string userDir)
    {
        IEnumerable<string> core = Directory.Exists(logsDir)
            ? Directory.EnumerateFiles(logsDir, "rime.suzu.windows.*.log")
                .Where(f => new FileInfo(f) is { Length: > 0 } i && i.LastWriteTimeUtc > DateTime.UtcNow - Recent && !f.EndsWith(".INFO.log", StringComparison.Ordinal))
            : Array.Empty<string>();
        return Logs.Select(n => Path.Combine(logsDir, n)).Concat(UserFiles.Select(n => Path.Combine(userDir, n))).Where(File.Exists).Concat(core);
    }

    /// <summary>文件末尾的一段，从完整的一行开始。日志正开着写，要允许别人写。</summary>
    private static string Tail(string path)
    {
        using var f = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
        bool cut = f.Length > MaxLogBytes;
        if (cut) f.Seek(-MaxLogBytes, SeekOrigin.End);
        using var reader = new StreamReader(f, Encoding.UTF8);
        if (cut) reader.ReadLine();
        return reader.ReadToEnd();
    }

    private static void Add(ZipArchive zip, string name, string text)
    {
        using var w = new StreamWriter(zip.CreateEntry(name).Open(), new UTF8Encoding(false));
        w.Write(HideUser(text, Environment.GetFolderPath(Environment.SpecialFolder.UserProfile)));
    }

    /// <summary>路径里的用户目录换成 %USERPROFILE%；正斜杠和 JSON 里双写的反斜杠也认。</summary>
    internal static string HideUser(string text, string profile)
    {
        if (profile.Length == 0) return text;
        foreach (string form in new[] { profile, profile.Replace("\\", "\\\\"), profile.Replace('\\', '/') })
            text = text.Replace(form, "%USERPROFILE%", StringComparison.OrdinalIgnoreCase);
        return text;
    }

    /// <summary>系统事件日志里 Suzu 两个程序最近的崩溃。查不到时为空。</summary>
    private static string Crashes()
    {
        const string query = "*[System[Provider[@Name='Application Error' or @Name='Windows Error Reporting']] and " +
                             "(EventData[Data='SuzuServer.exe'] or EventData[Data='SuzuSettings.exe'])]";
        try
        {
            var start = new ProcessStartInfo(Path.Combine(Environment.SystemDirectory, "wevtutil.exe"))
            {
                UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, StandardOutputEncoding = Encoding.UTF8,
            };
            foreach (string arg in new[] { "qe", "Application", "/q:" + query, "/c:20", "/rd:true", "/f:xml", "/u:true" }) start.ArgumentList.Add(arg);
            using Process p = Process.Start(start)!;
            Task<string> text = p.StandardOutput.ReadToEndAsync();
            if (text.Wait(TimeSpan.FromSeconds(10))) return text.Result.Replace("</Event>", "</Event>\n");
            p.Kill();
            return "";
        }
        catch (Exception ex) when (ex is InvalidOperationException or System.ComponentModel.Win32Exception or AggregateException)
        {
            return "";
        }
    }
}
