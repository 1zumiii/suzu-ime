using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>Buttons 是一行说明加几个按钮，Stroke 是描边的边角编辑，StrokePresets 是它的快捷样式，Text 是输入框，Ramp 是渐变条带，Mark 是只能加上或移除的效果。</summary>
public enum ElementFieldKind { Slider, Color, Font, Choice, Toggle, Text, Buttons, Stroke, StrokePresets, Ramp, Mark }

/// <summary>CenterAxis 为 0、1 的只画一个水平、垂直居中的图标，排在下拉框右边。</summary>
public sealed record ElementButton(string Name, Action Run, Func<bool>? Enabled = null, int CenterAxis = -1)
{
    /// <summary>点开是一个菜单，不直接执行 Run。</summary>
    public IReadOnlyList<ElementButton>? Menu { get; init; }
}

public enum AxisTone { X, Y, Z }

/// <summary>多轴数值行里的一格：Row 是整行的标题，Label 是格子左边的轴名。</summary>
public sealed record FieldAxis(string Row, string Label, AxisTone Tone);

/// <summary>
/// 属性栏里的一项。没有单独设时用别处的值（跟随），改了才独立，可以重置。
/// 界面按这张表生成控件，见 Views/ElementEditor。
/// </summary>
public sealed class ElementField
{
    public required string Title { get; init; }
    public ElementFieldKind Kind { get; init; } = ElementFieldKind.Slider;

    /// <summary>标题随现状变的，例如切角和圆角共用的一项。</summary>
    public Func<string>? TitleNow { get; init; }
    public string Label => TitleNow?.Invoke() ?? Title;

    /// <summary>相邻的几项 Row 相同时合成一行，每项占一格。</summary>
    public FieldAxis? Axis { get; set; }

    /// <summary>选项少，排成一条分段按钮，不用下拉框。</summary>
    public bool Segmented { get; set; }

    /// <summary>分边、分角的滑块标题写全，图标上只写方位。</summary>
    public string SideTitle { get; init; } = "";

    /// <summary>标题下面的一行说明。</summary>
    public Func<string>? Note { get; init; }

    /// <summary>所在的一段，段与段之间有分隔线和标题；空的没有标题。</summary>
    public string Section { get; set; } = "";
    public Func<string>? SectionNow { get; set; }

    /// <summary>可折叠的小标题；空的不折叠。“高级”里的不再折叠，只写一行小标题。</summary>
    public string Group { get; set; } = "";

    /// <summary>属性表里的名字，不在表里的为空。</summary>
    public string Param { get; set; } = "";

    /// <summary>属于哪种效果；不是效果的为空。</summary>
    public string Effect { get; set; } = "";
    /// <summary>只选颜色：透明度另有滑块，或者用不上。</summary>
    public bool Opaque { get; init; }
    public double Minimum { get; init; }
    public double Maximum { get; init; }
    public Func<double>? MaximumNow { get; init; }
    public double Step { get; init; } = 0.5;
    public string Unit { get; init; } = "px";

    /// <summary>滑块是 double，开关是 bool，其余是 string（字体空串为跟随）。</summary>
    public Func<object> Get { get; init; } = () => "";
    public Action<object> Set { get; set; } = _ => { };

    /// <summary>为 null 的没有默认值可回。</summary>
    public Action? Reset { get; init; }
    public Func<bool>? IsSet { get; init; }

    /// <summary>没设时跟着别处变，数值前面写“跟随”。偏移这类没设就是 0 的不写。</summary>
    public bool Follows { get; init; }

    /// <summary>不常用的精细控制，收在“高级”里。</summary>
    public bool Advanced { get; set; }

    /// <summary>排在最后，例如“移除场景”。</summary>
    public bool Last { get; set; }

    /// <summary>下拉的各项。</summary>
    public IReadOnlyList<(string Name, string Value)> Choices { get; init; } = Array.Empty<(string, string)>();

    /// <summary>会变的选项。</summary>
    public Func<IReadOnlyList<(string Name, string Value)>>? ChoicesNow { get; init; }

    /// <summary>输入框最多几个字。</summary>
    public int Longest { get; init; } = 40;

    public IReadOnlyList<ElementButton> Buttons { get; init; } = Array.Empty<ElementButton>();
    public StrokeModel? Stroke { get; init; }

    /// <summary>所在分组的标题右边写的现状，写在组里第一项上。</summary>
    public Func<string>? Summary { get; set; }

    /// <summary>为 false 时显示但不能改。</summary>
    public Func<bool>? Enabled { get; set; }

    /// <summary>为 false 时不显示：现在改了也看不出来。</summary>
    public Func<bool>? Available { get; set; }

    /// <summary>分边字段的方位（0 上，1 右，2 下，3 左；4 左上，5 右上，6 右下，7 左下；-1 为普通字段），界面合为一条图标选择条加单滑块。</summary>
    public int Side { get; init; } = -1;

    public bool Changed => IsSet?.Invoke() == true;
    public bool Following => Follows && !Changed;
}

/// <summary>每个元素的属性。基础的一直显示，不常用的收在“高级”里，能单独加上和移除的是效果，在“＋”里。</summary>
public sealed partial class AppearanceViewModel
{
    private const string FourSides = "单独内边距", ItemSides = "单独左右内边距", FourCorners = "单独圆角", Size = "尺寸";
    private readonly Dictionary<(CanvasElement, int, BorderKind, ScenePartKind, bool, bool), IReadOnlyList<ElementField>> _elementFields = new();

    /// <summary>选中元素的属性，没有的为空。</summary>
    public IReadOnlyList<ElementField> ElementFields
    {
        get
        {
            var key = (SelectedElement, StateIndex, Border, PartKind, SceneActive, SceneEditable);
            if (!_elementFields.TryGetValue(key, out var fields)) _elementFields[key] = fields = Arrange(BuildFields(SelectedElement).OfType<ElementField>().ToList());
            return fields;
        }
    }

    /// <summary>先基础，再高级，后面是各种效果；效果里也是高级的在后。</summary>
    private static IReadOnlyList<ElementField> Arrange(List<ElementField> all)
    {
        List<string> effects = all.Select(f => f.Effect).Distinct().ToList();
        return all.OrderBy(f => f.Last ? 3 : f.Effect.Length > 0 ? 2 : f.Advanced ? 1 : 0).ThenBy(f => f.Effect.Length > 0 ? effects.IndexOf(f.Effect) : 0)
            .ThenBy(f => f.Advanced).ToList();
    }

    private static ElementField OnAxis(string row, string label, AxisTone tone, ElementField f)
    {
        f.Axis = new(row, label, tone);
        return f;
    }

    private static ElementField Fine(ElementField f, string group = "")
    {
        f.Advanced = true;
        if (group.Length > 0) f.Group = group;
        return f;
    }

    public bool ElementChanged => ElementFields.Any(CanResetField) || PageKeys().Any(IsSet);

    private static bool CanResetField(ElementField f) => f.Changed && (f.Effect.Length > 0 || f.Available?.Invoke() != false);

    /// <summary>同一页里不在属性表中的设置：描边、阴影和圆角。背景颜色没有默认值可回。使用场景时描边和阴影由场景决定。</summary>
    private IEnumerable<string> PageKeys()
    {
        string[] prefixes = SelectedElement switch
        {
            CanvasElement.Panel when SceneInactive => new[] { "shadow_" },
            CanvasElement.Base when SceneInactive => new[] { "border_" },
            CanvasElement.Highlight when SceneInactive => new[] { "highlight_border_", "highlight_shadow" },
            _ => Array.Empty<string>(),
        };
        return AppearanceSchema.BasicKeys.Select(k => k.Key).Where(k => prefixes.Any(p => k.StartsWith(p, StringComparison.Ordinal)));
    }

    public string ElementNote => SelectedElement switch
    {
        CanvasElement.AiBadge when ShowAiBadge && !ShowPreedit => "需先显示拼音串。",
        CanvasElement.Preedit when !ShowPreedit => "关闭后拼音只在输入处显示。",
        _ => "",
    };

    /// <summary>排在所有属性后面的说明。</summary>
    public string ElementFootnote => SelectedElement == CanvasElement.Marker ? "◈ 表示 AI 模型参与，❖ 表示语法模型参与。" : "";

    /// <summary>选中元素这一页全部回到默认或跟随。</summary>
    public void ResetElement()
    {
        foreach (ElementField f in ElementFields.Where(f => f.Reset != null && CanResetField(f)).ToList()) f.Reset!();
        foreach (string key in PageKeys().ToList()) ResetKey(key);
        foreach (string effect in Effects) _keptEffects.Remove(KeptName(effect));
        OnPropertyChanged(nameof(ElementChanged));
    }

    private IEnumerable<ElementField?> BuildFields(CanvasElement element)
    {
        ElementField plain;
        ElementField? clear;
        switch (element)
        {
            case CanvasElement.Overall:
                return new ElementField?[]
                {
                    When(Pick("配色", () => ThemeIndex.ToString(), v => ThemeIndex = int.Parse(v), ("跟随系统", "0"), ("浅色", "1"), ("深色", "2"), ("自定义", "3")), () => SceneInactive),
                    MainFont(),
                    Pick("排列方向", () => LayoutIndex.ToString(), v => LayoutIndex = int.Parse(v), ("横排", "0"), ("竖排", "1")),
                    Always("每页候选数", MinPageSize, MaxPageSize, 1, "", () => EffectivePageSize, v => PageSizeInput = v),
                    Always("候选字号", 12, 24, 0.5, "pt", () => FontSize, v => FontSize = v),
                    Always("圆角半径", 0, 40, 1, "px", () => CornerRadius, v => CornerRadius = v),
                    LayoutTemplate(),
                };
            case CanvasElement.Item:
                return new ElementField?[]
                {
                    Always("行高", 18, 44, 1, "px", () => ItemHeight, v => ItemHeight = v),
                    Always("候选间距", 0, 16, 1, "px", () => ItemSpacing, v => ItemSpacing = v),
                    Number("换行间距", "line_spacing", 0, 24, 1, "px", () => 6),
                    Always("候选左右内边距", 0, 28, 1, "px", () => ItemPaddingX, v => ItemPaddingX = v),
                    Number("左", "item_padding_left", 0, 60, 1, "px", () => ItemPaddingX / 2, ItemSides, advanced: true, side: 3, sideTitle: "左内边距"),
                    Number("右", "item_padding_right", 0, 60, 1, "px", () => ItemPaddingX / 2, ItemSides, advanced: true, side: 1, sideTitle: "右内边距"),
                }.Concat(TransitionFields());
            case CanvasElement.Background:
                return BackgroundFields();
            case CanvasElement.Scene:
                return SceneFields();
            case CanvasElement.ScenePart:
                return ScenePartFields();
            case CanvasElement.Pages:
                return new[] { Switch("显示翻页箭头", () => ShowPagination, v => ShowPagination = v) };
            case CanvasElement.Base or CanvasElement.Frame:
                return BorderFields();
            case CanvasElement.Card:
                return PlateFields(SceneDocument.Item);
            case CanvasElement.PagerPlate:
                return PlateFields(SceneDocument.Pager);
            case CanvasElement.Text or CanvasElement.HighlightText or CanvasElement.Label or CanvasElement.Comment or CanvasElement.Marker or CanvasElement.Pager:
                return NodeFields();
            case CanvasElement.Preedit:
                return new ElementField?[]
                {
                    Font("preedit_font_family"),
                    Number("字号", "preedit_font_size", 8, 28, 0.5, "pt", () => FontSize),
                    Weight("preedit_font_weight", () => N("preedit_font_weight") is > 0 and double w ? w : TextWeight),
                    Fine(LetterSpacing("preedit_letter_spacing")),
                    Italic("preedit_italic"),
                    SceneActive ? SceneColor("preedit", () => ScenePreeditColor) : OwnColor("颜色", "color_preedit", () => Palette.Preedit),
                    Number("行高", "preedit_height", 16, 60, 1, "px", () => ItemHeight),
                    Number("水平内边距", "preedit_padding_x", 0, 60, 1, "px", ItemPaddingLeft),
                    Number("与候选间距", "preedit_spacing", 0, 24, 1, "px", () => IsVerticalLayout ? ItemSpacing : 6),
                }.Concat(Offsets(element));
            case CanvasElement.AiBadge:
                return new ElementField?[]
                {
                    Font("ai_badge_font_family"),
                    Number("字号", "ai_badge_font_size", 8, 28, 0.5, "pt", () => FontSize),
                    Weight("ai_badge_font_weight", () => N("ai_badge_font_weight") is > 0 and double w ? w : TextWeight),
                    Fine(LetterSpacing("ai_badge_letter_spacing")),
                    Italic("ai_badge_italic"),
                    OwnColor("颜色", "color_ai_badge", () => AiBadgeDisplayColor),
                    Number("与拼音串最小间距", "ai_badge_spacing", 0, 60, 1, "px", () => 12),
                }.Concat(Offsets(element));
            case CanvasElement.Panel:
                (plain, clear) = SplitOpacity(PlainColor("背景颜色", "panel_bg"));
                return new ElementField?[]
                {
                    When(Switch("显示背景", () => HasPanelBoard, v => HasPanelBoard = v, () => SceneEditable), () => SceneActive),
                    When(Switch("显示拼音串背景", () => HasHeaderBoard, v => HasHeaderBoard = v, () => SceneEditable), () => SceneActive),
                    When(plain, () => SceneInactive),
                    When(clear!, () => SceneInactive),
                    Always("圆角半径", 0, 40, 1, "px", () => CornerRadius, v => CornerRadius = v),
                    Corner("左上", 4, "corner_top_left", () => CornerRadius),
                    Corner("右上", 5, "corner_top_right", () => CornerRadius),
                    Corner("右下", 6, "corner_bottom_right", () => CornerRadius),
                    Corner("左下", 7, "corner_bottom_left", () => CornerRadius),
                    OneCorner("corner_"),
                    OnAxis("内边距", "横", AxisTone.X, Always("水平内边距", 0, 24, 1, "px", () => PanelPaddingX, v => PanelPaddingX = v)),
                    OnAxis("内边距", "纵", AxisTone.Y, Always("垂直内边距", 0, 20, 1, "px", () => PanelPaddingY, v => PanelPaddingY = v)),
                    Number("上", "panel_padding_top", 0, 60, 1, "px", () => PanelPaddingY, FourSides, advanced: true, side: 0, sideTitle: "上内边距"),
                    Number("右", "panel_padding_right", 0, 60, 1, "px", () => PanelPaddingX, FourSides, advanced: true, side: 1, sideTitle: "右内边距"),
                    Number("下", "panel_padding_bottom", 0, 60, 1, "px", () => PanelPaddingY, FourSides, advanced: true, side: 2, sideTitle: "下内边距"),
                    Number("左", "panel_padding_left", 0, 60, 1, "px", () => PanelPaddingX, FourSides, advanced: true, side: 3, sideTitle: "左内边距"),
                    Number("最小宽度", "panel_min_width", 40, 800, 10, "px", () => 140, Size, advanced: true),
                    Number("最大宽度", "panel_max_width", 200, 1600, 10, "px", () => 960, Size, advanced: true),
                }.Concat(PlainPanelEffects()).Concat(BoxFields());
            case CanvasElement.Highlight:
                (plain, clear) = SplitOpacity(PlainColor("背景颜色", "highlight_bg"));
                return new ElementField?[]
                {
                    Switch("显示底板", () => HasHighlightBoard, v => HasHighlightBoard = v, () => SceneInactive || SceneEditable),
                    When(plain, () => !HasMaterial && HasHighlightBoard),
                    When(clear!, () => !HasMaterial && HasHighlightBoard),
                    When(Number("高度", "highlight_height", 8, 60, 1, "px", RowHeight), () => HasHighlightBoard),
                    Number("圆角半径", "highlight_corner_radius", 0, 40, 1, "px", () => CornerRadius, note: () => EveryCandidateHasCard ? "所有候选卡片使用相同的圆角。" : ""),
                    Corner("左上", 4, "highlight_corner_top_left", HighlightCorner),
                    Corner("右上", 5, "highlight_corner_top_right", HighlightCorner),
                    Corner("右下", 6, "highlight_corner_bottom_right", HighlightCorner),
                    Corner("左下", 7, "highlight_corner_bottom_left", HighlightCorner),
                    OneCorner("highlight_corner_"),
                }.Concat(PlainHighlightEffects().Concat(BoxFields()).Select(f => When(f, () => HasHighlightBoard)));
            default:
                return Array.Empty<ElementField>();
        }
    }

    private double HighlightCorner() => IsSet("highlight_corner_radius") ? N("highlight_corner_radius") : CornerRadius;

    /// <summary>四角都回到共用的圆角。</summary>
    private ElementField OneCorner(string prefix)
    {
        string[] keys = CornerNames.Select(n => prefix + n).ToArray();
        return Fine(When(Act("", new ElementButton("恢复统一圆角", () => SetAll(keys.Select(k => new KeyValuePair<string, object>(k, AppearanceExtras.DefaultOf(k)))))), () => keys.Any(IsSet)));
    }

    private ElementField Corner(string title, int side, string key, Func<double> follow) =>
        Number(title, key, 0, 40, 1, "px", follow, FourCorners, advanced: true, side: side, sideTitle: title + "角圆角");

    /// <summary>没单独设底板高度时一行有多高：行高、场景要求的最小行高和文字里最大的一个。</summary>
    private double RowHeight() => Math.Max(Math.Max(ItemHeight, SceneActive ? _scene?.LayoutNumber("item_height") ?? 0 : 0),
        Math.Ceiling(Math.Max(FontSize, IsSet("highlight_font_size") ? N("highlight_font_size") : 0) * 1.32));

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
    private ElementField Number(string title, string key, double min, double max, double step, string unit, Func<double>? follow, string group = "", bool advanced = false, int side = -1, Func<string>? note = null, Func<double>? maximumNow = null, string sideTitle = "") => new()
    {
        Title = title, Group = group, MaximumNow = maximumNow, Minimum = min, Maximum = max, Step = step, Unit = unit, Follows = follow != null, Advanced = advanced, Side = side, SideTitle = sideTitle, Note = note,
        Get = () => follow == null || IsSet(key) ? N(key) : follow(),
        Set = v => SetNumber(key, (double)v),
        IsSet = () => IsSet(key), Reset = () => ResetKey(key),
    };

    private ElementField Weight(string key, Func<double> get) => new()
    {
        Title = "字重", Minimum = 100, Maximum = 900, Step = 50, Unit = "", Follows = true,
        Get = () => get(), Set = v => SetNumber(key, (double)v),
        IsSet = () => IsSet(key), Reset = () => ResetKey(key),
    };

    private ElementField LetterSpacing(string key) => Number("字间距", key, -2, 20, 0.25, "px", null);

    private ElementField Italic(string key) => new()
    {
        Title = "斜体", Kind = ElementFieldKind.Toggle, Get = () => F(key), Set = v => SetX(key, (bool)v),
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
        Title = "颜色", Kind = ElementFieldKind.Color, Opaque = true, Get = () => get(), Set = v => SetSceneTextColor(key, (string)v),
    };

    private ElementField Font(string key) => new()
    {
        Title = "字体", Kind = ElementFieldKind.Font, Follows = true, Get = () => T(key), Set = v => SetX(key, (string)v),
        IsSet = () => IsSet(key), Reset = () => ResetKey(key),
    };

    /// <summary>场景指定了版式时以场景的为准。</summary>
    private ElementField LayoutTemplate() => new()
    {
        Title = "布局", Kind = ElementFieldKind.Choice,
        Choices = new[] { ("常规", "classic"), ("胶囊", "pill"), ("独立卡片", CardGrid), ("极简", "minimal_inline") },
        Available = () => SceneInactive || _scene is { Template: "" },
        Get = () => T("render_template"), Set = v => SetX("render_template", (string)v),
        IsSet = () => IsSet("render_template"), Reset = () => ResetKey("render_template"),
    };

    // 渐变和高光画在普通底板上，场景的底板用自己的材质

    private ElementField GlassSheen() => new()
    {
        Title = "玻璃高光", Kind = ElementFieldKind.Mark, IsSet = () => IsSet("glass_sheen"), Reset = () => ResetKey("glass_sheen"),
    };

    /// <summary>从背景颜色渐变到这个颜色；没设就是纯色。</summary>
    private ElementField GradientEnd(string key, Func<string> from) => new()
    {
        Title = "结束颜色", Kind = ElementFieldKind.Color, Follows = true,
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
        Title = "渐变角度", Minimum = 0, Maximum = 360, Step = 5, Unit = "°", Available = () => IsSet(endKey),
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

    private IEnumerable<ElementField> Offsets(CanvasElement element)
    {
        var (x, y, range) = OffsetKeys[element];
        yield return OnAxis("位置偏移", "X", AxisTone.X, Number("X 轴偏移", x, -20, 20, 0.5, "px", null, advanced: true));
        yield return OnAxis("位置偏移", "Y", AxisTone.Y, Number("Y 轴偏移", y, -range, range, 0.5, "px", null, advanced: true));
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
        if (!changed) return;
        ScheduleSave();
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
