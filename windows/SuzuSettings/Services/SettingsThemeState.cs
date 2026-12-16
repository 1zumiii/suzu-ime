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
