namespace SuzuSettings.Models;

/// <summary>
/// 判断界面线程是否卡住。界面线程每处理一次探测就调用 Alive；看门狗线程定时调用 Check。
/// 距上次 Alive 超过阈值时 Check 报告一次“卡住”，之后的 Alive 报告“恢复”和卡了多久。
/// 看门狗自己两次 Check 间隔超过阈值（睡眠唤醒、整机卡住）时不算界面卡住，重新计时。
/// 时间一律用单调毫秒数，由调用方传入，方便测试。
/// </summary>
public sealed class HangDetector
{
    private readonly object _gate = new();
    private readonly long _thresholdMs;
    private long _lastAlive;
    private long _lastCheck;
    private bool _hung;

    public HangDetector(long thresholdMs, long nowMs)
    {
        _thresholdMs = thresholdMs;
        _lastAlive = nowMs;
        _lastCheck = nowMs;
    }

    public bool IsHung
    {
        get { lock (_gate) return _hung; }
    }

    /// <summary>界面线程处理了探测。原先处于卡住状态时返回这次卡了多少毫秒，否则返回 null。</summary>
    public long? Alive(long nowMs)
    {
        lock (_gate)
        {
            long? stalled = _hung ? nowMs - _lastAlive : null;
            _hung = false;
            _lastAlive = nowMs;
            return stalled;
        }
    }

    /// <summary>刚判定为卡住时返回已卡的毫秒数（每次卡住只返回一次），否则返回 null。</summary>
    public long? Check(long nowMs)
    {
        lock (_gate)
        {
            long sinceCheck = nowMs - _lastCheck;
            _lastCheck = nowMs;
            if (_hung) return null;
            if (sinceCheck >= _thresholdMs)
            {
                _lastAlive = nowMs;
                return null;
            }
            long stalled = nowMs - _lastAlive;
            if (stalled < _thresholdMs) return null;
            _hung = true;
            return stalled;
        }
    }
}
