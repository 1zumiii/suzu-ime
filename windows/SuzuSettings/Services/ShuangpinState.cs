namespace SuzuSettings.Services;

/// <summary>
/// 双拼方案（Mac ShuangpinRow 的非界面部分）。设置值是一个字段 suzu_shuangpin/scheme：0 全拼，1 起为各双拼方案，
/// 顺序同核心 shuangpin_schemes.h 的 kSchemes。拼写规则要重新部署才编译进方案，这里读已部署的方案判断要不要提示重新部署。
/// </summary>
public static class ShuangpinState
{
    public const string SchemePath = "suzu_shuangpin/scheme";

    /// <summary>已部署的方案文件（桌面端方案为 rime_ice）。</summary>
    public static string CompiledSchemaPath(string userDir) => Path.Combine(userDir, "build", "rime_ice.schema.yaml");

    /// <summary>读已部署方案里的 suzu_shuangpin/scheme。读不到文件时返回 null（不提示），没有这一项说明是全拼，返回 0。</summary>
    public static int? ReadCompiled(string userDir)
    {
        try
        {
            string path = CompiledSchemaPath(userDir);
            return File.Exists(path) ? ParseCompiled(File.ReadAllText(path)) : null;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            return null;
        }
    }

    /// <summary>从编译后的方案 YAML 里取 suzu_shuangpin 下的 scheme（顶层键、两格缩进，与 Mac 的读法相同）。</summary>
    public static int? ParseCompiled(string yaml)
    {
        string[] lines = yaml.Replace("\r\n", "\n").Split('\n');
        int start = Array.FindIndex(lines, l => l == "suzu_shuangpin:");
        if (start < 0) return 0;
        for (int i = start + 1; i < lines.Length; i++)
        {
            string line = lines[i];
            if (!line.StartsWith("  ", StringComparison.Ordinal)) break;
            string t = line.Trim();
            if (t.StartsWith("scheme:", StringComparison.Ordinal))
            {
                return int.TryParse(t["scheme:".Length..].Trim(), out int v) ? v : null;
            }
        }
        return 0;
    }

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
