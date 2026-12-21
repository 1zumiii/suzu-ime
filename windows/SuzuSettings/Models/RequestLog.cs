using System.Collections.Concurrent;
using System.Diagnostics;

namespace SuzuSettings.Models;

/// <summary>
/// 记录设置程序发给服务端的请求：慢的（≥ SlowMs）和失败的写进诊断日志；
/// 同时在内存里留着正在进行的请求和最近几条请求，界面卡住时一并写进卡顿记录。
/// 不记请求内容，只记动作名、耗时和结果。
/// </summary>
public static class RequestLog
{
    public const long SlowMs = 1000;
    private const int RecentCapacity = 16;
    private const int MaxDetailChars = 300;

    private static readonly ConcurrentDictionary<long, (string Action, long StartMs)> InFlight = new();
    private static readonly Queue<string> Recent = new();
    private static readonly object RecentGate = new();
    private static long s_nextId;

    public static long NowMs => Stopwatch.GetTimestamp() * 1000 / Stopwatch.Frequency;

    public static long Begin(string action)
    {
        long id = Interlocked.Increment(ref s_nextId);
        InFlight[id] = (action, NowMs);
        return id;
    }

    public static void End(long id, ControlStatus status, uint actionStatus, string? errorDetail)
    {
        if (!InFlight.TryRemove(id, out var entry)) return;
        long elapsed = NowMs - entry.StartMs;
        string line = Describe(entry.Action, elapsed, status, actionStatus, errorDetail);
        lock (RecentGate)
        {
            Recent.Enqueue($"{DateTime.Now:HH:mm:ss.fff} {line}");
            while (Recent.Count > RecentCapacity) Recent.Dequeue();
        }
        if (ShouldLog(status, actionStatus, elapsed))
        {
            DiagnosticsLog.Write(elapsed >= SlowMs && status == ControlStatus.Ok && actionStatus == 0 ? "slow" : "fail", line);
        }
    }

    public static bool ShouldLog(ControlStatus status, uint actionStatus, long elapsedMs) =>
        status != ControlStatus.Ok || actionStatus != 0 || elapsedMs >= SlowMs;

    public static string Describe(string action, long elapsedMs, ControlStatus status, uint actionStatus, string? errorDetail)
    {
        string text = $"{action} {elapsedMs} ms status={status}";
        if (actionStatus != 0) text += $" action_status={actionStatus}";
        if (!string.IsNullOrWhiteSpace(errorDetail))
        {
            string detail = errorDetail.ReplaceLineEndings(" ").Trim();
            if (detail.Length > MaxDetailChars) detail = detail[..MaxDetailChars] + "…";
            text += $" error={detail}";
        }
        return text;
    }

    /// <summary>卡顿记录用：正在进行的请求（已等了多久）和最近完成的请求。</summary>
    public static string Snapshot()
    {
        long now = NowMs;
        var lines = new List<string>();
        var pending = InFlight.Values.OrderBy(v => v.StartMs).ToList();
        lines.Add(pending.Count == 0
            ? "  进行中的请求：无"
            : "  进行中的请求：" + string.Join("，", pending.Select(p => $"{p.Action}（已等 {now - p.StartMs} ms）")));
        lock (RecentGate)
        {
            if (Recent.Count == 0)
            {
                lines.Add("  最近的请求：无");
            }
            else
            {
                lines.Add("  最近的请求：");
                lines.AddRange(Recent.Select(r => "    " + r));
            }
        }
        return string.Join(Environment.NewLine, lines);
    }

    internal static void ResetForTests()
    {
        InFlight.Clear();
        lock (RecentGate) Recent.Clear();
    }
}
