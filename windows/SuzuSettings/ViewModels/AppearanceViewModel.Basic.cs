using CommunityToolkit.Mvvm.ComponentModel;

namespace SuzuSettings.ViewModels;

/// <summary>
/// 预览里候选框本身的描边和阴影，与候选框（CandidateWindow::Paint）的取法相同：有自定义描边时画描边；
/// 没有描边且阴影为系统默认时画一圈配色里的细边框。偏移为正时阴影向右、向下。
/// </summary>
public sealed record PanelLook(
    string BorderColor, double Top, double Right, double Bottom, double Left, bool PaletteBorder,
    string ShadowColor, double ShadowSpread, double ShadowRadius, double ShadowX, double ShadowY, bool SystemShadow)
{
    public static readonly PanelLook None = new("", 0, 0, 0, 0, true, "", 0, 0, 0, 0, true);

    public bool HasBorder => Math.Max(Math.Max(Top, Right), Math.Max(Bottom, Left)) > 0;

    public bool HasCustomShadow => ShadowColor.Length > 0;
}

/// <summary>外观页“基础样式”的描边、阴影和 AI 标志（Mac 的 AppearanceView、AppearanceShadowSections）。</summary>
public sealed partial class AppearanceViewModel
{
    // ---------------------------------------------------------------- 描边

    public string BorderColor => T("border_color");

    /// <summary>四边分别设置。打开时四边都取当前粗细，关闭时统一粗细取四边最大值（与 Mac 相同）。</summary>
    public bool BorderPerSide
    {
        get => F("border_per_side");
        set
        {
            if (value == BorderPerSide) return;
            if (value)
            {
                double w = N("border_width");
                foreach (string side in BorderSides) SetX(side, w, save: false);
            }
            else
            {
                SetX("border_width", BorderSides.Max(N), save: false);
            }
            SetX("border_per_side", value);
        }
    }

    public bool BorderUniform => !BorderPerSide;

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

    /// <summary>标志大小，50%～200%，以注释字号为 100%。</summary>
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

    // ---------------------------------------------------------------- 预览

    [ObservableProperty]
    private PanelLook _panelLook = PanelLook.None;

    private PanelLook BuildPanelLook()
    {
        bool perSide = F("border_per_side");
        double w = N("border_width");
        double top = perSide ? N("border_top") : w, right = perSide ? N("border_right") : w;
        double bottom = perSide ? N("border_bottom") : w, left = perSide ? N("border_left") : w;
        string mode = T("shadow_mode");
        bool hasBorder = Math.Max(Math.Max(top, right), Math.Max(bottom, left)) > 0;
        string shadow = mode == "custom" && HasAlpha(T("shadow_color")) ? T("shadow_color") : "";
        return new PanelLook(
            T("border_color"), top, right, bottom, left, !hasBorder && mode != "custom" && mode != "none",
            shadow, N("shadow_spread"), N("shadow_radius"), N("shadow_offset_x"), N("shadow_offset_y"),
            mode != "custom" && mode != "none");
    }

    /// <summary>#RRGGBBAA 的 AA 为 00 时阴影不画（候选框也这样判断）。</summary>
    private static bool HasAlpha(string hex) =>
        hex.Length > 0 && !(hex.Length == 9 && hex.EndsWith("00", StringComparison.Ordinal));
}
