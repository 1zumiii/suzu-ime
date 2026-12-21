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
}
