using System.Globalization;
using System.Text.Json;
using System.Text.Json.Nodes;
using SuzuSettings.Services;

namespace SuzuSettings.Models;

public enum AppearanceKind { Number, Bool, Color, Choice, Text, File, Anchor, SceneTheme }

/// <summary>字段属于哪一组：行为项不随个性装饰开关变化；other_* 是旧版留下的另一套基础样式，不再使用。</summary>
public enum AppearanceGroup { Behavior, Basic, Decoration, Piece }

/// <summary>外观文件的一个键。</summary>
public sealed record AppearanceKey(string Key, AppearanceKind Kind, AppearanceGroup Group, object Default);

/// <summary>suzu_appearance.json 的全部字段（平铺，只有一层）。键表、范围和默认值都来自共享外观配置，这里不再登记。</summary>
public static class AppearanceSchema
{
    private static readonly JsonObject Table = AppearanceCore.Call("schema", new());

    /// <summary>分块边框的八个位置：Windows 键名与外观包键名。</summary>
    public static readonly IReadOnlyList<(string Key, string Mac)> Pieces =
        Table["pieces"]!.AsArray().Select(p => (p![0]!.GetValue<string>(), p[1]!.GetValue<string>())).ToList();

    public static readonly IReadOnlyList<AppearanceKey> Keys = Table["keys"]!.AsArray().Select(k => new AppearanceKey(
        k!["key"]!.GetValue<string>(),
        k["kind"]!.GetValue<string>() switch
        {
            "number" or "integer" => AppearanceKind.Number,
            "anchor" => AppearanceKind.Anchor,
            "bool" => AppearanceKind.Bool,
            "color" or "optional_color" => AppearanceKind.Color,
            "choice" => AppearanceKind.Choice,
            "file" => AppearanceKind.File,
            "scene" => AppearanceKind.SceneTheme,
            _ => AppearanceKind.Text,
        },
        k["group"]!.GetValue<string>() switch
        {
            "behavior" => AppearanceGroup.Behavior,
            "basic" => AppearanceGroup.Basic,
            "piece" => AppearanceGroup.Piece,
            _ => AppearanceGroup.Decoration,
        },
        AppearanceCore.FromNode(k["default"]!))).ToList();

    private static readonly Dictionary<string, AppearanceKey> ByKey = Keys.ToDictionary(k => k.Key);

    public static AppearanceKey? Find(string key) => ByKey.GetValueOrDefault(key);

    /// <summary>文字填充用的图片，每种文字、每个状态一张。</summary>
    public static readonly IReadOnlyList<string> FillImages = Keys.Where(k => k.Kind == AppearanceKind.File && k.Key.EndsWith("_fill_image", StringComparison.Ordinal)).Select(k => k.Key).ToList();

    public static IEnumerable<AppearanceKey> BasicKeys => Keys.Where(k => k.Group == AppearanceGroup.Basic);

    /// <summary>把值收进字段范围；类型不对或取值无效时返回默认值。</summary>
    public static object Coerce(AppearanceKey k, object? value) =>
        AppearanceCore.FromNode(AppearanceCore.Call("coerce", new() { ["key"] = k.Key, ["value"] = AppearanceCore.ToNode(value) })["value"]!);

    /// <summary>JSON 值转成字段值：数是 double，开关是 bool，其余是字符串。超范围数字（如 1e400）按无效值丢弃（C1）。</summary>
    public static object? FromJson(JsonElement v) => v.ValueKind switch
    {
        JsonValueKind.Number => v.TryGetDouble(out double d) && double.IsFinite(d) ? d : null,
        JsonValueKind.True => true,
        JsonValueKind.False => false,
        JsonValueKind.String => v.GetString(),
        _ => null,
    };

    /// <summary>skins 目录下的文件名：只收字母、数字和 . _ -，不以点开头，不含 ..。</summary>
    public static bool IsValidFileName(string name) =>
        name.Length == 0 ||
        (name.Length <= 180 && name[0] != '.' && !name.Contains("..") &&
         name.All(c => c is (>= 'a' and <= 'z') or (>= 'A' and <= 'Z') or (>= '0' and <= '9') or '.' or '_' or '-'));

    public static bool IsValidFontFamily(string s) =>
        System.Text.Encoding.UTF8.GetByteCount(s) <= 128 && s.All(c => c >= 0x20 && c != 0x7F && c != '"' && c != '\\');

    /// <summary>写回 JSON 时的数值文本：整数不带小数，其余最多四位。</summary>
    public static string FormatNumber(double v) =>
        Math.Round(v, 4).ToString("0.####", CultureInfo.InvariantCulture);
}
