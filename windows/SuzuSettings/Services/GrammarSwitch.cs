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

    public static bool IsEnabled(string userDir) =>
        string.IsNullOrWhiteSpace(userDir) || !File.Exists(Path.Combine(userDir, PatchFileName));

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
