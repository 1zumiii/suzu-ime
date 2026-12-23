using SuzuSettings.Models;
using Xunit;

namespace SuzuSettings.Tests;

public class HangDetectorTests
{
    [Fact]
    public void ReportsHangOnceAfterThresholdAndRecoveryDuration()
    {
        var d = new HangDetector(5000, 0);
        long now = 0;
        long? hang = null;
        // 界面线程一直没处理探测，看门狗每 500 ms 查一次
        for (int i = 0; i < 9; i++)
        {
            now += 500;
            Assert.Null(d.Check(now));
        }
        now += 500;
        hang = d.Check(now);
        Assert.Equal(5000, hang);
        Assert.True(d.IsHung);
        now += 500;
        Assert.Null(d.Check(now));
        Assert.Equal(5500, d.Alive(now));
        Assert.False(d.IsHung);
        Assert.Null(d.Alive(now + 10));
    }

    [Fact]
    public void ResponsiveUiNeverHangs()
    {
        var d = new HangDetector(5000, 0);
        for (long now = 500; now <= 60_000; now += 500)
        {
            Assert.Null(d.Alive(now - 20));
            Assert.Null(d.Check(now));
        }
    }

    [Fact]
    public void WatchdogGapIsNotCountedAsHang()
    {
        // 睡眠唤醒或整机卡住：看门狗自己隔了很久才醒，不算界面卡住
        var d = new HangDetector(5000, 0);
        Assert.Null(d.Check(500));
        Assert.Null(d.Check(60_000));
        Assert.False(d.IsHung);
        Assert.Null(d.Check(60_500));
    }
}

public class RequestLogTests : IDisposable
{
    private readonly string _dir = Path.Combine(Path.GetTempPath(), "suzu-diag-" + Guid.NewGuid().ToString("N"));

    public RequestLogTests()
    {
        DiagnosticsLog.PathOverride = Path.Combine(_dir, "settings-diagnostics.log");
        DiagnosticsLog.Repeat = new LogRepeat();
        RequestLog.ResetForTests();
    }

    public void Dispose()
    {
        DiagnosticsLog.PathOverride = null;
        RequestLog.ResetForTests();
        try { Directory.Delete(_dir, true); } catch (IOException) { }
    }

    [Theory]
    [InlineData(ControlStatus.Ok, 0u, 10L, false)]
    [InlineData(ControlStatus.Ok, 0u, RequestLog.SlowMs, true)]
    [InlineData(ControlStatus.Timeout, 0u, 10L, true)]
    [InlineData(ControlStatus.Ok, 3u, 10L, true)]
    public void LogsOnlySlowOrFailed(ControlStatus status, uint actionStatus, long ms, bool expected)
    {
        Assert.Equal(expected, RequestLog.ShouldLog(status, actionStatus, ms));
    }

    [Fact]
    public void DescribeTrimsLongErrorToOneLine()
    {
        string text = RequestLog.Describe("settings.write", 12, ControlStatus.Disconnected, 0, "line1\r\nline2" + new string('x', 400));
        Assert.StartsWith("settings.write 12 ms status=Disconnected error=line1 line2", text);
        Assert.DoesNotContain("\n", text);
        Assert.EndsWith("…", text);
    }

    [Fact]
    public void SnapshotShowsPendingAndRecentAndFailuresAreWritten()
    {
        long done = RequestLog.Begin("settings.read");
        RequestLog.End(done, ControlStatus.Timeout, 0, null);
        RequestLog.Begin("models.list");

        string snap = RequestLog.Snapshot();
        Assert.Contains("models.list（已等", snap);
        Assert.Contains("settings.read", snap);

        string log = File.ReadAllText(DiagnosticsLog.PathOverride!);
        Assert.Contains("fail settings.read", log);
        Assert.DoesNotContain("models.list", log);
    }

    [Fact]
    public void RepeatedFailuresAreCountedNotRepeated()
    {
        var r = new LogRepeat();
        Assert.True(r.Allow("status.get 3 ms status=Disconnected", 0, out string more));
        Assert.Equal("", more);
        for (int i = 1; i <= 60; i++) Assert.False(r.Allow($"status.get {i} ms status=Disconnected", i * 1000, out _));
        Assert.True(r.Allow("status.get 3 ms status=Ok action_status=6", 5000, out _));   // 结果不同要另记
        Assert.True(r.Allow("status.get 3 ms status=Ok action_status=3", 5000, out _));
        Assert.True(r.Allow("status.get 9 ms status=Disconnected", 600_000, out more));
        Assert.Contains("60", more);
    }

    [Fact]
    public void ThrottledProgressDropsBurstsButAlwaysDeliversCompletion()
    {
        long now = 0;
        var seen = new List<double>();
        // 没有同步上下文时直接回调（xUnit 自带的上下文会异步投递，顺序不好断言）
        SynchronizationContext? saved = SynchronizationContext.Current;
        SynchronizationContext.SetSynchronizationContext(null);
        ThrottledProgress p;
        try { p = new ThrottledProgress(seen.Add, intervalMs: 150, clock: () => now); }
        finally { SynchronizationContext.SetSynchronizationContext(saved); }
        p.Report(0.1);          // 首次投递
        now = 50; p.Report(0.2);   // 太密，丢
        now = 149; p.Report(0.3);  // 还差 1 ms，丢
        now = 200; p.Report(0.4);  // 投递
        now = 201; p.Report(1.0);  // 完成总是投递
        Assert.Equal(new[] { 0.1, 0.4, 1.0 }, seen);
    }

    [Fact]
    public void StuckDialogNeedsTwoBadChecksAndNormalDialogsStay()
    {
        var detector = new StuckDialogDetector();
        object shown = new(), invisible = new(), orphan = new();

        // 第一轮：异常只记一次，不关（避开打开动画那一下的 0 尺寸）
        Assert.Empty(detector.Observe(new[] { (shown, true, true), (invisible, true, false), (orphan, false, true) }));
        // 第二轮仍异常：两个都判定卡住，正常的不动
        var stuck = detector.Observe(new[] { (shown, true, true), (invisible, true, false), (orphan, false, true) });
        Assert.Equal(2, stuck.Count);
        Assert.Contains(stuck, s => ReferenceEquals(s.Dialog, invisible) && s.Reason == "没有画出来");
        Assert.Contains(stuck, s => ReferenceEquals(s.Dialog, orphan) && s.Reason == "已不在对话框队列里");

        // 中间恢复正常或关掉的，计数清零
        var flaky = new object();
        detector.Observe(new[] { (flaky, true, false) });
        detector.Observe(new[] { (flaky, true, true) });
        Assert.Empty(detector.Observe(new[] { (flaky, true, false) }));
        detector.Observe(Array.Empty<(object, bool, bool)>());
        Assert.Empty(detector.Observe(new[] { (flaky, true, false) }));
    }
}
