using System.Text.Json;
using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>一个场景主题。Id 是不含扩展名的文件名，写进 suzu_appearance.json 的 scene_theme。</summary>
public sealed record SceneThemeInfo(string Id, string Name);

/// <summary>
/// 列出可用的场景主题：用户目录 scenes\ 和安装目录 share\scenes\ 里的 .json，同名时用户目录优先
/// （与候选窗 scene_library.cpp 的查找顺序相同）。新增主题只需放入文件，这里不登记主题名。
/// </summary>
public static class SceneThemes
{
    private const long MaxBytes = 256 * 1024;

    public static IReadOnlyList<SceneThemeInfo> List(string? userDir) => List(new[]
    {
        string.IsNullOrEmpty(userDir) ? "" : Path.Combine(userDir, "scenes"),
        Path.Combine(AppContext.BaseDirectory, "share", "scenes"),
        Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "..", "share", "scenes")),
    });

    public static IReadOnlyList<SceneThemeInfo> List(IEnumerable<string> dirs)
    {
        var found = new Dictionary<string, SceneThemeInfo>(StringComparer.OrdinalIgnoreCase);
        foreach (string dir in dirs)
        {
            if (dir.Length == 0 || !Directory.Exists(dir)) continue;
            try
            {
                foreach (string file in Directory.EnumerateFiles(dir, "*.json"))
                {
                    string id = Path.GetFileNameWithoutExtension(file);
                    if (id.Length > 0 && AppearanceSchema.IsValidFileName(id)) found.TryAdd(id, new(id, ReadName(file) ?? id));
                }
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
            }
        }
        return found.Values.OrderBy(t => t.Name, StringComparer.CurrentCulture).ToList();
    }

    /// <summary>主题的显示名称。读不出来时返回 null，仍按文件名列出，选中后预览会说明文件有误。</summary>
    private static string? ReadName(string file)
    {
        try
        {
            if (new FileInfo(file).Length > MaxBytes) return null;
            using JsonDocument doc = JsonDocument.Parse(File.ReadAllBytes(file));
            return doc.RootElement.ValueKind == JsonValueKind.Object &&
                   doc.RootElement.TryGetProperty("name", out JsonElement name) &&
                   name.ValueKind == JsonValueKind.String && !string.IsNullOrWhiteSpace(name.GetString())
                ? name.GetString()
                : null;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or JsonException)
        {
            return null;
        }
    }
}
