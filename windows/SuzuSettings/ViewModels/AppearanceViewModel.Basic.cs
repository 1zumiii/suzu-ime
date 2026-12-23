using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>外观页“基础样式”的描边、阴影和 AI 标志（Mac 的 AppearanceView、AppearanceShadowSections）。</summary>
public sealed partial class AppearanceViewModel
{
    // ---------------------------------------------------------------- 描边

    public string BorderColor => T("border_color");

    /// <summary>旧样式：只分四边粗细，角上逐渐收细。改成边角分别设置后就不再用它，这里只让已有的外观还能调。</summary>
    public bool BorderPerSide => F("border_per_side") && !F("border_segmented");
    public bool BorderUniform => !F("border_per_side") && !F("border_segmented");

    /// <summary>候选框和选中框描边的边和角。</summary>
    public StrokeModel PanelStroke => _panelStroke ??= PlainStroke("border");
    public StrokeModel HighlightStroke => _highlightStroke ??= PlainStroke("highlight_border");
    private StrokeModel? _panelStroke, _highlightStroke;

    private static readonly string[] Edges = { "top", "right", "bottom", "left" };
    private static readonly string[] CornerNames = { "top_left", "top_right", "bottom_right", "bottom_left" };

    private static string StrokeKey(string name, string group, int index) =>
        group switch { "sides" => $"{name}_{Edges[index]}", "corners" => $"{name}_corner_{CornerNames[index]}", _ => $"{name}_span_{Edges[index]}" };

    private StrokeParts PlainParts(string name)
    {
        IReadOnlyList<double> Four(string group) => Enumerable.Range(0, 4).Select(i => N(StrokeKey(name, group, i))).ToList();
        return new(F(name + "_segmented"), Four("sides"), Four("corners"), Four("spans"), F(name + "_round_caps"));
    }

    private StrokeModel PlainStroke(string name) => new(
        () => PlainParts(name),
        on => SetAll(AppearanceFormat.BorderMode(ToSettings(), name, on ? "segments" : "whole")),
        (parts, value) => SetAll(parts.Select(p => new KeyValuePair<string, object>(StrokeKey(name, p.Group, p.Index), value))),
        on => SetX(name + "_round_caps", on),
        () => SetAll(AppearanceFormat.BorderMode(ToSettings(), name, "left_bar")));

    /// <summary>一起改几项，只保存一次。</summary>
    private void SetAll(IEnumerable<KeyValuePair<string, object>> values)
    {
        bool changed = false;
        foreach (var (key, value) in values.ToList()) changed |= SetX(key, value, save: false);
        if (changed) Changed();
    }

    public string HighlightBorderColor => T("highlight_border_color");
    public bool HighlightBorderUniform => !HighlightStroke.Segmented;
    public double HighlightBorderWidth
    {
        get => N("highlight_border_width");
        set => SetNumber("highlight_border_width", value);
    }

    /// <summary>折叠起来的一组设置，标题右边写的现状。</summary>
    public string BorderSummary => BorderPerSide ? BorderSides.Any(s => N(s) > 0) ? "四边不同" : Off : StrokeSummary(PlainParts("border"), BorderWidth);
    public string HighlightBorderSummary => StrokeSummary(PlainParts("highlight_border"), HighlightBorderWidth);

    private static string StrokeSummary(StrokeParts p, double width) =>
        !p.Segmented ? Pixels(width) : p.Sides.Concat(p.Corners).Any(w => w > 0) ? "边角不同" : Off;
    public string ShadowSummary => ShadowModeIndex switch { 0 => "系统默认", 1 => "自定义", _ => Off };
    public string HighlightShadowSummary => HighlightShadow ? "有" : Off;

    private const string Off = "无";
    private static string Pixels(double width) => width > 0 ? width.ToString("0.##", System.Globalization.CultureInfo.InvariantCulture) + " px" : Off;
    private static string Listed(params (bool On, string Name)[] items) =>
        string.Join("、", items.Where(i => i.On).Select(i => i.Name)) is { Length: > 0 } text ? text : Off;

    private static readonly string[] BorderSides = { "border_top", "border_right", "border_bottom", "border_left" };

    public double BorderWidth
    {
        get => N("border_width");
        set => SetNumber("border_width", value);
    }

    public double BorderTop
    {
        get => N("border_top");
        set => SetNumber("border_top", value);
    }

    public double BorderRight
    {
        get => N("border_right");
        set => SetNumber("border_right", value);
    }

    public double BorderBottom
    {
        get => N("border_bottom");
        set => SetNumber("border_bottom", value);
    }

    public double BorderLeft
    {
        get => N("border_left");
        set => SetNumber("border_left", value);
    }

    // ---------------------------------------------------------------- 阴影

    private static readonly string[] ShadowModes = { "system", "custom", "none" };

    /// <summary>候选框阴影：0 系统默认，1 自定义，2 无。</summary>
    public int ShadowModeIndex
    {
        get => Math.Max(0, Array.IndexOf(ShadowModes, T("shadow_mode")));
        set
        {
            if (value is >= 0 and < 3) SetX("shadow_mode", ShadowModes[value]);
        }
    }

    public bool IsCustomShadow => T("shadow_mode") == "custom";

    public string ShadowColor => T("shadow_color");

    /// <summary>大小：阴影比候选框四周多出的宽度。</summary>
    public double ShadowSpread
    {
        get => N("shadow_spread");
        set => SetNumber("shadow_spread", value);
    }

    /// <summary>模糊半径。</summary>
    public double ShadowRadius
    {
        get => N("shadow_radius");
        set => SetNumber("shadow_radius", value);
    }

    public double ShadowOffsetX
    {
        get => N("shadow_offset_x");
        set => SetNumber("shadow_offset_x", value);
    }

    /// <summary>垂直偏移，正值向下。</summary>
    public double ShadowOffsetY
    {
        get => N("shadow_offset_y");
        set => SetNumber("shadow_offset_y", value);
    }

    public bool HighlightShadow
    {
        get => F("highlight_shadow");
        set => SetX("highlight_shadow", value);
    }

    public string HighlightShadowColor => T("highlight_shadow_color");

    public double HighlightShadowSpread
    {
        get => N("highlight_shadow_spread");
        set => SetNumber("highlight_shadow_spread", value);
    }

    public double HighlightShadowRadius
    {
        get => N("highlight_shadow_radius");
        set => SetNumber("highlight_shadow_radius", value);
    }

    public double HighlightShadowOffsetX
    {
        get => N("highlight_shadow_offset_x");
        set => SetNumber("highlight_shadow_offset_x", value);
    }

    public double HighlightShadowOffsetY
    {
        get => N("highlight_shadow_offset_y");
        set => SetNumber("highlight_shadow_offset_y", value);
    }

    // ---------------------------------------------------------------- AI 与推理标识

    /// <summary>是否在候选框右上角显示 ✦ AI / AI… / AI 暂停 状态标识。</summary>
    public bool ShowAiBadge
    {
        get => F("show_ai_badge");
        set => SetX("show_ai_badge", value);
    }

    /// <summary>候选框第一行（输入码与右上角 AI 标识）是否显示；宿主里的组字照常显示。</summary>
    public bool ShowPreedit
    {
        get => F("show_preedit");
        set => SetX("show_preedit", value);
    }

    /// <summary>显示注释打开时，是否显示拼音等文字注释。</summary>
    public bool ShowCommentText
    {
        get => F("show_comment_text");
        set => SetX("show_comment_text", value);
    }

    /// <summary>显示注释打开时，是否显示推理标识 ◇ ◈ ❖。</summary>
    public bool ShowModelBadge
    {
        get => F("show_model_badge");
        set => SetX("show_model_badge", value);
    }

    /// <summary>是否自定义了右上角 AI 状态标识颜色（空字符串表示跟随配色自动选择）。</summary>
    public bool HasCustomAiBadgeColor => T("color_ai_badge").Length > 0 && !(SceneOwnsColors && !F("scene_custom_colors"));

    /// <summary>右上角 AI 状态标识当前实际显示的颜色。</summary>
    public string AiBadgeDisplayColor
    {
        get
        {
            if (HasCustomAiBadgeColor) return T("color_ai_badge");
            return (SceneActive ? CurrentScene?.Colors.Badge : null) ?? Palette.Badge;
        }
    }

    /// <summary>清除自定义的 AI 状态标识颜色，恢复跟随当前配色自动计算。</summary>
    public void ResetAiBadgeColor() => SetX("color_ai_badge", "");

    // ---------------------------------------------------------------- 翻页箭头

    /// <summary>箭头实际显示的颜色：场景自己的序号颜色优先，没设过时同序号。</summary>
    public string PagerDisplayColor
    {
        get
        {
            if (OwnSceneColors() != null && CurrentScene?.Colors.Label is { } scene) return scene;
            string own = T("color_pager");
            return own.Length > 0 ? own : DisplayColors.Label;
        }
    }

    /// <summary>箭头大小，没设过时等于序号字号。</summary>
    public double PagerFontSize
    {
        get => N("pager_font_size") is > 0 and double own ? own : LabelFontSize;
        set => SetNumber("pager_font_size", Math.Clamp(value, 8, 28));
    }

    /// <summary>箭头粗细，没设过时等于序号字重。</summary>
    public double PagerWeight
    {
        get => N("pager_font_weight") is > 0 and double own ? own : LabelWeight;
        set => SetNumber("pager_font_weight", Math.Clamp(Math.Round(value / 50) * 50, 100, 900));
    }

    /// <summary>两个箭头的间距。没设过时排得比 0 还紧一点，显示为 0。</summary>
    public double PagerSpacing
    {
        get => Math.Max(0, N("pager_spacing"));
        set => SetNumber("pager_spacing", Math.Clamp(value, 0, 24));
    }

    public bool HasCustomPager => AppearanceFormat.PagerKeys.Any(k => !Equals(X(k), AppearanceExtras.DefaultOf(k)));

    public void ResetPager()
    {
        bool changed = false;
        foreach (string k in AppearanceFormat.PagerKeys) changed |= SetX(k, AppearanceExtras.DefaultOf(k), save: false);
        if (changed) Changed();
    }

    // ---------------------------------------------------------------- 字重

    /// <summary>候选文字字重（100～900）。</summary>
    public double TextWeight
    {
        get => N("font_weight");
        set => SetNumber("font_weight", Math.Round(value / 50) * 50);
    }

    /// <summary>
    /// 高亮词字重：显示实际用的值（跟随时按“加粗”开关展开）；一拖就成了单独的值。
    /// 同时把旧开关 bold_highlight 设成“是否 ≥ 600”，旧版候选框照样知道要不要加粗。
    /// </summary>
    public double HighlightWeight
    {
        get
        {
            double own = N("highlight_font_weight");
            if (own > 0) return own;
            return BoldHighlight ? Math.Max(600, TextWeight) : TextWeight;
        }
        set
        {
            double w = Math.Clamp(Math.Round(value / 50) * 50, 100, 900);
            bool bold = w >= 600;
            if (BoldHighlight != bold)
            {
                bool wasLoading = _loading;
                _loading = true;   // 两项一起改，只存一次
                BoldHighlight = bold;
                _loading = wasLoading;
            }
            SetNumber("highlight_font_weight", w);
        }
    }

    /// <summary>序号与标志字重：跟随时等于候选文字字重。</summary>
    public double LabelWeight
    {
        get
        {
            double own = N("label_font_weight");
            return own > 0 ? own : TextWeight;
        }
        set => SetNumber("label_font_weight", Math.Clamp(Math.Round(value / 50) * 50, 100, 900));
    }

    /// <summary>标志大小，50%～200%，以注释字号为 100%。</summary>
    public double BadgeScalePercent
    {
        get => Math.Round(N("badge_scale") * 100);
        set => SetNumber("badge_scale", value / 100);
    }

    /// <summary>水平偏移，正值离候选词更远。</summary>
    public double BadgeOffsetX
    {
        get => N("badge_offset_x");
        set => SetNumber("badge_offset_x", value);
    }

    /// <summary>垂直偏移，正值向上。</summary>
    public double BadgeOffsetY
    {
        get => N("badge_offset_y");
        set => SetNumber("badge_offset_y", value);
    }

    /// <summary>选中的这部分文字用哪一组偏移；不是文字时为 null。两种候选文字共用一组，注释带着标记一起动。</summary>
    private static string? OffsetKey(CanvasElement element) => element switch
    {
        CanvasElement.Label => "label_offset",
        CanvasElement.Text or CanvasElement.HighlightText => "text_offset",
        CanvasElement.Comment => "comment_offset",
        _ => null,
    };

    public static bool CanOffset(CanvasElement element) => OffsetKey(element) != null;

    /// <summary>选中部分的平移，向右为正。只动文字，不改变候选框的大小。</summary>
    public double OffsetX
    {
        get => OffsetKey(SelectedElement) is { } k ? N(k + "_x") : 0;
        set { if (OffsetKey(SelectedElement) is { } k) SetNumber(k + "_x", value); }
    }

    /// <summary>向上为正。</summary>
    public double OffsetY
    {
        get => OffsetKey(SelectedElement) is { } k ? N(k + "_y") : 0;
        set { if (OffsetKey(SelectedElement) is { } k) SetNumber(k + "_y", value); }
    }

    public bool OffsetChanged => OffsetX != 0 || OffsetY != 0;

    /// <summary>在画布上拖动：两个方向一起改，只存一次。</summary>
    public void MoveOffset(double x, double y)
    {
        if (!CanChangeTheme || double.IsNaN(x) || double.IsNaN(y) || OffsetKey(SelectedElement) is not { } k) return;
        bool changed = SetNumber(k + "_x", Math.Round(x * 2) / 2, save: false);
        changed |= SetNumber(k + "_y", Math.Round(y * 2) / 2, save: false);
        if (changed) ScheduleSave();
    }

    public void ResetOffset() => MoveOffset(0, 0);
}
