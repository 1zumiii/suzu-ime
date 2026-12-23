using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

public enum ElementFieldKind { Slider, Color, Font, Choice, Toggle }

/// <summary>
/// 属性栏里的一项。没有单独设时用别处的值（跟随），改了才独立，可以重置。
/// 界面按这张表生成控件，见 Views/ElementEditor。
/// </summary>
public sealed class ElementField
{
    public required string Title { get; init; }
    public ElementFieldKind Kind { get; init; } = ElementFieldKind.Slider;

    /// <summary>小标题；空的排在最前面，没有标题。</summary>
    public string Group { get; init; } = "";
    public double Minimum { get; init; }
    public double Maximum { get; init; }
    public double Step { get; init; } = 0.5;
    public string Unit { get; init; } = "px";

    /// <summary>滑块是 double，开关是 bool，其余是 string（字体空串为跟随）。</summary>
    public required Func<object> Get { get; init; }
    public required Action<object> Set { get; init; }

    /// <summary>为 null 的没有默认值可回。</summary>
    public Action? Reset { get; init; }
    public Func<bool>? IsSet { get; init; }

    /// <summary>没设时跟着别处变，数值前面写“跟随”。偏移这类没设就是 0 的不写。</summary>
    public bool Follows { get; init; }

    /// <summary>所属分组默认收起（例如独立四边内边距）。</summary>
    public bool Collapsed { get; init; }

    /// <summary>下拉的各项。</summary>
    public IReadOnlyList<(string Name, string Value)> Choices { get; init; } = Array.Empty<(string, string)>();

    /// <summary>为 false 时不显示：现在改了也看不出来。</summary>
    public Func<bool>? Available { get; init; }

    /// <summary>分边字段的方位（0 上，1 右，2 下，3 左；-1 为普通字段），界面合为一条图标选择条加单滑块。</summary>
    public int Side { get; init; } = -1;

    public bool Changed => IsSet?.Invoke() == true;
    public bool Following => Follows && !Changed;
}

/// <summary>每个元素的基础属性：文字都有字体、字号、字重、颜色、间距和偏移，容器都有内边距和尺寸。</summary>
public sealed partial class AppearanceViewModel
{
    private const string Place = "间距与位置", LayoutGroup = "排版与间距", Padding = "内边距", FourSides = "独立四边内边距", ItemPadding = "条目内边距", ItemSides = "独立左右内边距", Size = "尺寸", Gradient = "渐变";
    private readonly Dictionary<(CanvasElement, bool, bool), IReadOnlyList<ElementField>> _elementFields = new();

    /// <summary>选中元素的属性，没有的为空。</summary>
    public IReadOnlyList<ElementField> ElementFields
    {
        get
        {
            var key = (SelectedElement, SceneActive, SceneEditable);
            if (!_elementFields.TryGetValue(key, out var fields)) _elementFields[key] = fields = BuildFields(SelectedElement).OfType<ElementField>().ToList();
            return fields;
        }
    }

    public bool ElementChanged => ElementFields.Any(CanResetField) || PageKeys().Any(IsSet);

    private static bool CanResetField(ElementField f) => f.Changed && f.Available?.Invoke() != false;

    /// <summary>同一页里不在属性表中的设置：描边、阴影和圆角。背景颜色没有默认值可回。使用场景时描边和阴影由场景决定。</summary>
    private IEnumerable<string> PageKeys()
    {
        string[] prefixes = SelectedElement switch
        {
            CanvasElement.Panel when SceneInactive => new[] { "border_", "shadow_", "corner_radius" },
            CanvasElement.Panel => new[] { "corner_radius" },
            CanvasElement.Highlight when SceneInactive => new[] { "highlight_border_", "highlight_shadow" },
            _ => Array.Empty<string>(),
        };
        return AppearanceSchema.BasicKeys.Select(k => k.Key).Where(k => prefixes.Any(p => k.StartsWith(p, StringComparison.Ordinal)));
    }

    public string ElementNote => SelectedElement switch
    {
        CanvasElement.Marker => "◇ 表示 Suzu 模型参与，❖ 表示万象语法模型参与。",
        CanvasElement.AiBadge when ShowAiBadge && !ShowPreedit => "需先显示拼音串。",
        CanvasElement.Preedit when !ShowPreedit => "关闭后拼音只在输入处显示。",
        _ => "",
    };

    /// <summary>选中元素这一页全部回到默认或跟随。</summary>
    public void ResetElement()
    {
        foreach (ElementField f in ElementFields.Where(CanResetField).ToList()) f.Reset!();
        foreach (string key in PageKeys().ToList()) ResetKey(key);
    }

    private IEnumerable<ElementField?> BuildFields(CanvasElement element)
    {
        switch (element)
        {
            case CanvasElement.Overall:
                return new ElementField?[]
                {
                    LayoutTemplate(),
                    Always("行高", 18, 44, 1, "px", () => ItemHeight, v => ItemHeight = v, LayoutGroup),
                    Always("候选间距", 0, 16, 1, "px", () => ItemSpacing, v => ItemSpacing = v, LayoutGroup),
                    Number("换行间距", "line_spacing", 0, 24, 1, "px", () => 6, LayoutGroup),
                    Always("水平（两侧之和）", 0, 28, 1, "px", () => ItemPaddingX, v => ItemPaddingX = v, ItemPadding),
                    Number("左", "item_padding_left", 0, 60, 1, "px", () => ItemPaddingX / 2, ItemSides, collapsed: true, side: 3),
                    Number("右", "item_padding_right", 0, 60, 1, "px", () => ItemPaddingX / 2, ItemSides, collapsed: true, side: 1),
                };
            case CanvasElement.Text:
                return new ElementField?[]
                {
                    Always("字号", 12, 24, 0.5, "pt", () => FontSize, v => FontSize = v),
                    Always("字重", 100, 900, 50, "", () => TextWeight, v => TextWeight = v),
                    PlainColor("颜色", "text"),
                }.Prepend(MainFont()).Concat(Offsets(element));
            case CanvasElement.HighlightText:
                return new ElementField?[]
                {
                    Number("字号", "highlight_font_size", 8, 28, 0.5, "pt", () => FontSize),
                    HighlightWeightField(),
                    PlainColor("颜色", "highlight_text"),
                }.Concat(Offsets(element, "位置（与候选文字共用）"));
            case CanvasElement.Label:
                return new ElementField?[]
                {
                    Font("label_font_family"),
                    Always("字号", 9, 24, 0.5, "pt", () => LabelFontSize, v => LabelFontSize = v),
                    Weight("label_font_weight", () => LabelWeight, v => LabelWeight = v),
                    PlainColor("颜色", "label"),
                    OwnColor("选中颜色", "color_highlight_label", () => DisplayColors.HighlightText),
                    Number("与候选文字间距", "label_spacing", 0, 24, 0.5, "px", () => 4, Place),
                }.Concat(Offsets(element));
            case CanvasElement.Comment:
                return new ElementField?[]
                {
                    Font("comment_font_family"),
                    Number("字号", "comment_font_size", 8, 28, 0.5, "pt", () => FontSize * 0.75),
                    Weight("comment_font_weight", () => N("comment_font_weight") is > 0 and double w ? w : TextWeight),
                    PlainColor("颜色", "comment"),
                    OwnColor("选中颜色", "color_highlight_comment", () => DisplayColors.HighlightText),
                    Number("与候选文字间距", "comment_spacing", 0, 24, 0.5, "px", () => 4, Place),
                }.Concat(Offsets(element));
            case CanvasElement.Marker:
                return new ElementField?[]
                {
                    Percent("大小", "badge_scale", 50, 200),
                    Percent("线宽", "badge_stroke", 50, 300),
                    SceneActive ? SceneColor("marker", () => SceneMarkerColor) : OwnColor("颜色", "color_marker", () => IsCustomTheme ? DisplayColors.Comment : DisplayColors.Text),
                    OwnColor("选中颜色", "color_highlight_marker", () => DisplayColors.HighlightText),
                    Number("间距微调", "badge_offset_x", -8, 8, 0.5, "px", null, Place),
                }.Concat(Offsets(element));
            case CanvasElement.Preedit:
                return new ElementField?[]
                {
                    Font("preedit_font_family"),
                    Number("字号", "preedit_font_size", 8, 28, 0.5, "pt", () => FontSize),
                    Weight("preedit_font_weight", () => N("preedit_font_weight") is > 0 and double w ? w : TextWeight),
                    SceneActive ? SceneColor("preedit", () => ScenePreeditColor) : OwnColor("颜色", "color_preedit", () => Palette.Preedit),
                    Number("行高", "preedit_height", 16, 60, 1, "px", () => ItemHeight, Place),
                    Number("水平内边距", "preedit_padding_x", 0, 60, 1, "px", ItemPaddingLeft, Place),
                    Number("与候选间距", "preedit_spacing", 0, 24, 1, "px", () => IsVerticalLayout ? ItemSpacing : 6, Place),
                }.Concat(Offsets(element));
            case CanvasElement.AiBadge:
                return new ElementField?[]
                {
                    Font("ai_badge_font_family"),
                    Number("字号", "ai_badge_font_size", 8, 28, 0.5, "pt", () => FontSize),
                    Weight("ai_badge_font_weight", () => N("ai_badge_font_weight") is > 0 and double w ? w : TextWeight),
                    OwnColor("颜色", "color_ai_badge", () => AiBadgeDisplayColor),
                    Number("与拼音串最小间距", "ai_badge_spacing", 0, 60, 1, "px", () => 12, Place),
                }.Concat(Offsets(element));
            case CanvasElement.Pager:
                return new ElementField?[]
                {
                    Font("pager_font_family"),
                    Number("字号", "pager_font_size", 8, 28, 0.5, "pt", () => LabelFontSize),
                    Weight("pager_font_weight", () => PagerWeight),
                    OwnColor("颜色", "color_pager", () => PagerDisplayColor),
                    Number("箭头间距", "pager_spacing", 0, 24, 1, "px", () => 0, Place),
                }.Concat(Offsets(element));
            case CanvasElement.Panel:
                return new ElementField?[]
                {
                    GlassSheen(),
                    GradientEnd("panel_gradient_end", () => DisplayColors.PanelBackground),
                    GradientAngle("panel_gradient_angle", "panel_gradient_end"),
                    Always("水平", 0, 24, 1, "px", () => PanelPaddingX, v => PanelPaddingX = v, Padding),
                    Always("垂直", 0, 20, 1, "px", () => PanelPaddingY, v => PanelPaddingY = v, Padding),
                    Number("上", "panel_padding_top", 0, 60, 1, "px", () => PanelPaddingY, FourSides, collapsed: true, side: 0),
                    Number("右", "panel_padding_right", 0, 60, 1, "px", () => PanelPaddingX, FourSides, collapsed: true, side: 1),
                    Number("下", "panel_padding_bottom", 0, 60, 1, "px", () => PanelPaddingY, FourSides, collapsed: true, side: 2),
                    Number("左", "panel_padding_left", 0, 60, 1, "px", () => PanelPaddingX, FourSides, collapsed: true, side: 3),
                    Number("最小宽度", "panel_min_width", 40, 800, 10, "px", () => 140, Size),
                    Number("最大宽度", "panel_max_width", 200, 1600, 10, "px", () => 960, Size),
                };
            case CanvasElement.Highlight:
                return new ElementField?[]
                {
                    Number("高度", "highlight_height", 8, 60, 1, "px", () => ItemHeight),
                    Number("圆角半径", "highlight_corner_radius", 0, 24, 1, "px", () => CornerRadius),
                    GradientEnd("highlight_gradient_end", () => DisplayColors.HighlightBackground),
                    GradientAngle("highlight_gradient_angle", "highlight_gradient_end"),
                };
            default:
                return Array.Empty<ElementField>();
        }
    }

    private double ItemPaddingLeft() => N("item_padding_left") is >= 0 and double own ? own : ItemPaddingX / 2;

    // ---------------------------------------------------------------- 几种字段

    private bool IsSet(string key) => !Equals(X(key), AppearanceExtras.DefaultOf(key));
    private void ResetKey(string key) => SetX(key, AppearanceExtras.DefaultOf(key));

    /// <summary>一直有自己的值。</summary>
    private static ElementField Always(string title, double min, double max, double step, string unit, Func<double> get, Action<double> set, string group = "") => new()
    {
        Title = title, Group = group, Minimum = min, Maximum = max, Step = step, Unit = unit, Get = () => get(), Set = v => set((double)v),
    };

    /// <summary>外观文件里的一个数；follow 是没设时实际用的值，null 表示默认值本身就有意义（偏移）。</summary>
    private ElementField Number(string title, string key, double min, double max, double step, string unit, Func<double>? follow, string group = "", bool collapsed = false, int side = -1) => new()
    {
        Title = title, Group = group, Minimum = min, Maximum = max, Step = step, Unit = unit, Follows = follow != null, Collapsed = collapsed, Side = side,
        Get = () => follow == null || IsSet(key) ? N(key) : follow(),
        Set = v => SetNumber(key, (double)v),
        IsSet = () => IsSet(key), Reset = () => ResetKey(key),
    };

    private ElementField Percent(string title, string key, double min, double max) => new()
    {
        Title = title, Minimum = min, Maximum = max, Step = 5, Unit = "%",
        Get = () => Math.Round(N(key) * 100), Set = v => SetNumber(key, (double)v / 100),
        IsSet = () => IsSet(key), Reset = () => ResetKey(key),
    };

    private ElementField Weight(string key, Func<double> get, Action<double>? set = null) => new()
    {
        Title = "字重", Minimum = 100, Maximum = 900, Step = 50, Unit = "", Follows = true,
        Get = () => get(), Set = v => (set ?? (w => SetNumber(key, w)))((double)v),
        IsSet = () => IsSet(key), Reset = () => ResetKey(key),
    };

    /// <summary>旧开关“加粗”开着也算单独设过，重置时一起关掉。</summary>
    private ElementField HighlightWeightField() => new()
    {
        Title = "字重", Minimum = 100, Maximum = 900, Step = 50, Unit = "", Follows = true,
        Get = () => HighlightWeight, Set = v => HighlightWeight = (double)v,
        IsSet = () => BoldHighlight || IsSet("highlight_font_weight"),
        Reset = () =>
        {
            BoldHighlight = false;
            ResetKey("highlight_font_weight");
        },
    };

    private ElementField PlainColor(string title, string key) => new()
    {
        Title = title, Kind = ElementFieldKind.Color, Get = () => GetColor(key), Set = v => SetColor(key, (string)v),
    };

    /// <summary>可以不设的颜色。用场景自己的配色时它不起作用，显示跟随的颜色；一改就转成用自己的配色。</summary>
    private ElementField OwnColor(string title, string key, Func<string> follow) => new()
    {
        Title = title, Kind = ElementFieldKind.Color, Follows = true,
        Get = () => OwnColorSet(key) ? T(key) : follow(),
        Set = v =>
        {
            string? norm = AppearanceHex.Normalize((string)v);
            if (norm != null && norm != (OwnColorSet(key) ? T(key) : follow())) SetColor(key, norm);   // 打开取色器时会回填当前值
        },
        IsSet = () => OwnColorSet(key), Reset = () => ResetKey(key),
    };

    private bool OwnColorSet(string key) => T(key).Length > 0 && OwnSceneColors() == null;

    /// <summary>拼音串和标记的颜色在场景里是场景的一部分。</summary>
    private ElementField? SceneColor(string key, Func<string> get) => !SceneEditable ? null : new()
    {
        Title = "颜色", Kind = ElementFieldKind.Color, Get = () => get(), Set = v => SetSceneTextColor(key, (string)v),
    };

    private ElementField Font(string key) => new()
    {
        Title = "字体", Kind = ElementFieldKind.Font, Follows = true, Get = () => T(key), Set = v => SetX(key, (string)v),
        IsSet = () => IsSet(key), Reset = () => ResetKey(key),
    };

    /// <summary>场景指定了版式时以场景的为准。</summary>
    private ElementField LayoutTemplate() => new()
    {
        Title = "版式", Group = LayoutGroup, Kind = ElementFieldKind.Choice,
        Choices = new[] { ("常规", "classic"), ("胶囊", "pill"), ("独立卡片", CardGrid), ("极简", "minimal_inline") },
        Available = () => SceneInactive || _scene is { Template: "" },
        Get = () => T("render_template"), Set = v => SetX("render_template", (string)v),
        IsSet = () => IsSet("render_template"), Reset = () => ResetKey("render_template"),
    };

    // 渐变和高光画在普通底板上，场景的底板用自己的材质

    private ElementField GlassSheen() => new()
    {
        Title = "玻璃高光", Kind = ElementFieldKind.Toggle, Available = () => SceneInactive,
        Get = () => F("glass_sheen"), Set = v => SetX("glass_sheen", (bool)v),
        IsSet = () => IsSet("glass_sheen"), Reset = () => ResetKey("glass_sheen"),
    };

    /// <summary>从背景颜色渐变到这个颜色；没设就是纯色。</summary>
    private ElementField GradientEnd(string key, Func<string> from) => new()
    {
        Title = "结束颜色", Group = Gradient, Kind = ElementFieldKind.Color, Follows = true, Available = () => SceneInactive,
        Get = () => IsSet(key) ? T(key) : from(),
        Set = v =>
        {
            string? norm = AppearanceHex.Normalize((string)v);
            if (norm != null && (IsSet(key) || norm != from())) SetX(key, norm);   // 打开取色器时会回填当前值
        },
        IsSet = () => IsSet(key), Reset = () => ResetKey(key),
    };

    private ElementField GradientAngle(string key, string endKey) => new()
    {
        Title = "渐变角度", Group = Gradient, Minimum = 0, Maximum = 360, Step = 5, Unit = "°", Available = () => SceneInactive && IsSet(endKey),
        Get = () => N(key) is < 0 and double turn ? turn + 360 : N(key), Set = v => SetNumber(key, (double)v),
        IsSet = () => IsSet(key), Reset = () => ResetKey(key),
    };

    private ElementField MainFont() => new()
    {
        Title = "字体", Kind = ElementFieldKind.Font, Get = () => FontFamily, Set = v => FontFamily = (string)v,
    };

    // ---------------------------------------------------------------- 偏移：滑块和画布上拖动共用

    private static readonly Dictionary<CanvasElement, (string X, string Y, double RangeY)> OffsetKeys = new()
    {
        [CanvasElement.Text] = ("text_offset_x", "text_offset_y", 20),
        [CanvasElement.HighlightText] = ("text_offset_x", "text_offset_y", 20),
        [CanvasElement.Label] = ("label_offset_x", "label_offset_y", 20),
        [CanvasElement.Comment] = ("comment_offset_x", "comment_offset_y", 20),
        [CanvasElement.Marker] = ("badge_shift_x", "badge_offset_y", 8),
        [CanvasElement.Preedit] = ("preedit_offset_x", "preedit_offset_y", 20),
        [CanvasElement.AiBadge] = ("ai_badge_offset_x", "ai_badge_offset_y", 20),
        [CanvasElement.Pager] = ("pager_offset_x", "pager_offset_y", 20),
    };

    private IEnumerable<ElementField> Offsets(CanvasElement element, string group = Place)
    {
        var (x, y, range) = OffsetKeys[element];
        yield return Number("X 偏移", x, -20, 20, 0.5, "px", null, group);
        yield return Number("Y 偏移", y, -range, range, 0.5, "px", null, group);
    }

    public static bool CanOffset(CanvasElement element) => OffsetKeys.ContainsKey(element);

    /// <summary>选中文字的平移：向右、向上为正，不改变候选框的大小。</summary>
    public (double X, double Y) Offset => OffsetKeys.TryGetValue(SelectedElement, out var k) ? (N(k.X), N(k.Y)) : default;

    /// <summary>在画布上拖动：两个方向一起改，只存一次。</summary>
    public void MoveOffset(double x, double y)
    {
        if (!CanChangeTheme || double.IsNaN(x) || double.IsNaN(y) || !OffsetKeys.TryGetValue(SelectedElement, out var k)) return;
        bool changed = SetNumber(k.X, Math.Round(x * 2) / 2, save: false);
        changed |= SetNumber(k.Y, Math.Round(y * 2) / 2, save: false);
        if (changed) ScheduleSave();
    }

    // ---------------------------------------------------------------- 显示与隐藏

    /// <summary>选中的元素能不能单独隐藏，与图层里的眼睛一致。</summary>
    public bool SelectedCanHide => CanOffset(SelectedElement) && SelectedRow?.CanHide == true;

    public bool SelectedShown
    {
        get => SelectedRow?.Shown ?? true;
        set
        {
            if (SelectedCanHide && value != SelectedShown) SelectedRow!.Toggle();
        }
    }

    private StructureItem? SelectedRow => Structure.FirstOrDefault(i => i.Target == Selected);

    /// <summary>注释文字和 AI 标记各自显示或隐藏。外观文件里它们上面还有一个总开关，关着时先打开，另一个保持隐藏。</summary>
    public bool CommentShown
    {
        get => ShowComment && ShowCommentText;
        set => ShowPart("show_comment_text", "show_model_badge", value);
    }

    public bool MarkerShown
    {
        get => ShowComment && ShowModelBadge;
        set => ShowPart("show_model_badge", "show_comment_text", value);
    }

    private void ShowPart(string key, string other, bool on)
    {
        if (on && !ShowComment)
        {
            SetX(other, false, save: false);
            SetX(key, true, save: false);
            ShowComment = true;
            return;
        }
        SetX(key, on);
    }
}
