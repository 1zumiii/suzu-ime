using System.Text.Json;
using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>一个场景主题。Id 是不含扩展名的文件名，写进 suzu_appearance.json 的 scene_theme。</summary>
public sealed record SceneThemeInfo(string Id, string Name)
{
    /// <summary>主题自己的颜色；主题没有指定的为 null。</summary>
    public SceneColors Colors { get; init; } = new(null, null, null, null, null, null, null);

    /// <summary>颜色跟随用户的配色。</summary>
    public bool FollowsUserColors { get; init; }

    /// <summary>主题里有会动的内容，动画速度才有意义。</summary>
    public bool HasMotion { get; init; }
}

public sealed record SceneColors(string? Panel, string? Highlight, string? Text, string? HighlightText, string? Label, string? Comment, string? Badge);

/// <summary>
/// 列出可用的场景主题：用户目录 scenes\ 和安装目录 share\scenes\ 里的 .json，同名时用户目录优先
/// （与候选窗 scene_library.cpp 的查找顺序相同）。新增主题只需放入文件，这里不登记主题名。
/// </summary>
public static class SceneThemes
{
    private const long MaxBytes = 256 * 1024;

    private static string[] Dirs(string? userDir) => new[]
    {
        string.IsNullOrEmpty(userDir) ? "" : Path.Combine(userDir, "scenes"),
        Path.Combine(AppContext.BaseDirectory, "share", "scenes"),
        Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "..", "share", "scenes")),
    };

    public static IReadOnlyList<SceneThemeInfo> List(string? userDir) => List(Dirs(userDir));

    /// <summary>随 Suzu 安装的 3D 模型。</summary>
    public static IReadOnlyList<string> BundledModels() =>
        Dirs(null).Where(Directory.Exists).SelectMany(d => Directory.EnumerateFiles(d, "*.glb")).Select(f => Path.GetFileName(f)).Distinct().Order(StringComparer.Ordinal).ToList();

    /// <summary>主题文件的路径，查找顺序与 <see cref="List(string?)"/> 相同；没有或过大时返回 null。</summary>
    public static string? Find(string? userDir, string id) =>
        id.Length == 0 || !AppearanceSchema.IsValidFileName(id) ? null
            : Dirs(userDir).Where(d => d.Length > 0).Select(d => Path.Combine(d, id + ".json"))
                .FirstOrDefault(f => File.Exists(f) && new FileInfo(f).Length <= MaxBytes);

    /// <summary>这个场景用到了光线追踪。文件不在或读不了时为 false。</summary>
    public static bool IsTraced(string? userDir, string id)
    {
        try
        {
            return Find(userDir, id) is { } file && SceneDocument.Parse(id, File.ReadAllText(file))?.Traced == true;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            return false;
        }
    }

    /// <summary>主题引用的模型在哪里；没有时返回 null。</summary>
    public static string? FindAsset(string? userDir, string name) =>
        name.Length == 0 || !AppearanceSchema.IsValidFileName(name) ? null
            : Dirs(userDir).Where(d => d.Length > 0).Select(d => Path.Combine(d, name)).FirstOrDefault(File.Exists);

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
                    if (id.Length > 0 && AppearanceSchema.IsValidFileName(id)) found.TryAdd(id, ReadFile(file, id));
                }
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
            }
        }
        return found.Values.OrderBy(t => t.Name, StringComparer.CurrentCulture).ToList();
    }

    /// <summary>读显示名称和颜色。读不出来时仍按文件名列出，选中后预览会说明文件有误。</summary>
    private static SceneThemeInfo ReadFile(string file, string id)
    {
        try
        {
            if (new FileInfo(file).Length > MaxBytes) return new(id, id);
            return Read(File.ReadAllText(file), id);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            return new(id, id);
        }
    }

    /// <summary>由主题内容读出显示名称和颜色。</summary>
    public static SceneThemeInfo Read(string json, string id)
    {
        try
        {
            using JsonDocument doc = JsonDocument.Parse(json);
            JsonElement root = doc.RootElement;
            string? name = Text(root, "name");
            string? Label(string key) => AppearanceHex.Normalize(Text(Get(root, "text"), key));
            string? panel = Main(root, "panel") ?? Main(root, "item");
            bool user = Text(root, "colors") == "user";
            return new(id, string.IsNullOrWhiteSpace(name) ? id : name)
            {
                FollowsUserColors = user,
                Colors = user ? new(null, null, null, null, null, null, null) : new(panel, Main(root, "selected"), Label("text"), Label("selected"), Label("label"), Label("comment"), Label("badge")),
                HasMotion = Moves(root),
            };
        }
        catch (JsonException)
        {
            return new(id, id);
        }
    }

    private static JsonElement Get(JsonElement e, string key) =>
        e.ValueKind == JsonValueKind.Object && e.TryGetProperty(key, out JsonElement v) ? v : default;

    private static string? Text(JsonElement e, string key) =>
        Get(e, key) is { ValueKind: JsonValueKind.String } v ? v.GetString() : null;

    /// <summary>一个部位的主色，算法与 scene_theme.cpp 相同：自发光材质取发光的颜色，不透明度并入颜色。</summary>
    private static string? Main(JsonElement root, string slot)
    {
        if (Text(Get(Get(root, "slots"), slot), "material") is not { } name) return null;
        JsonElement material = Get(Get(root, "materials"), name);
        string? hex = AppearanceHex.Normalize(Text(Get(material, "emission"), "color") ?? Text(material, "base"));
        if (hex is not { Length: 7 }) return hex;
        double opacity = Get(material, "opacity") is { ValueKind: JsonValueKind.Number } o ? Math.Clamp(o.GetDouble(), 0, 1) : 1;
        return AppearanceHex.Normalize($"{hex}{(int)(opacity * 255 + 0.5):X2}");
    }

    /// <summary>转速不为 0。</summary>
    private static bool Turns(JsonElement e) => e.ValueKind switch
    {
        JsonValueKind.Number => e.GetDouble() != 0,
        JsonValueKind.Array => e.EnumerateArray().Any(Turns),
        _ => false,
    };

    private static bool Moves(JsonElement e) => e.ValueKind switch
    {
        JsonValueKind.Object => !(e.TryGetProperty("hidden", out JsonElement h) && h.ValueKind == JsonValueKind.True) &&
            e.EnumerateObject().Any(p => p.Name is "motion" or "pulse" or "route" or "states" || (p.Name is "spin" or "speed" or "fps" or "rate" && Turns(p.Value)) ||
                (p.Name == "on" && p.Value.ValueKind == JsonValueKind.Object) || (p.Name == "sweep" && Turns(Get(p.Value, "period"))) || Moves(p.Value)),
        JsonValueKind.Array => e.EnumerateArray().Any(Moves),
        _ => false,
    };
}
