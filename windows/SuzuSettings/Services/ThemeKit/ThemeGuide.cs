using System.Text.Json.Nodes;
using SuzuSettings.Models;

namespace SuzuSettings.Services.ThemeKit;

/// <summary>给 AI 看的说明。直接取渲染核心、共享编辑核心和 Mac 的同一份文件，不另写一份，见 SuzuSettings.csproj 的 Guide。</summary>
public static class ThemeGuide
{
    public static string Text(string topic, string? filter = null) => topic switch
    {
        _ when filter != null && topic != "settings" => throw new ThemeFailure("filter 仅用于 settings"),
        "features" => Load("theme-features"),
        "format" => "# 场景文件\n\n" + Section(Load("theme-format"), "长度单位为 dp", "## 安装位置"),
        "edit" => Section(Load("theme-edit"), "### 操作", null),
        _ => Settings(filter ?? ""),
    };

    private static string Settings(string filter)
    {
        var parameters = ThemeWorkshop.Parameters.Where(p => p.Name.Contains(filter, StringComparison.OrdinalIgnoreCase)).ToList();
        if (parameters.Count == 0) return "没有匹配的参数。省略 filter 可查看完整列表。";
        return "使用 set 调整外观参数，值为 null 时恢复默认设置。文字颜色也可在场景的 text 中指定，材质写在 materials 中。标有跟随关系的参数可单独覆盖。\n\n" +
               string.Join("\n", parameters.Select(p => $"{p.Name}：{ThemeWorkshop.Range(p)}，默认 {Show(p.Default)}{Follows(p)}"));
    }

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
        if (p.Name == "highlightHeight")
            return "。设为 0 时跟随候选行高，自定义高度为 8 至 60。选中底板可见且高度超过 itemHeight 时，所有候选行的最小高度都会随之增加，拼音行高度不变。";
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
