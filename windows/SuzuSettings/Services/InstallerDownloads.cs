using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>
/// 安装程序勾选的模型下载：SuzuSettings.exe --installer-downloads [--preset &lt;组合推理预设 id&gt;] --progress-file &lt;路径&gt;。
/// 由安装程序以当前普通用户身份启动，不开窗口，复用设置程序的下载器（分段并行、测速选源、SHA-256 校验）。
/// 进度写进一个单行 UTF-16 LE 文本文件（无 BOM，NSIS 用 FileReadUTF16LE 读），安装程序把它显示在进度条下方：
/// <c>run|已下载字节|总字节|说明</c>，结束时 <c>done|说明</c> 或 <c>error|原因</c>。
/// </summary>
public static class InstallerDownloads
{
    public static async Task<int> RunAsync(string[] args)
    {
        string? presetId = Arg(args, "--preset");
        string? progressFile = Arg(args, "--progress-file");
        var report = new ProgressFile(progressFile);
        try
        {
            ISettingsService service = new SettingsService(null);

            report.Write("run|0|0|正在连接 Suzu 服务…");
            await WaitForServerAsync(service);

            if (!string.IsNullOrEmpty(presetId))
            {
                await PleromaDownloads.InstallPresetAsync(new PleromaService(null), new ModelDownloadService(), presetId,
                    (bytes, total) => report.Write($"run|{bytes}|{total}|正在下载模型 {Mb(bytes)} / {Mb(total)} MB"),
                    CancellationToken.None);
            }

            report.Write("done|模型已下载");
            return 0;
        }
        catch (Exception ex)
        {
            ErrorLog.Write(nameof(InstallerDownloads), ex);
            report.Write("error|" + ErrorLog.FirstLine(ex.Message).Replace('|', '/'));
            return 1;
        }
    }

    /// <summary>安装程序刚启动服务，等它连上（最多 30 秒）。</summary>
    private static async Task WaitForServerAsync(ISettingsService service)
    {
        for (int i = 0; i < 60; i++)
        {
            var (st, info) = await service.GetStatusAsync();
            if (st == ControlStatus.Ok && info != null) return;
            await Task.Delay(500);
        }
        throw new InvalidOperationException("Suzu 服务没有启动");
    }

    private static string Mb(double bytes) => (bytes / 1048576).ToString("0.0");

    private static string? Arg(string[] args, string flag)
    {
        for (int i = 0; i + 1 < args.Length; i++)
        {
            if (args[i] == flag) return args[i + 1];
        }
        return null;
    }

    /// <summary>整行覆盖写进度文件（先写临时文件再替换），读的一方不会读到半行。下载回调很密，至多每 200 ms 写一次。</summary>
    private sealed class ProgressFile
    {
        private readonly string? _path;
        private long _lastWrite;

        public ProgressFile(string? path) => _path = path;

        public void Write(string line)
        {
            if (string.IsNullOrEmpty(_path)) return;
            bool running = line.StartsWith("run|", StringComparison.Ordinal);
            long now = Environment.TickCount64;
            if (running && now - _lastWrite < 200) return;
            _lastWrite = now;
            // 安装程序正在读时替换会失败：进度行下次再写，结束行要重试到写进去
            for (int attempt = 0; attempt < (running ? 1 : 50); attempt++)
            {
                try
                {
                    string tmp = _path + ".tmp";
                    File.WriteAllText(tmp, line, new System.Text.UnicodeEncoding(false, false));
                    File.Move(tmp, _path, overwrite: true);
                    return;
                }
                catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
                {
                    if (!running) Thread.Sleep(100);
                }
            }
        }
    }
}
