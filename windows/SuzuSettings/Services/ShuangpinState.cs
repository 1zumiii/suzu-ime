namespace SuzuSettings.Services;

/// <summary>输入方式：三选一。</summary>
public enum InputMode { FullPinyin, Shuangpin, Code }

/// <summary>
/// 双拼方案（Mac ShuangpinRow 的非界面部分）。设置值是一个字段 suzu_shuangpin/scheme：0 全拼，1 起为各双拼方案，
/// 顺序同核心 shuangpin_schemes.h 的 kSchemes。当前生效的方案由服务端在 status.get 里给出（active_shuangpin）。
/// </summary>
public static class ShuangpinState
{
    public const string SchemePath = "suzu_shuangpin/scheme";
    /// <summary>形码方案（五笔等），空为不用。选了它就不看双拼方案，双拼方案只管其中的临时拼音怎么打。</summary>
    public const string CodeSchemePath = "suzu_table/scheme";
    /// <summary>形码的各项设置都以它开头。</summary>
    public const string CodePrefix = "suzu_table/";

    /// <summary>
    /// 两级下拉框的取值换算：第一级选全拼（0）或双拼（1），选双拼时恢复上次用过的方案 lastScheme（无效时用小鹤，即 1）。
    /// </summary>
    public static int SchemeForMode(bool shuangpin, int lastScheme, int optionCount) =>
        !shuangpin ? 0 : lastScheme >= 1 && lastScheme < optionCount ? lastScheme : 1;
}

/// <summary>
/// 上次用过的双拼方案，从双拼切回全拼再切回来时恢复。记在 %LOCALAPPDATA%\Suzu\state\settings_shuangpin.txt（Mac 记在
/// UserDefaults 的 suzu.lastShuangpinScheme）。只属于本机，不随设置同步。
/// </summary>
public sealed class ShuangpinMemory
{
    private readonly string _path;

    public ShuangpinMemory(string? stateDir = null)
    {
        stateDir ??= Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Suzu", "state");
        _path = Path.Combine(stateDir, "settings_shuangpin.txt");
    }

    public int LastScheme
    {
        get
        {
            try
            {
                return File.Exists(_path) && int.TryParse(File.ReadAllText(_path).Trim(), out int v) && v >= 1 ? v : 1;
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
                return 1;
            }
        }
        set
        {
            if (value < 1) return;
            try
            {
                Directory.CreateDirectory(Path.GetDirectoryName(_path)!);
                File.WriteAllText(_path, value.ToString(System.Globalization.CultureInfo.InvariantCulture));
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
                Models.ErrorLog.Write(nameof(ShuangpinMemory), ex);
            }
        }
    }
}
