using System.Diagnostics;
using System.Runtime.InteropServices;
using Microsoft.UI.Dispatching;
using Microsoft.Win32.SafeHandles;
using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>
/// 界面卡顿监视：后台线程每 500 ms 往界面线程投一个空探测，探测 5 秒没被处理就判定卡住，
/// 在诊断日志里记下正在进行的请求，并把进程转储写到 logs\settings-hang\，用来事后看界面线程停在哪。
/// 恢复后再记一行卡了多久。转储只留最新的 MaxDumps 份，同一次运行最多写 MaxDumpsPerRun 份。
/// </summary>
public static class HangWatchdog
{
    private const long ThresholdMs = 5000;
    private const int ProbeIntervalMs = 500;
    private const int MaxDumps = 2;
    private const int MaxDumpsPerRun = 2;

    public static string DumpDirectory { get; } = Path.Combine(DiagnosticsLog.LogDirectory, "settings-hang");

    private static int s_started;
    private static int s_dumpsThisRun;

    public static void Start(DispatcherQueue ui)
    {
        if (Interlocked.Exchange(ref s_started, 1) != 0) return;
        var detector = new HangDetector(ThresholdMs, RequestLog.NowMs);
        var thread = new Thread(() => Run(ui, detector))
        {
            IsBackground = true,
            Name = "SuzuSettings.HangWatchdog",
            Priority = ThreadPriority.AboveNormal,
        };
        thread.Start();
    }

    private static void Run(DispatcherQueue ui, HangDetector detector)
    {
        int probePending = 0;
        while (true)
        {
            Thread.Sleep(ProbeIntervalMs);
            if (Interlocked.CompareExchange(ref probePending, 1, 0) == 0)
            {
                bool queued = ui.TryEnqueue(DispatcherQueuePriority.Normal, () =>
                {
                    Interlocked.Exchange(ref probePending, 0);
                    long? stalled = detector.Alive(RequestLog.NowMs);
                    if (stalled is long ms)
                    {
                        DiagnosticsLog.Write("hang-end", $"界面恢复响应，共卡 {ms} ms");
                    }
                });
                // 队列已关闭：窗口正在退出，不再监视。
                if (!queued) return;
            }

            if (detector.Check(RequestLog.NowMs) is long hungMs)
            {
                OnHang(hungMs);
            }
        }
    }

    private static void OnHang(long hungMs)
    {
        string? dump = Interlocked.Increment(ref s_dumpsThisRun) <= MaxDumpsPerRun ? WriteDump() : null;
        string where = dump != null ? $"转储 {dump}（转储含个人数据，请私下发送，不要贴到公开 issue）" : "本次运行已写满转储，未再写";
        DiagnosticsLog.Write("hang", $"界面线程 {hungMs} ms 未响应，{where}{Environment.NewLine}{RequestLog.Snapshot()}");
    }

    private static string? WriteDump()
    {
        try
        {
            Directory.CreateDirectory(DumpDirectory);
            foreach (FileInfo old in new DirectoryInfo(DumpDirectory).GetFiles("SuzuSettings-*.dmp")
                         .OrderByDescending(f => f.LastWriteTimeUtc).Skip(MaxDumps - 1))
            {
                old.Delete();
            }

            string path = Path.Combine(DumpDirectory, $"SuzuSettings-{DateTime.Now:yyyyMMdd-HHmmss}.dmp");
            using Process self = Process.GetCurrentProcess();
            using var file = new FileStream(path, FileMode.CreateNew, FileAccess.ReadWrite, FileShare.None);
            bool ok = MiniDumpWriteDump(self.Handle, (uint)self.Id, file.SafeFileHandle, DumpType,
                IntPtr.Zero, IntPtr.Zero, IntPtr.Zero);
            if (ok) return path;
            int error = Marshal.GetLastWin32Error();
            file.Dispose();
            File.Delete(path);
            DiagnosticsLog.Write("hang", $"写转储失败 Win32={error}");
        }
        catch (Exception ex)
        {
            DiagnosticsLog.Write("hang", $"写转储失败 {ex.GetType().Name}: {ex.Message}");
        }
        return null;
    }

    // 与 .NET createdump 的 heap 类型相同：带托管堆，dotnet-dump / WinDbg SOS 能还原托管调用栈。
    private const uint DumpType =
        0x00000001 | // MiniDumpWithDataSegs
        0x00000004 | // MiniDumpWithHandleData
        0x00000020 | // MiniDumpWithUnloadedModules
        0x00000200 | // MiniDumpWithPrivateReadWriteMemory
        0x00000800 | // MiniDumpWithFullMemoryInfo
        0x00001000 | // MiniDumpWithThreadInfo
        0x00020000 | // MiniDumpIgnoreInaccessibleMemory
        0x00040000;  // MiniDumpWithTokenInformation

    [DllImport("dbghelp.dll", SetLastError = true)]
    private static extern bool MiniDumpWriteDump(
        IntPtr hProcess, uint processId, SafeFileHandle hFile, uint dumpType,
        IntPtr exceptionParam, IntPtr userStreamParam, IntPtr callbackParam);
}
