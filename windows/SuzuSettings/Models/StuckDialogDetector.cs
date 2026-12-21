namespace SuzuSettings.Models;

/// <summary>
/// 判断开着的对话框是不是“挡住整个窗口却看不见”：WinUI 的对话框打开时有一层遮罩吃掉全部点击，
/// 对话框本身没画出来（尺寸为 0、不可见），或者 AppDialog 已认为它关了，窗口就整个点不动，也不会发白。
/// 连续 Threshold 次检查都异常才判定，避开打开动画那一瞬间的 0 尺寸。
/// </summary>
public sealed class StuckDialogDetector
{
    public const int DefaultThreshold = 2;

    private readonly int _threshold;
    private readonly Dictionary<object, int> _strikes = new(ReferenceEqualityComparer.Instance);

    public StuckDialogDetector(int threshold = DefaultThreshold) => _threshold = threshold;

    /// <summary>
    /// 一轮检查：传入本轮所有开着的对话框，返回该强制关掉的那些及原因。没出现在本轮的对话框清掉计数。
    /// </summary>
    public IReadOnlyList<(object Dialog, string Reason)> Observe(
        IEnumerable<(object Dialog, bool Tracked, bool Visible)> open)
    {
        var seen = new HashSet<object>(ReferenceEqualityComparer.Instance);
        var stuck = new List<(object, string)>();
        foreach (var (dialog, tracked, visible) in open)
        {
            seen.Add(dialog);
            string? reason = !tracked ? "已不在对话框队列里" : !visible ? "没有画出来" : null;
            if (reason == null)
            {
                _strikes.Remove(dialog);
                continue;
            }
            int n = _strikes.TryGetValue(dialog, out int prev) ? prev + 1 : 1;
            _strikes[dialog] = n;
            if (n >= _threshold)
            {
                stuck.Add((dialog, reason));
                _strikes.Remove(dialog);
            }
        }
        foreach (object gone in _strikes.Keys.Where(k => !seen.Contains(k)).ToList()) _strikes.Remove(gone);
        return stuck;
    }
}
