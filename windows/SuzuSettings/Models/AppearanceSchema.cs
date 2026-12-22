using System.Globalization;
using System.Text.Json;

namespace SuzuSettings.Models;

public enum AppearanceKind { Number, Bool, Color, Choice, Text, File, Anchor, SceneTheme }

/// <summary>字段属于哪一组：行为项不随个性装饰开关变化；基础样式开关装饰时与 other_* 互换。</summary>
public enum AppearanceGroup { Behavior, Basic, Decoration, Piece }

/// <summary>外观文件的一个键。键名、范围与服务端 appearance_store.cpp、候选框一致。</summary>
public sealed record AppearanceKey(
    string Key,
    AppearanceKind Kind,
    AppearanceGroup Group,
    object Default,
    double Min = 0,
    double Max = 0,
    string? MacKey = null,
    IReadOnlyList<string>? Options = null);

/// <summary>
/// suzu_appearance.json 的全部字段（平铺，服务端只认一层对象）。说明见 memdb-docs
/// ime/tasks/2026-12-18-windows-appearance-gallery-task.md 的附录。
/// </summary>
public static class AppearanceSchema
{
    /// <summary>分块边框的八个位置：Windows 键名与 Mac 键名。</summary>
    public static readonly IReadOnlyList<(string Key, string Mac)> Pieces = new[]
    {
        ("top_left", "topLeft"), ("top", "top"), ("top_right", "topRight"), ("left", "left"),
        ("right", "right"), ("bottom_left", "bottomLeft"), ("bottom", "bottom"), ("bottom_right", "bottomRight"),
    };

    private static AppearanceKey Num(string key, AppearanceGroup g, double def, double min, double max, string? mac = null) =>
        new(key, AppearanceKind.Number, g, def, min, max, mac);
    private static AppearanceKey Flag(string key, AppearanceGroup g, bool def, string? mac = null) =>
        new(key, AppearanceKind.Bool, g, def, MacKey: mac);
    private static AppearanceKey Col(string key, AppearanceGroup g, string def, string? mac = null) =>
        new(key, AppearanceKind.Color, g, def, MacKey: mac);
    private static AppearanceKey Pick(string key, AppearanceGroup g, string def, string? mac, params string[] options) =>
        new(key, AppearanceKind.Choice, g, def, MacKey: mac, Options: options);
    private static AppearanceKey FileKey(string key, string mac) =>
        new(key, AppearanceKind.File, AppearanceGroup.Decoration, "", MacKey: mac);

    private const AppearanceGroup B = AppearanceGroup.Behavior;
    private const AppearanceGroup S = AppearanceGroup.Basic;
    private const AppearanceGroup D = AppearanceGroup.Decoration;

    public static readonly IReadOnlyList<AppearanceKey> Keys = new List<AppearanceKey>
    {
        Pick("layout", B, "horizontal", null, "horizontal", "vertical"),
        Num("page_size", B, 5, 3, 9),
        Flag("show_preedit", B, false),
        Flag("show_comment", B, true),
        Flag("show_comment_text", B, true),
        Flag("show_model_badge", B, true),

        Pick("theme", S, "system", null, "system", "light", "dark", "custom"),
        new("font_family", AppearanceKind.Text, S, "", MacKey: "fontFamily"),
        new("scene_theme", AppearanceKind.SceneTheme, S, "", MacKey: "sceneTheme"),
        Flag("scene_custom_colors", S, false, "sceneCustomColors"),
        Num("scene_light", S, 1, 0, 2, "sceneLight"),
        Num("scene_shadow", S, 1, 0, 2, "sceneShadow"),
        Num("scene_speed", S, 1, 0, 2, "sceneSpeed"),
        Num("font_size", S, 16, 12, 24, "fontSize"),
        Num("label_font_size", S, 16, 9, 24, "labelFontSize"),
        Flag("bold_highlight", S, false, "boldHighlight"),
        // 字重 100～900（同 CSS font-weight）。高亮词、序号取 0 表示跟随：高亮按 bold_highlight（开时至少 600），序号跟候选文字。
        // bold_highlight 照旧写出（高亮字重 ≥ 600 时为 true），旧版候选框还认它
        Num("font_weight", S, 400, 100, 900, "fontWeight"),
        Num("highlight_font_weight", S, 0, 0, 900, "highlightFontWeight"),
        Num("label_font_weight", S, 0, 0, 900, "labelFontWeight"),
        Col("color_panel_bg", S, "#FCFCFD", "panelBackgroundHex"),
        Col("color_highlight_bg", S, "#E0EEFF", "highlightBackgroundHex"),
        Col("color_text", S, "#1F2937", "textColorHex"),
        Col("color_highlight_text", S, "#0F4C9C", "highlightTextColorHex"),
        Col("color_label", S, "#1F2937", "labelColorHex"),
        Col("color_comment", S, "#6B7280", "commentColorHex"),
        Num("corner_radius", S, 6, 0, 16, "cornerRadius"),
        Num("item_height", S, 24, 18, 44, "itemHeight"),
        Num("item_padding_x", S, 8, 0, 28, "itemPaddingX"),
        Num("item_spacing", S, 6, 0, 16, "itemSpacing"),
        Num("panel_padding_x", S, 8, 0, 24, "panelPaddingX"),
        Num("panel_padding_y", S, 7, 0, 20, "panelPaddingY"),
        Flag("show_pagination", S, true, "showPagination"),
        // 翻页箭头。默认值表示跟随序号；没设过的不写进外观包（见 AppearanceFormat.ToMac）
        Col("color_pager", S, "", "pagerColorHex"),
        Num("pager_font_size", S, 0, 0, 28, "pagerFontSize"),
        Num("pager_font_weight", S, 0, 0, 900, "pagerFontWeight"),
        Num("pager_spacing", S, -1, -1, 24, "pagerSpacing"),
        Flag("show_ai_badge", S, true),
        Col("color_ai_badge", S, "", "aiBadgeColorHex"),
        Col("border_color", S, "#C8C8CC", "borderColorHex"),
        Num("border_width", S, 0, 0, 8, "borderWidth"),
        Flag("border_per_side", S, false, "borderPerSide"),
        Num("border_top", S, 0, 0, 8, "borderTop"),
        Num("border_right", S, 0, 0, 8, "borderRight"),
        Num("border_bottom", S, 0, 0, 8, "borderBottom"),
        Num("border_left", S, 0, 0, 8, "borderLeft"),
        Pick("shadow_mode", S, "system", "shadowMode", "system", "custom", "none"),
        Col("shadow_color", S, "#00000059", "shadowColorHex"),
        Num("shadow_spread", S, 0, 0, 20, "shadowSpread"),
        Num("shadow_radius", S, 8, 0, 30, "shadowRadius"),
        Num("shadow_offset_x", S, 0, -20, 20, "shadowOffsetX"),
        Num("shadow_offset_y", S, 3, -20, 20, "shadowOffsetY"),
        Flag("highlight_shadow", S, false, "highlightShadow"),
        Col("highlight_shadow_color", S, "#00000040", "highlightShadowColorHex"),
        Num("highlight_shadow_spread", S, 0, 0, 20, "highlightShadowSpread"),
        Num("highlight_shadow_radius", S, 3, 0, 30, "highlightShadowRadius"),
        Num("highlight_shadow_offset_x", S, 0, -20, 20, "highlightShadowOffsetX"),
        Num("highlight_shadow_offset_y", S, 1, -20, 20, "highlightShadowOffsetY"),
        Num("badge_scale", S, 1, 0.5, 2, "badgeScale"),
        Num("badge_offset_x", S, 0, -8, 8, "badgeOffsetX"),
        Num("badge_offset_y", S, 0, -8, 8, "badgeOffsetY"),
        Pick("render_template", S, "classic", "renderTemplate", "classic", "pill", "card_grid", "minimal_inline"),
        Col("panel_gradient_end", S, "", "panelGradientEndHex"),
        Num("panel_gradient_angle", S, 135, -360, 360, "panelGradientAngle"),
        Col("highlight_gradient_end", S, "", "highlightGradientEndHex"),
        Num("highlight_gradient_angle", S, 0, -360, 360, "highlightGradientAngle"),
        Flag("glass_sheen", S, false, "glassSheen"),

        Flag("decorations_enabled", D, false, "decorationsEnabled"),
        FileKey("background_image", "backgroundImage"),
        FileKey("background_source", "backgroundSource"),
        Pick("background_fit", D, "height", "backgroundFit", "height", "fill", "fit", "tile"),
        Col("background_mask_color", D, "#000000", "backgroundMaskHex"),
        Num("background_mask_opacity", D, 0, 0, 0.95, "backgroundMaskOpacity"),
        Flag("background_restore_pixels", D, true, "backgroundRestorePixels"),
        Flag("background_pixelated", D, false, "backgroundPixelated"),
        new("background_align", AppearanceKind.Anchor, D, 0.0, 0, 1, "backgroundAlign"),
        Flag("background_repeat", D, false, "backgroundRepeat"),
        Flag("background_scroll", D, false, "backgroundScroll"),
        Num("background_scroll_speed", D, 12, 2, 80, "backgroundScrollSpeed"),
        FileKey("widget_image", "widgetImage"),
        FileKey("widget_source", "widgetSource"),
        Flag("widget_remove_background", D, true, "widgetRemoveBackground"),
        Flag("widget_restore_pixels", D, true, "widgetRestorePixels"),
        Flag("widget_pixelated", D, false, "widgetPixelated"),
        Flag("widget_flipped", D, false, "widgetFlipped"),
        Num("widget_size", D, 40, 16, 160, "widgetSize"),
        new("widget_anchor", AppearanceKind.Anchor, D, 0.0, 0, 1, "widgetAnchor"),
        Num("widget_x", D, 8, -600, 600, "widgetX"),
        Num("widget_y", D, 0, -160, 160, "widgetY"),
        Pick("frame_mode", D, "whole", "frameMode", "whole", "pieces"),
        FileKey("frame_image", "frameImage"),
        FileKey("frame_source", "frameSource"),
        Flag("frame_remove_background", D, false, "frameRemoveBackground"),
        Flag("frame_restore_pixels", D, true, "frameRestorePixels"),
        Flag("frame_pixelated", D, false, "framePixelated"),
        Num("frame_slice_top", D, 0, 0, 16384, "frameSliceTop"),
        Num("frame_slice_right", D, 0, 0, 16384, "frameSliceRight"),
        Num("frame_slice_bottom", D, 0, 0, 16384, "frameSliceBottom"),
        Num("frame_slice_left", D, 0, 0, 16384, "frameSliceLeft"),
        Pick("frame_edge", D, "tile", "frameEdge", "tile", "stretch"),
        Num("frame_scale", D, 2, 0.25, 8, "frameScale"),
    }.Concat(Pieces.SelectMany(p => PieceKeys(p.Key))).ToList();

    /// <summary>一个分块位置的图片和参数。没有图片时参数照样有默认值，保存时服务端只写有图片的位置。</summary>
    public static IEnumerable<AppearanceKey> PieceKeys(string piece)
    {
        const AppearanceGroup P = AppearanceGroup.Piece;
        string part = "frame_part_" + piece + "_";
        yield return new("frame_piece_" + piece, AppearanceKind.File, P, "");
        yield return new("frame_piece_" + piece + "_source", AppearanceKind.File, P, "");
        yield return Num(part + "scale", P, 0.5, 0.25, 8);
        yield return Num(part + "x", P, 0, -64, 64);
        yield return Num(part + "y", P, 0, -64, 64);
        yield return Pick(part + "edge", P, "stretch", null, "tile", "stretch");
        yield return Flag(part + "pixelated", P, false);
        yield return Flag(part + "remove_background", P, false);
        yield return Flag(part + "restore_pixels", P, false);
    }

    private static readonly Dictionary<string, AppearanceKey> ByKey = Keys.ToDictionary(k => k.Key);

    public static AppearanceKey? Find(string key) => ByKey.GetValueOrDefault(key);

    public static IEnumerable<AppearanceKey> BasicKeys => Keys.Where(k => k.Group == AppearanceGroup.Basic);

    /// <summary>把读到的值收进字段范围；类型不对或取值无效时返回默认值。</summary>
    public static object Coerce(AppearanceKey k, object? value)
    {
        switch (k.Kind)
        {
            case AppearanceKind.Number:
                return value is double d && double.IsFinite(d) ? Math.Clamp(d, k.Min, k.Max) : k.Default;
            case AppearanceKind.Anchor:
                return value is double a && double.IsFinite(a) ? (a < 0.25 ? 0.0 : a > 0.75 ? 1.0 : 0.5) : k.Default;
            case AppearanceKind.Bool:
                return value is bool b ? b : k.Default;
            case AppearanceKind.Color:
                return AppearanceHex.Normalize(value as string) ?? k.Default;
            case AppearanceKind.Choice:
                return value is string s && k.Options!.Contains(s) ? s : k.Default;
            case AppearanceKind.File:
            case AppearanceKind.SceneTheme:
                return value is string f && IsValidFileName(f) ? f : k.Default;
            default:
                return value is string t && IsValidFontFamily(t) ? t : k.Default;
        }
    }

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
