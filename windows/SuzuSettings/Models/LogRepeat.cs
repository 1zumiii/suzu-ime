using System.Text.RegularExpressions;

namespace SuzuSettings.Models;

/// <summary>
/// 同一件事反复发生时少记几行：第一次照记，之后十分钟内相同的只计数，下次再记时带上次数。
/// 服务没在运行时设置程序每秒都会查一次状态，不这样做日志会被同一行刷满。
/// </summary>
internal sealed class LogRepeat
{
    private const long WindowMs = 10 * 60 * 1000;
    private readonly Dictionary<string, (long At, int Skipped)> _seen = new();

    /// <summary>这次要不要记；要记时 suffix 是期间略过的次数。只有耗时不同的算同一件事。</summary>
    public bool Allow(string text, long nowMs, out string suffix)
    {
        string key = Regex.Replace(text, "[0-9]+ ms", "");
        suffix = "";
        if (_seen.TryGetValue(key, out var last) && nowMs - last.At < WindowMs)
        {
            _seen[key] = (last.At, last.Skipped + 1);
            return false;
        }
        if (last.Skipped > 0) suffix = $"（上次记录后又有 {last.Skipped} 次相同）";
        if (_seen.Count > 500) _seen.Clear();
        _seen[key] = (nowMs, 0);
        return true;
    }
}
