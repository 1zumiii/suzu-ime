using System.IO;

namespace SuzuSettings.Services;

/// <summary>
/// 语法模型开关，与 Mac / 安卓一致：方案以 <c>suzu_grammar:/patch?</c> 引用用户目录下的 suzu_grammar.yaml，
/// 停用时写入这个补丁（清掉 grammar/language 等），启用时删掉它。改完需要重新部署。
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
    /// 装上模型后核心部署时会删掉它，所以这里按“已启用”算。
    /// </summary>
    public const string AutoMarker = "# suzu: auto (grammar model not installed)";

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
