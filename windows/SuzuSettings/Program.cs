using System.Runtime.InteropServices;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml;
using Microsoft.Windows.AppLifecycle;
using SuzuSettings.Services;

namespace SuzuSettings;

public static class Program
{
    public static string? CustomControlPipe { get; private set; }

    /// <summary>启动参数 --page &lt;分区&gt; 指定的起始页（例如托盘的更新通知打开 status）。</summary>
    public static string? StartPage { get; private set; }

    /// <summary>
    /// 启动参数 --preview-update：打开“状态与诊断”并用内置的 v1.7.0 说明展示更新弹窗，供查看界面。
    /// 不下载、不写更新状态，正式版也可用。
    /// </summary>
    public static bool PreviewUpdate { get; private set; }
    public static bool ShowUpdate { get; private set; }

    public const string PreviewUpdateArg = "--preview-update";
    public const string ShowUpdateArg = "--show-update";

    /// <summary>跑一个无界面命令：输出写到标准输出（接了管道或重定向时可见），有 --result-file 时另写一份。</summary>
    private static int RunCli(string[] args, Func<TextWriter, TextWriter, Task<int>> body)
    {
        var buffer = new StringWriter();
        var err = new StringWriter();
        int code = body(buffer, err).GetAwaiter().GetResult();
        Console.Out.Write(buffer.ToString());
        Console.Error.Write(err.ToString());
        for (int i = 0; i + 1 < args.Length; i++)
        {
            if (args[i] != "--result-file") continue;
            try
            {
                File.WriteAllText(args[i + 1], buffer.ToString() + err.ToString());
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
            }
        }
        return code;
    }

    [DllImport("kernel32.dll")] private static extern bool AttachConsole(int processId);
    [DllImport("kernel32.dll")] private static extern IntPtr GetStdHandle(int which);

    /// <summary>标准输入输出一律用不带 BOM 的 UTF-8。没有接管道、从终端直接运行时，输出写到那个终端。</summary>
    private static int ThemeCli(string[] args)
    {
        if (GetStdHandle(-11) == IntPtr.Zero && AttachConsole(-1)) return Services.ThemeKit.ThemeCommand.RunCli(args, Console.In, Console.Out, Console.Error);
        var utf8 = new System.Text.UTF8Encoding(false);
        using var input = new StreamReader(Console.OpenStandardInput(), utf8);
        using var output = new StreamWriter(Console.OpenStandardOutput(), utf8);
        using var error = new StreamWriter(Console.OpenStandardError(), utf8) { AutoFlush = true };
        return Services.ThemeKit.ThemeCommand.RunCli(args, input, output, error);
    }

    public static string? PageArg(IReadOnlyList<string> args)
    {
        for (int i = 0; i + 1 < args.Count; i++)
        {
            if (args[i] == "--page") return args[i + 1];
        }
        return null;
    }

    [STAThread]
    public static int Main(string[] args)
    {
        // SuzuServer 定时调起的无界面更新检查（正式版也有）：到时间才联网，要提醒时退出码为 10
        if (args.Length >= 1 && args[0] == "--background-update-check")
        {
            Services.NetworkRoutes.Shared.BindDefault();
            return Services.UpdateService.RunBackgroundCheckAsync(
                Services.UpdateService.DefaultStatePath,
                Services.UpdateService.InstalledVersion(),
                Services.UpdateService.FetchLatestAsync,
                DateTimeOffset.Now).GetAwaiter().GetResult();
        }
        // SuzuServer 在后台启动，做完一次 WebDAV 自动同步就退出（正式版也有）。不建立界面，退出码见 OfflineBackground
        if (args.Length == 2 && args[0] == "--sync-offline")
        {
            return (int)new Services.Offline.OfflineActions(args[1], new Services.Offline.OfflineCore((string?)null),
                new Services.Offline.CredentialSecrets()).Background();
        }
        // 安装程序勾选的模型下载（正式版也有）：以普通用户身份运行、不开窗口，进度写进 --progress-file
        if (args.Length >= 1 && args[0] == "--installer-downloads")
        {
            return Services.InstallerDownloads.RunAsync(args).GetAwaiter().GetResult();
        }
        // 方寸画廊的无界面命令（正式版也有，与 Mac 的同名参数对应）：打印外观包指纹、按画廊源自检下载安装
        if (args.Length >= 2 && args[0] == "--theme-digest")
        {
            return RunCli(args, (o, e) => Task.FromResult(GalleryCli.ThemeDigest(args[1], o, e)));
        }
        if (args.Length >= 3 && args[0] == "--gallery-sync")
        {
            return RunCli(args, (o, _) => GalleryCli.GallerySyncAsync(args[1], args[2], o));
        }
        // 主题工具的命令行和 MCP 服务（theme mcp，AI 应用经 SuzuMcp.exe 启动它）
        if (args.Length >= 1 && args[0] == "theme") return ThemeCli(args[1..]);
        StartPage = PageArg(args);
        PreviewUpdate = args.Contains(PreviewUpdateArg);
        ShowUpdate = args.Contains(ShowUpdateArg);
        if (PreviewUpdate || ShowUpdate) StartPage = "about";

#if SUZU_SETTINGS_TEST_CLI
        // 测试故意发坏请求，失败记录不写进本机正在使用的 Suzu 日志
        Models.DiagnosticsLog.LogDirectory = Path.Combine(Path.GetTempPath(), "suzu-settings-tests", "logs");
        if (args.Length >= 4 && args[0] == "--offline-test") return Services.Offline.OfflineTestCli.Run(args[1..]);
        // Headless control-channel probe for CI & integration tests ONLY.
        if (args.Length >= 2 && args[0] == "--probe-control")
        {
            string pipeName = args[1];
            string? resultFile = FindArgValue(args, "--result-file");

            uint abi = ControlClient.GetAbiVersion();
            const ulong nonce = 0x5A5A1234ABCD0001ul;
            ControlPingReply reply = ControlClient.Ping(pipeName, 3000, nonce);
            if (reply.Status != ControlStatus.Ok || reply.EchoedNonce != nonce ||
                string.IsNullOrEmpty(reply.ServerInstanceId))
            {
                string err =
                    $"SuzuSettings control probe failed: abi={abi} status={reply.Status} detail={reply.ErrorDetail}";
                Console.Error.WriteLine(err);
                WriteResultFile(resultFile, err);
                return 1;
            }
            string okLine =
                $"SuzuSettings control probe ok: abi={abi} proto={reply.ProtocolMajor}.{reply.NegotiatedMinor} caps=0x{reply.Capabilities:X} instance={reply.ServerInstanceId}";
            Console.WriteLine(okLine);
            WriteResultFile(resultFile, okLine);
            return 0;
        }

        // Headless control action invoker for CI & integration tests ONLY.
        if (args.Length >= 3 && args[0] == "--invoke-control")
        {
            string pipeName = args[1];
            string action = args[2];
            string payload = FindArgValue(args, "--payload") ?? "{}";
            string? payloadFile = FindArgValue(args, "--payload-file");
            if (!string.IsNullOrEmpty(payloadFile) && File.Exists(payloadFile))
            {
                payload = File.ReadAllText(payloadFile);
            }
            string? resultFile = FindArgValue(args, "--result-file");

            ControlInvokeReply reply = ControlClient.Invoke(pipeName, 30000, action, payload);
            if (reply.Status != ControlStatus.Ok)
            {
                string err = $"status={reply.Status} detail={reply.ErrorDetail}";
                Console.Error.WriteLine(err);
                WriteResultFile(resultFile, err);
                return 1;
            }
            string outText = $"action_status={reply.ActionStatus}\n{reply.ResultJson ?? "{}"}";
            Console.WriteLine(outText);
            WriteResultFile(resultFile, outText);
            return reply.ActionStatus == 0 ? 0 : 2;
        }

        // Helper for integration test: serialize a migration payload via System.Text.Json
        // (including default \uXXXX escaping for non-ASCII paths) and invoke the server.
        if (args.Length >= 4 && args[0] == "--invoke-migration-json")
        {
            string pipeName = args[1];
            string action = args[2];
            string sourceDir = args[3];
            bool overwrite = args.Contains("--overwrite");
            string? resultFile = FindArgValue(args, "--result-file");

            string payload = System.Text.Json.JsonSerializer.Serialize(new
            {
                source_dir = sourceDir,
                overwrite_existing = overwrite,
            });
            ControlInvokeReply reply = ControlClient.Invoke(pipeName, 30000, action, payload);
            if (reply.Status != ControlStatus.Ok)
            {
                string err = $"status={reply.Status} detail={reply.ErrorDetail}";
                Console.Error.WriteLine(err);
                WriteResultFile(resultFile, err);
                return 1;
            }
            string outText = $"action_status={reply.ActionStatus}\n{reply.ResultJson ?? "{}"}";
            Console.WriteLine(outText);
            WriteResultFile(resultFile, outText);
            return reply.ActionStatus == 0 ? 0 : 2;
        }

        // 下载模型库里的一个模型（与设置页同一段代码），用于在本机测试服务上验收下载、校验与安装。
        // 用法：--pleroma-download <控制管道> <模型 id> [--cancel-after 秒] [--result-file 文件]；下载源见 ModelDownloadService.ModelHosts
        if (args.Length >= 3 && args[0] == "--pleroma-download")
        {
            string? resultFile = FindArgValue(args, "--result-file");
            string outText;
            int code;
            try
            {
                PleromaLibrary? lib = new PleromaService(args[1]).LibraryAsync().GetAwaiter().GetResult();
                PleromaModel? m = lib?.Models.FirstOrDefault(x => x.Id == args[2]);
                if (lib == null || m == null)
                {
                    outText = "error=模型库里没有这个模型";
                    code = 1;
                }
                else
                {
                    // --cancel-after 秒：模拟用户点“停止”
                    using var cts = new CancellationTokenSource();
                    if (double.TryParse(FindArgValue(args, "--cancel-after"), out double sec)) cts.CancelAfter(TimeSpan.FromSeconds(sec));
                    PleromaDownloads.InstallAsync(new ModelDownloadService(), m, lib.Dir, null, cts.Token)
                        .GetAwaiter().GetResult();
                    outText = "ok";
                    code = 0;
                }
            }
            catch (OperationCanceledException)
            {
                outText = "canceled";
                code = 3;
            }
            catch (Exception ex)
            {
                outText = "error=" + ex.Message;
                code = 2;
            }
            Console.WriteLine(outText);
            WriteResultFile(resultFile, outText);
            return code;
        }

        CustomControlPipe = FindArgValue(args, "--control-pipe");
#else
        // Release build MUST NOT expose headless CLI control flags so other same-user
        // processes cannot abuse SuzuSettings.exe as a proxy to SuzuServer's control pipe.
        foreach (string a in args)
        {
            if (a == "--probe-control" || a == "--invoke-control" ||
                a == "--invoke-migration-json" || a == "--control-pipe" || a == "--pleroma-download" || a == "--offline-test")
            {
                Console.Error.WriteLine($"Release SuzuSettings rejects CLI control flag: {a}");
                return 2;
            }
        }
#endif

        WinRT.ComWrappersSupport.InitializeComWrappers();
        // 双保险：确保 unpackaged WinUI 3 进程在创建任何窗口前进入 PerMonitorV2 高分屏模式。
        SetProcessDpiAwarenessContext(DpiAwarenessContextPerMonitorAwareV2);
        if (RedirectToExistingInstance())
        {
            return 0;
        }
        Application.Start(_ =>
        {
            var context = new DispatcherQueueSynchronizationContext(
                DispatcherQueue.GetForCurrentThread());
            SynchronizationContext.SetSynchronizationContext(context);
            new App();
        });
        return 0;
    }

    // 同一用户只开一个设置窗口：后启动的实例把激活转给已有实例后退出，
    // 已有实例在 App.OnRedirectedActivation 里把窗口提到前台。
    private const string SingleInstanceKey = "SuzuSettings.Main";

    private static bool RedirectToExistingInstance()
    {
        AppInstance main;
        try
        {
            main = AppInstance.FindOrRegisterForKey(SingleInstanceKey);
        }
        catch (Exception ex)
        {
            System.Diagnostics.Trace.TraceWarning("单实例检查失败，按新窗口打开：" + ex.Message);
            return false;
        }
        if (main.IsCurrent)
        {
            return false;
        }
        try
        {
            // 让已有实例有权把自己切到前台（本进程刚由用户点击启动，持有前台权限）。
            AllowSetForegroundWindow(main.ProcessId);
            AppActivationArguments args = AppInstance.GetCurrent().GetActivatedEventArgs();
            // 在线程池上等待，避免在 STA 主线程上同步等 WinRT 异步操作卡死。最多等 3 秒：
            // 已有实例卡住时不让这次启动也跟着挂住。
            Task redirect = Task.Run(() => main.RedirectActivationToAsync(args).AsTask());
            redirect.Wait(TimeSpan.FromSeconds(3));
            return true;
        }
        catch (Exception ex)
        {
            // 例如已有实例以管理员身份运行、这次是普通权限：转交不过去，就自己开一个窗口。
            System.Diagnostics.Trace.TraceWarning("转交给已有设置窗口失败，按新窗口打开：" + ex.Message);
            return false;
        }
    }

    private static readonly IntPtr DpiAwarenessContextPerMonitorAwareV2 = new(-4);

    [DllImport("user32.dll")]
    private static extern bool SetProcessDpiAwarenessContext(IntPtr dpiContext);

    [DllImport("user32.dll")]
    private static extern bool AllowSetForegroundWindow(uint processId);

#if SUZU_SETTINGS_TEST_CLI
    private static string? FindArgValue(string[] args, string flag)
    {
        for (int i = 0; i + 1 < args.Length; i++)
        {
            if (args[i] == flag)
            {
                return args[i + 1];
            }
        }
        return null;
    }

    private static void WriteResultFile(string? path, string text)
    {
        if (!string.IsNullOrEmpty(path))
        {
            File.WriteAllText(path, text + Environment.NewLine);
        }
    }
#endif
}
