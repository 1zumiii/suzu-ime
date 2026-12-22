using System.Text.Json;
using System.Text.Json.Nodes;
using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>
/// 外观的平铺键值表与 <see cref="AppearanceSettings"/> 互转，以及两套基础样式的互换、Mac 外观包字段的转换。
/// 键名与取值范围见 <see cref="AppearanceSchema"/>。
/// </summary>
public static class AppearanceFormat
{
    /// <summary><see cref="AppearanceSettings"/> 里单独列出的键，其余都放进 Extras。</summary>
    private static readonly HashSet<string> TypedKeys = new()
    {
        "layout", "page_size", "show_comment", "theme", "font_family", "font_size", "label_font_size",
        "bold_highlight", "color_panel_bg", "color_highlight_bg", "color_text", "color_highlight_text",
        "color_label", "color_comment", "corner_radius", "item_height", "item_padding_x", "item_spacing",
        "panel_padding_x", "panel_padding_y", "show_pagination",
    };

    /// <summary>完整的键值表：每个键都有值；另一套样式存过时带上 other_*。</summary>
    public static Dictionary<string, object> ToFlat(AppearanceSettings s)
    {
        var flat = new Dictionary<string, object>
        {
            ["layout"] = s.Layout,
            ["page_size"] = (double)s.PageSize,
            ["show_comment"] = s.ShowComment,
            ["theme"] = s.Theme,
            ["font_family"] = s.FontFamily,
            ["font_size"] = (double)s.FontSize,
            ["label_font_size"] = (double)s.LabelFontSize,
            ["bold_highlight"] = s.BoldHighlight,
            ["color_panel_bg"] = s.Colors.PanelBackground,
            ["color_highlight_bg"] = s.Colors.HighlightBackground,
            ["color_text"] = s.Colors.Text,
            ["color_highlight_text"] = s.Colors.HighlightText,
            ["color_label"] = s.Colors.Label,
            ["color_comment"] = s.Colors.Comment,
            ["corner_radius"] = (double)s.CornerRadius,
            ["item_height"] = (double)s.ItemHeight,
            ["item_padding_x"] = (double)s.ItemPaddingX,
            ["item_spacing"] = (double)s.ItemSpacing,
            ["panel_padding_x"] = (double)s.PanelPaddingX,
            ["panel_padding_y"] = (double)s.PanelPaddingY,
            ["show_pagination"] = s.ShowPagination,
        };
        foreach (AppearanceKey k in AppearanceSchema.Keys)
        {
            if (!TypedKeys.Contains(k.Key)) flat[k.Key] = s.Extras.Get(k.Key);
        }
        bool saved = s.Extras.Flag("other_style_saved");
        flat["other_style_saved"] = saved;
        if (saved)
        {
            foreach (AppearanceKey k in AppearanceSchema.BasicKeys) flat["other_" + k.Key] = s.Extras.Get("other_" + k.Key);
        }
        return flat;
    }

    /// <summary>从键值表建外观：缺的键取默认值，越界收进范围。旧文件没有装饰开关时，按有没有装饰图片推断。</summary>
    public static AppearanceSettings FromFlat(IReadOnlyDictionary<string, object?> raw)
    {
        // 旧键 experimental_shader 的取值就是同名的场景主题，新键没有值时沿用
        object? Raw(string prefix, AppearanceKey k)
        {
            object? v = raw.GetValueOrDefault(prefix + k.Key);
            return k.Kind == AppearanceKind.SceneTheme && v is not string { Length: > 0 }
                ? raw.GetValueOrDefault(prefix + "experimental_shader")
                : v;
        }
        object Get(AppearanceKey k) => AppearanceSchema.Coerce(k, Raw("", k));
        var values = new Dictionary<string, object>();
        foreach (AppearanceKey k in AppearanceSchema.Keys) values[k.Key] = Get(k);

        if (!raw.ContainsKey("decorations_enabled"))
        {
            values["decorations_enabled"] = HasDecorationImage(values);
        }
        // 分块边框的缩放：像素画取 1～8 的整数倍，其余 0.25～2（与 Mac 一致）
        foreach (var (piece, _) in AppearanceSchema.Pieces)
        {
            string p = "frame_part_" + piece + "_";
            double scale = (double)values[p + "scale"];
            values[p + "scale"] = values[p + "pixelated"] is true
                ? Math.Clamp(Math.Round(scale), 1, 8)
                : Math.Clamp(scale, 0.25, 2);
        }

        var extras = new List<KeyValuePair<string, object>>();
        foreach (var (k, v) in values)
        {
            if (!TypedKeys.Contains(k)) extras.Add(new(k, v));
        }
        if (raw.GetValueOrDefault("other_style_saved") is true)
        {
            extras.Add(new("other_style_saved", true));
            foreach (AppearanceKey k in AppearanceSchema.BasicKeys)
            {
                extras.Add(new("other_" + k.Key, AppearanceSchema.Coerce(k, Raw("other_", k))));
            }
        }

        int Int(string key) => (int)Math.Round((double)values[key]);
        return new AppearanceSettings(
            Layout: (string)values["layout"],
            FontSize: (double)values["font_size"],
            PageSize: Int("page_size"),
            ShowComment: (bool)values["show_comment"],
            Theme: (string)values["theme"])
        {
            FontFamily = (string)values["font_family"],
            LabelFontSize = (double)values["label_font_size"],
            BoldHighlight = (bool)values["bold_highlight"],
            Colors = new AppearanceColors(
                (string)values["color_panel_bg"],
                (string)values["color_highlight_bg"],
                (string)values["color_text"],
                (string)values["color_highlight_text"],
                (string)values["color_label"],
                (string)values["color_comment"]),
            CornerRadius = Int("corner_radius"),
            ItemHeight = Int("item_height"),
            ItemPaddingX = Int("item_padding_x"),
            ItemSpacing = Int("item_spacing"),
            PanelPaddingX = Int("panel_padding_x"),
            PanelPaddingY = Int("panel_padding_y"),
            ShowPagination = (bool)values["show_pagination"],
            Extras = AppearanceExtras.From(extras),
        };
    }

    private static bool HasDecorationImage(IReadOnlyDictionary<string, object> values) =>
        values["background_image"] is string { Length: > 0 } ||
        values["widget_image"] is string { Length: > 0 } ||
        (values["frame_mode"] as string == "pieces"
            ? AppearanceSchema.Pieces.Any(p => values["frame_piece_" + p.Key] is string { Length: > 0 })
            : values["frame_image"] is string { Length: > 0 });

    public static AppearanceSettings Parse(JsonElement root)
    {
        var raw = new Dictionary<string, object?>();
        if (root.ValueKind == JsonValueKind.Object)
        {
            foreach (JsonProperty p in root.EnumerateObject()) raw[p.Name] = AppearanceSchema.FromJson(p.Value);
        }
        return FromFlat(raw);
    }

    /// <summary>保存载荷：全部键都发；数值整数不带小数。</summary>
    public static string Serialize(AppearanceSettings s)
    {
        var obj = new JsonObject();
        foreach (var (k, v) in ToFlat(s))
        {
            obj[k] = v switch
            {
                double d => JsonValue.Create(double.Parse(AppearanceSchema.FormatNumber(d), System.Globalization.CultureInfo.InvariantCulture)),
                bool b => JsonValue.Create(b),
                _ => JsonValue.Create((string)v),
            };
        }
        return obj.ToJsonString(new JsonSerializerOptions { Encoder = System.Text.Encodings.Web.JavaScriptEncoder.UnsafeRelaxedJsonEscaping });
    }

    /// <summary>画廊卡片用的预览载荷：单行、三个候选，不带拼音行和翻页箭头。没有启用场景主题时返回 null。</summary>
    public static string? SceneCardJson(AppearanceSettings s)
    {
        if (s.Extras.Text("scene_theme").Length == 0) return null;
        Dictionary<string, object> flat = ToFlat(s);
        flat["layout"] = "horizontal";
        flat["show_preedit"] = false;
        flat["show_pagination"] = false;
        return JsonSerializer.Serialize(flat);
    }

    // ---------------------------------------------------------------- 两套基础样式

    /// <summary>
    /// 开关个性装饰，同时换成这种状态下的那套基础样式（与 Mac 的 setDecorations 相同）。
    /// 另一套还没存过时：开启沿用当前样式，关闭换回 Suzu 默认。
    /// </summary>
    public static AppearanceSettings SetDecorations(AppearanceSettings s, bool on)
    {
        Dictionary<string, object> flat = ToFlat(s);
        if ((bool)flat["decorations_enabled"] == on) return s;
        var current = AppearanceSchema.BasicKeys.ToDictionary(k => k.Key, k => flat[k.Key]);
        bool saved = (bool)flat["other_style_saved"];
        foreach (AppearanceKey k in AppearanceSchema.BasicKeys)
        {
            flat[k.Key] = saved ? flat["other_" + k.Key] : (on ? current[k.Key] : k.Default);
            flat["other_" + k.Key] = current[k.Key];
        }
        flat["other_style_saved"] = true;
        flat["decorations_enabled"] = on;
        return FromFlat(flat!);
    }

    /// <summary>导入外观包后保留本机另一种开关状态的基础样式；包里不带这一套。</summary>
    public static AppearanceSettings AdoptOtherStyle(AppearanceSettings imported, AppearanceSettings current)
    {
        Dictionary<string, object> next = ToFlat(imported);
        Dictionary<string, object> cur = ToFlat(current);
        bool same = Equals(next["decorations_enabled"], cur["decorations_enabled"]);
        foreach (string k in next.Keys.Where(k => k.StartsWith("other_", StringComparison.Ordinal)).ToList()) next.Remove(k);
        if (same)
        {
            next["other_style_saved"] = cur["other_style_saved"];
            if ((bool)cur["other_style_saved"])
            {
                foreach (AppearanceKey k in AppearanceSchema.BasicKeys) next["other_" + k.Key] = cur["other_" + k.Key];
            }
        }
        else
        {
            next["other_style_saved"] = true;
            foreach (AppearanceKey k in AppearanceSchema.BasicKeys) next["other_" + k.Key] = cur[k.Key];
        }
        return FromFlat(next!);
    }

    /// <summary>套用样式预设：只换基础样式里预设管的项，装饰和另一套样式不变。</summary>
    public static AppearanceSettings ApplyPreset(AppearanceSettings s, AppearancePreset p) => s with
    {
        Theme = p.Theme,
        Colors = p.Colors,
        CornerRadius = p.CornerRadius,
        ItemHeight = p.ItemHeight,
        ItemPaddingX = p.ItemPaddingX,
        ItemSpacing = p.ItemSpacing,
        PanelPaddingX = p.PanelPaddingX,
        PanelPaddingY = p.PanelPaddingY,
        ShowPagination = p.ShowPagination,
        BoldHighlight = p.BoldHighlight,
        // 预设只管“加不加粗”：高亮字重回到跟随，按预设的开关显示。场景会盖住预设的配色，一并取消
        Extras = s.Extras.With("highlight_font_weight", 0.0).With("scene_theme", "").With("scene_custom_colors", false)
            .With("color_pager", ""),
    };

    // ---------------------------------------------------------------- Mac 外观包

    /// <summary>
    /// Mac 的 appearance.json（驼峰键，分块边框是嵌套对象）转成平铺键值表。Mac 没有配色方案，theme 一律为 custom。
    /// 行为项（排列方向、每页候选数、注释）不在包里，由调用方沿用本机的值。
    /// </summary>
    public static Dictionary<string, object?> FromMac(JsonElement mac)
    {
        var flat = new Dictionary<string, object?>();
        foreach (AppearanceKey k in AppearanceSchema.Keys)
        {
            if (k.MacKey != null && mac.TryGetProperty(k.MacKey, out JsonElement v)) flat[k.Key] = AppearanceSchema.FromJson(v);
        }
        if (mac.TryGetProperty("experimentalShader", out JsonElement legacy)) flat["experimental_shader"] = AppearanceSchema.FromJson(legacy);
        flat["theme"] = "custom";
        foreach (var (piece, macPiece) in AppearanceSchema.Pieces)
        {
            if (mac.TryGetProperty("framePieces", out JsonElement pieces) && pieces.ValueKind == JsonValueKind.Object &&
                pieces.TryGetProperty(macPiece, out JsonElement name))
            {
                flat["frame_piece_" + piece] = AppearanceSchema.FromJson(name);
            }
            if (mac.TryGetProperty("framePieceSources", out JsonElement sources) && sources.ValueKind == JsonValueKind.Object &&
                sources.TryGetProperty(macPiece, out JsonElement source))
            {
                flat["frame_piece_" + piece + "_source"] = AppearanceSchema.FromJson(source);
            }
            if (mac.TryGetProperty("frameParts", out JsonElement parts) && parts.ValueKind == JsonValueKind.Object &&
                parts.TryGetProperty(macPiece, out JsonElement part) && part.ValueKind == JsonValueKind.Object)
            {
                string p = "frame_part_" + piece + "_";
                foreach (var (macField, field) in PartFields)
                {
                    if (part.TryGetProperty(macField, out JsonElement pv)) flat[p + field] = AppearanceSchema.FromJson(pv);
                }
            }
        }
        return flat;
    }

    /// <summary>翻页箭头的四项设置，取默认值时跟随序号。</summary>
    public static readonly IReadOnlyList<string> PagerKeys = new[] { "color_pager", "pager_font_size", "pager_font_weight", "pager_spacing" };

    private static readonly (string Mac, string Win)[] PartFields =
    {
        ("scale", "scale"), ("x", "x"), ("y", "y"), ("edge", "edge"), ("pixelated", "pixelated"),
        ("removeBackground", "remove_background"), ("restorePixels", "restore_pixels"),
    };

    /// <summary>
    /// 转成 Mac 的 appearance.json。colors 是当前实际显示的配色（跟随系统、浅色、深色时为内置配色），
    /// names 把本机文件名换成包里的文件名。不写行为项、配色方案和另一套样式。
    /// </summary>
    public static JsonObject ToMac(AppearanceSettings s, AppearanceColors colors, IReadOnlyDictionary<string, string> names)
    {
        Dictionary<string, object> flat = ToFlat(s);
        flat["color_panel_bg"] = colors.PanelBackground;
        flat["color_highlight_bg"] = colors.HighlightBackground;
        flat["color_text"] = colors.Text;
        flat["color_highlight_text"] = colors.HighlightText;
        flat["color_label"] = colors.Label;
        flat["color_comment"] = colors.Comment;

        JsonNode? Node(object v) => v switch
        {
            double d => JsonValue.Create(d),
            bool b => JsonValue.Create(b),
            string str => JsonValue.Create(names.GetValueOrDefault(str, str)),
            _ => null,
        };

        var mac = new JsonObject();
        foreach (AppearanceKey k in AppearanceSchema.Keys)
        {
            if (k.MacKey == null) continue;
            object v = flat[k.Key];
            // Mac 没有“跟随序号”的取值，箭头没单独设过的项不写，由 Mac 取默认
            if (PagerKeys.Contains(k.Key) && Equals(v, k.Default)) continue;
            mac[k.MacKey] = k.Kind == AppearanceKind.File ? JsonValue.Create(Rename((string)v, names)) : Node(v);
        }
        var pieces = new JsonObject();
        var sources = new JsonObject();
        var parts = new JsonObject();
        foreach (var (piece, macPiece) in AppearanceSchema.Pieces)
        {
            string image = (string)flat["frame_piece_" + piece];
            if (image.Length == 0) continue;
            pieces[macPiece] = Rename(image, names);
            string source = (string)flat["frame_piece_" + piece + "_source"];
            if (source.Length > 0) sources[macPiece] = Rename(source, names);
            var part = new JsonObject();
            foreach (var (macField, field) in PartFields) part[macField] = Node(flat["frame_part_" + piece + "_" + field]);
            parts[macPiece] = part;
        }
        mac["framePieces"] = pieces;
        mac["framePieceSources"] = sources;
        mac["frameParts"] = parts;
        mac["suzuThemeVersion"] = 1;
        return mac;
    }

    private static string Rename(string name, IReadOnlyDictionary<string, string> names) =>
        name.Length == 0 ? "" : names.GetValueOrDefault(name, name);
}
