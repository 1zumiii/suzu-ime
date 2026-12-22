namespace SuzuSettings.Models;

/// <summary>
/// 对账鼠标按下：系统里按下一次，界面应当很快收到一次。超时没收到就算丢了。
/// Down 来自后台轮询，Received 来自界面线程，两边先后不定。时间一律用单调毫秒数，由调用方传入。
/// </summary>
public sealed class ClickTracker
{
    private readonly object _gate = new();
    private readonly long _timeoutMs, _slackMs;
    private readonly List<long> _pending = new();
    private long? _early;        // 界面先收到、轮询还没看到的那次
    private long _firstLost;
    private int _lost;

    public ClickTracker(long timeoutMs, long slackMs)
    {
        _timeoutMs = timeoutMs;
        _slackMs = slackMs;
    }

    public void Down(long nowMs)
    {
        lock (_gate)
        {
            bool matched = _early is long t && nowMs - t <= _slackMs;
            _early = null;
            if (!matched) _pending.Add(nowMs);
        }
    }

    /// <summary>界面收到一次按下。之前丢过时，返回丢了几次、从第一次丢到现在多久。</summary>
    public (int Lost, long Ms)? Received(long nowMs)
    {
        lock (_gate)
        {
            // 配最近的一次；更早的若真丢了，留给 Check 报告
            if (_pending.Count > 0) _pending.RemoveAt(_pending.Count - 1);
            else _early = nowMs;
            if (_lost == 0) return null;
            var result = (_lost, nowMs - _firstLost);
            _lost = 0;
            return result;
        }
    }

    /// <summary>有按下超时没收到时，返回连续丢了几次；每次按下只报告一回。</summary>
    public int? Check(long nowMs)
    {
        lock (_gate)
        {
            bool any = false;
            while (_pending.Count > 0 && nowMs - _pending[0] >= _timeoutMs)
            {
                if (_lost++ == 0) _firstLost = _pending[0];
                _pending.RemoveAt(0);
                any = true;
            }
            return any ? _lost : null;
        }
    }
}
