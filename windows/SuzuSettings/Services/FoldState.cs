using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>
/// 设置页折叠分组的展开状态（照 Mac FoldSection 的 settings.fold.&lt;id&gt;）。
/// 记在 %LOCALAPPDATA%\Suzu\state\settings_fold.txt，每行“键=1”或“键=0”；没记过的分组用调用方给的默认值。
/// 设置程序不打包运行，用不了 ApplicationData，所以写文件。
/// </summary>
public sealed class FoldState
{
    private static FoldState? s_shared;

    /// <summary>设置程序共用的一份。</summary>
    public static FoldState Shared => s_shared ??= new FoldState();

    private readonly string _path;
    private readonly Dictionary<string, bool> _values = new(StringComparer.Ordinal);

    public FoldState(string? stateDir = null)
    {
        stateDir ??= Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Suzu", "state");
        _path = Path.Combine(stateDir, "settings_fold.txt");
        try
        {
            if (!File.Exists(_path)) return;
            foreach (string line in File.ReadAllLines(_path))
            {
                int eq = line.LastIndexOf('=');
                if (eq <= 0) continue;
                string v = line[(eq + 1)..].Trim();
                if (v is "0" or "1") _values[line[..eq].Trim()] = v == "1";
            }
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
        }
    }

    public bool Get(string key, bool fallback) => _values.TryGetValue(key, out bool v) ? v : fallback;

    public void Set(string key, bool expanded)
    {
        if (key.Length == 0 || key.Contains('=') || key.Contains('\n')) return;
        if (_values.TryGetValue(key, out bool old) && old == expanded) return;
        _values[key] = expanded;
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(_path)!);
            File.WriteAllLines(_path, _values.OrderBy(kv => kv.Key, StringComparer.Ordinal)
                .Select(kv => kv.Key + "=" + (kv.Value ? "1" : "0")));
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            ErrorLog.Write(nameof(FoldState), ex);
        }
    }
}
