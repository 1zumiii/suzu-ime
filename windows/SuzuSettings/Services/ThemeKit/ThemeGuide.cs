using System.Text.Json.Nodes;
using SuzuSettings.Models;

namespace SuzuSettings.Services.ThemeKit;

/// <summary>给 AI 看的说明。直接取渲染核心、共享编辑核心和 Mac 的同一份文件，不另写一份，见 SuzuSettings.csproj 的 Guide。</summary>
public static class ThemeGuide
{
    public static string Text(string topic) => topic switch
    {
        "features" => Load("theme-features"),
        "format" => "# 场景文件\n\n" + Section(Load("theme-format"), "长度单位为 dp", "## 安装位置"),
        "edit" => Section(Load("theme-edit"), "### 操作", null),
        _ => "这些参数不在场景文件里，用 set 修改。颜色和材质写在场景里。默认不设的，不改时跟随其他参数。\n\n" +
             string.Join("\n", ThemeWorkshop.Parameters.Select(p => $"{p.Name}：{ThemeWorkshop.Range(p)}，默认 {Show(p.Default)}{Follows(p)}")),
    };

    /// <summary>和默认不一样的参数。</summary>
    public static string Current(AppearanceSettings s)
    {
        Dictionary<string, object> look = AppearanceFormat.ToFlat(s);
        List<string> changed = ThemeWorkshop.Parameters.Where(p => !Equals(look[p.Key], AppearanceCore.FromNode(p.Default)))
            .Select(p => $"{p.Name}：{Show(AppearanceCore.ToNode(look[p.Key])!)}").ToList();
        return changed.Count == 0 ? "都是默认值" : string.Join("\n", changed);
    }

    private static string Show(JsonNode v) => v.ToJsonString(ThemeWorkshop.Plain) is var text && text == "\"\"" ? "不设" : text;

    private static string Follows(ThemeWorkshop.Parameter p)
    {
        if (NodeTable.Find(p.Key) is not { Follow.Length: > 0 } node) return "";
        // 描边、投影、内发光、内阴影整组跟随，单独写这几项不起作用
        if (!node.IsColor && (node.Id.StartsWith("outline_") || node.Id.StartsWith("shadow_") || node.Id.StartsWith("inner_"))) return "，同组设了颜色才起作用";
        string from = ThemeWorkshop.Parameters.FirstOrDefault(o => o.Key == node.Follow)?.Name ?? node.Follow;
        return $"，不设时跟随 {from}" + (node.IsColor && node.Id != "color" ? "，none 为关闭" : "");
    }

    private static string Load(string name)
    {
        string path = Path.Combine(AppContext.BaseDirectory, "Guide", name + ".md");
        return File.Exists(path) ? File.ReadAllText(path).Replace("\r\n", "\n") : throw new ThemeFailure($"说明文件 {name}.md 不在应用里");
    }

    private static string Section(string text, string start, string? end)
    {
        int a = text.IndexOf(start, StringComparison.Ordinal);
        if (a < 0) return text;
        int b = end == null ? -1 : text.IndexOf(end, a, StringComparison.Ordinal);
        return b < 0 ? text[a..] : text[a..b];
    }
}
