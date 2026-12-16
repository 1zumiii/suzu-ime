using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>
/// 设置程序自身的浅色/深色外观，照 Mac 左下角的切换按钮：没选过时跟随系统，点一次切到与当前相反的外观并记住。
/// 记在 %LOCALAPPDATA%\Suzu\state\settings_theme.txt，内容为 light 或 dark；与候选栏外观无关。
/// </summary>
public sealed class SettingsThemeState
{
    public const string Light = "light";
    public const string Dark = "dark";

    private readonly string _path;

    public SettingsThemeState(string? stateDir = null)
    {
        stateDir ??= Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Suzu", "state");
        _path = Path.Combine(stateDir, "settings_theme.txt");
    }

    /// <summary>记住的外观（light 或 dark）；没选过或读不了时为 null，表示跟随系统。</summary>
    public string? Load()
    {
        try
        {
            if (!File.Exists(_path)) return null;
            string v = File.ReadAllText(_path).Trim();
            return v is Light or Dark ? v : null;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            return null;
        }
    }

    public void Save(string mode)
    {
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(_path)!);
            File.WriteAllText(_path, mode == Dark ? Dark : Light);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            ErrorLog.Write(nameof(SettingsThemeState), ex);
        }
    }

    /// <summary>当前实际显示为深色时切到浅色，否则切到深色。</summary>
    public static string Toggle(bool effectiveDark) => effectiveDark ? Light : Dark;
}

/// <summary>
/// 照 Mac（SettingsRootView 的 syzygyDarkAutoMigrated / lastKnownSyzygyState）：进入 Syzygy 模式时自动切到深色，
/// 退出时切回浅色；只在模式真正变化时切一次，之后用户手动切外观不受影响。
/// 老用户升级后第一次打开时已经处于 Syzygy 模式，也补切一次深色。
/// 记在 %LOCALAPPDATA%\Suzu\state\settings_syzygy.txt，内容为“是否已自动切过深色 上次记下的模式（-1 未知、0、1）”。
/// </summary>
public sealed class SyzygyThemeState
{
    private readonly string _path;
    private bool _migrated;
    private int _last = -1;

    public SyzygyThemeState(string? stateDir = null)
    {
        stateDir ??= Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Suzu", "state");
        _path = Path.Combine(stateDir, "settings_syzygy.txt");
        try
        {
            if (File.Exists(_path))
            {
                string[] v = File.ReadAllText(_path).Split(' ', StringSplitOptions.RemoveEmptyEntries);
                _migrated = v.Length > 0 && v[0] == "1";
                if (v.Length > 1 && int.TryParse(v[1], out int last) && last is -1 or 0 or 1) _last = last;
            }
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
        }
    }

    /// <summary>窗口打开后第一次知道当前模式。返回要切到的外观，不用切时为 null。</summary>
    public string? OnInitial(bool syzygy)
    {
        string? mode = null;
        if (syzygy)
        {
            if (!_migrated || _last == 0)
            {
                _migrated = true;
                _last = 1;
                mode = SettingsThemeState.Dark;
            }
        }
        else if (_last == 1)
        {
            _last = 0;
            mode = SettingsThemeState.Light;
        }
        else if (_last == -1)
        {
            _last = 0;
        }
        Save();
        return mode;
    }

    /// <summary>使用中模式变了。与上次记下的相同（只是加载出了真实状态）时不切。</summary>
    public string? OnChanged(bool syzygy)
    {
        int target = syzygy ? 1 : 0;
        if (_last == target) return null;
        _last = target;
        if (syzygy) _migrated = true;
        Save();
        return syzygy ? SettingsThemeState.Dark : SettingsThemeState.Light;
    }

    private void Save()
    {
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(_path)!);
            File.WriteAllText(_path, (_migrated ? "1" : "0") + " " + _last);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            ErrorLog.Write(nameof(SyzygyThemeState), ex);
        }
    }
}
