using System.IO;

namespace SuzuSettings.Services;

/// <summary>
/// 语法模型开关，与 Mac / 安卓一致：方案以 <c>suzu_grammar:/patch?</c> 引用用户目录下的 suzu_grammar.yaml，
/// 停用时写入这个补丁（清掉 grammar/language 等），启用时删掉它。
/// </summary>
public static class GrammarSwitch
{
    public const string PatchFileName = "suzu_grammar.yaml";

    private const string OffPatch =
        "patch:\n" +
        "  grammar/language: \"\"\n" +
        "  translator/contextual_suggestions: false\n" +
        "  model_badge_filter/badge: \"\"\n";

    /// <summary>
    /// 核心在没装语法模型时自动写的停用补丁的首行（input-core/src/settings/grammar.h）。它表示“未安装”而不是用户停用，
    /// 装上模型后核心会删掉它，所以这里按“已启用”算。
    /// </summary>
    public const string AutoMarker = "# suzu: auto (grammar model not installed)";

    /// <summary>用户在提示里选了保留：不再提示，显示开关。</summary>
    public const string KeepFileName = "suzu_grammar.keep";

    public static bool IsKept(string userDir) => File.Exists(Path.Combine(userDir, KeepFileName));

    public static void Keep(string userDir) => File.WriteAllText(Path.Combine(userDir, KeepFileName), "");

    /// <summary>模型已删除：把补丁改成“未安装”，与核心自动写的一致。</summary>
    public static void MarkRemoved(string userDir)
    {
        File.WriteAllText(Path.Combine(userDir, PatchFileName), AutoMarker + "\n" + OffPatch);
        File.Delete(Path.Combine(userDir, KeepFileName));
    }

    public static bool IsEnabled(string userDir)
    {
        if (string.IsNullOrWhiteSpace(userDir)) return true;
        string patch = Path.Combine(userDir, PatchFileName);
        if (!File.Exists(patch)) return true;
        try
        {
            using var reader = new StreamReader(patch);
            return reader.ReadLine()?.TrimEnd('\r') == AutoMarker;
        }
        catch (IOException)
        {
            return false;
        }
    }

    public static void SetEnabled(string userDir, bool enabled)
    {
        string patch = Path.Combine(userDir, PatchFileName);
        if (enabled)
        {
            if (File.Exists(patch)) File.Delete(patch);
        }
        else
        {
            Directory.CreateDirectory(userDir);
            File.WriteAllText(patch, OffPatch);
        }
    }
}
