namespace SuzuSettings.Models;

/// <summary>
/// 限频的进度回报：下载每收到一块数据都会回报，全部投到界面线程会把消息队列塞满，点击排不上。
/// 这里最多每 IntervalMs 投递一次，完成（≥1）总是投递。在界面线程上创建，回调回到创建时的线程执行。
/// </summary>
public sealed class ThrottledProgress : IProgress<double>
{
    public const long DefaultIntervalMs = 150;

    private readonly Action<double> _handler;
    private readonly SynchronizationContext? _context;
    private readonly Func<long> _clock;
    private readonly long _intervalMs;
    private long _lastMs = long.MinValue / 2;

    public ThrottledProgress(Action<double> handler, long intervalMs = DefaultIntervalMs, Func<long>? clock = null)
    {
        _handler = handler;
        _context = SynchronizationContext.Current;
        _intervalMs = intervalMs;
        _clock = clock ?? (() => RequestLog.NowMs);
    }

    public void Report(double value)
    {
        long now = _clock();
        long last = Interlocked.Read(ref _lastMs);
        if (value < 1.0 && now - last < _intervalMs) return;
        if (Interlocked.CompareExchange(ref _lastMs, now, last) != last && value < 1.0) return;
        if (_context == null) _handler(value);
        else _context.Post(v => _handler((double)v!), value);
    }
}
