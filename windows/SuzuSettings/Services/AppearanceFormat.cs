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

    /// <summary>从键值表建外观：缺的键取默认值，越界收进范围，旧键一并转换。</summary>
    public static AppearanceSettings FromFlat(IReadOnlyDictionary<string, object?> raw) =>
        FromTidy(AppearanceCore.Call("normalize", new() { ["flat"] = AppearanceCore.ToObject(raw) }));

    /// <summary>共享外观配置整理好的一份。</summary>
    private static AppearanceSettings FromTidy(JsonObject flat)
    {
        Dictionary<string, object> values = AppearanceCore.FromObject(flat);
        IEnumerable<KeyValuePair<string, object>> extras = values.Where(kv => kv.Key != "version" && !TypedKeys.Contains(kv.Key));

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

    /// <summary>画廊卡片用的预览载荷：单行，不带拼音行、注释和翻页箭头，和在线封面图一样。跟随系统的配色按 dark 定下来。</summary>
    public static string CardJson(AppearanceSettings s, bool dark)
    {
        Dictionary<string, object> flat = ToFlat(s);
        if (s.Theme == "system") flat["theme"] = dark ? "dark" : "light";
        flat["show_comment"] = false;
        flat["layout"] = "horizontal";
        flat["show_preedit"] = false;
        flat["show_pagination"] = false;
        return JsonSerializer.Serialize(flat);
    }

    // ---------------------------------------------------------------- 两套基础样式

    private static JsonObject Flat(AppearanceSettings s) => AppearanceCore.ToObject(ToFlat(s)!);

    /// <summary>
    /// 开关个性装饰，同时换成这种状态下的那套基础样式。另一套还没存过时：开启沿用当前样式，关闭换回默认。
    /// </summary>
    public static AppearanceSettings SetDecorations(AppearanceSettings s, bool on) =>
        s.Extras.Flag("decorations_enabled") == on ? s : FromTidy(AppearanceCore.Call("set_decorations", new() { ["flat"] = Flat(s), ["on"] = on }));

    /// <summary>导入外观包后保留本机的行为项和另一种开关状态的基础样式；包里不带这两样。</summary>
    public static AppearanceSettings AdoptOtherStyle(AppearanceSettings imported, AppearanceSettings current) =>
        FromTidy(AppearanceCore.Call("adopt", new() { ["imported"] = Flat(imported), ["current"] = Flat(current) }));

    /// <summary>
    /// 换描边的分法，返回要改的键。name 是 border 或 highlight_border；mode：whole 四边一样粗，
    /// segments 边和角分别设置，left_bar 只留左侧短竖条。
    /// </summary>
    public static Dictionary<string, object> BorderMode(AppearanceSettings s, string name, string mode) =>
        AppearanceCore.FromObject(AppearanceCore.Call("border_mode", new() { ["flat"] = Flat(s), ["name"] = name, ["mode"] = mode }));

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
    /// 外观包的 appearance.json（驼峰键，分块边框是嵌套对象）转成平铺键值表。包里没有配色方案，theme 一律为 custom；
    /// 行为项（排列方向、每页候选数、注释）也不在包里，由 <see cref="AdoptOtherStyle"/> 换成本机的。
    /// </summary>
    public static Dictionary<string, object?> FromMac(JsonElement mac) =>
        AppearanceCore.FromObject(AppearanceCore.Call("from_package", new() { ["package"] = JsonObject.Create(mac) }))
            .Where(kv => kv.Key != "version").ToDictionary(kv => kv.Key, kv => (object?)kv.Value);

    /// <summary>翻页箭头的四项设置，取默认值时跟随序号。</summary>
    public static readonly IReadOnlyList<string> PagerKeys = new[] { "color_pager", "pager_font_size", "pager_font_weight", "pager_spacing", "pager_gap" };

    /// <summary>
    /// 转成外观包的 appearance.json。colors 是当前实际显示的配色（跟随系统、浅色、深色时为内置配色），
    /// names 把本机文件名换成包里的文件名。不写行为项、配色方案和另一套样式。
    /// </summary>
    public static JsonObject ToMac(AppearanceSettings s, AppearanceColors colors, IReadOnlyDictionary<string, string> names) =>
        AppearanceCore.Call("to_package", new()
        {
            ["flat"] = Flat(s),
            ["colors"] = new JsonObject
            {
                ["color_panel_bg"] = colors.PanelBackground, ["color_highlight_bg"] = colors.HighlightBackground, ["color_text"] = colors.Text,
                ["color_highlight_text"] = colors.HighlightText, ["color_label"] = colors.Label, ["color_comment"] = colors.Comment,
            },
            ["names"] = AppearanceCore.ToObject(names.Select(n => new KeyValuePair<string, object?>(n.Key, n.Value))),
        });
}
