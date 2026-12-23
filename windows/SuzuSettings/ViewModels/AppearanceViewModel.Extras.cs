using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>
/// 外观页：AppearanceSettings 里没有单独列出的字段（描边、阴影、AI 标志、个性装饰、另一套基础样式）。
/// 值存在 _x（只存与默认值不同的项，与 AppearanceExtras 相同），键名见 AppearanceSchema。
/// </summary>
public sealed partial class AppearanceViewModel
{
    private Dictionary<string, object> _x = new();

    private object X(string key) => _x.TryGetValue(key, out object? v) ? v : AppearanceExtras.DefaultOf(key);
    private double N(string key) => X(key) is double d ? d : 0;
    private bool F(string key) => X(key) is true;
    private string T(string key) => X(key) as string ?? "";

    /// <summary>改一项：按字段范围收好，没变时什么也不做。save 为 false 时只改内存（由调用方一并保存）。</summary>
    private bool SetX(string key, object value, bool save = true)
    {
        AppearanceKey? k = AppearanceSchema.Find(key);
        object v = k != null ? AppearanceSchema.Coerce(k, value) : value;
        if (Equals(X(key), v)) return false;
        if (Equals(AppearanceExtras.DefaultOf(key), v)) _x.Remove(key);
        else _x[key] = v;
        NotifyKey(key);
        if (save) Changed();
        else RebuildPreview();
        return true;
    }

    private bool SetNumber(string key, double value, bool save = true) =>
        !double.IsNaN(value) && SetX(key, value, save);

    /// <summary>某个键变了，通知界面上读它的属性和各组摘要。</summary>
    private void NotifyKey(string key)
    {
        if (_loading) return;
        if (KeyProperties.TryGetValue(key, out string[]? names))
        {
            foreach (string name in names) OnPropertyChanged(name);
        }
        if (key is "scene_theme" or "scene_custom_colors") NotifyScene();
        if (key.StartsWith("border_", StringComparison.Ordinal))
        {
            _panelStroke?.Refresh();
            OnPropertyChanged(nameof(BorderSummary));
        }
        else if (key.StartsWith("highlight_border_", StringComparison.Ordinal))
        {
            _highlightStroke?.Refresh();
            OnPropertyChanged(nameof(HighlightBorderSummary));
        }
        if (key.StartsWith("frame_piece_", StringComparison.Ordinal))
        {
            NotifyPieces(cellsChanged: true);
        }
        else if (key.StartsWith("frame_part_", StringComparison.Ordinal))
        {
            // 拖动分块偏移、缩放等参数时，九宫格缩略图没变，不通知 PieceCells 重建（C9）
            NotifyPieces(cellsChanged: false);
        }
        NotifySummaries();
        OnPropertyChanged(nameof(HasMotionSettings));
        OnPropertyChanged(nameof(NoMotionSettings));
    }

    /// <summary>整体换了一份外观：所有绑定都重读。</summary>
    private void NotifyAllExtras()
    {
        if (_selectedPiece == null || !HasPieceImage(_selectedPiece)) _selectedPiece = FirstPieceWithImage();
        OnPropertyChanged(string.Empty);
        _panelStroke?.Refresh();
        _highlightStroke?.Refresh();
        _sceneStroke?.Refresh();
        RebuildPreview();
    }

    private void NotifySummaries()
    {
        OnPropertyChanged(nameof(FontSummary));
        OnPropertyChanged(nameof(SceneSummary));
        OnPropertyChanged(nameof(BackgroundSummary));
        OnPropertyChanged(nameof(WidgetSummary));
        OnPropertyChanged(nameof(FrameSummary));
    }

    private static readonly Dictionary<string, string[]> KeyProperties = new()
    {
        ["scene_theme"] = new[] { nameof(SceneIndex) },
        ["scene_light"] = new[] { nameof(SceneLightPercent) },
        ["scene_shadow"] = new[] { nameof(SceneShadowPercent) },
        ["scene_speed"] = new[] { nameof(SceneSpeedPercent) },
        ["border_color"] = new[] { nameof(BorderColor) },
        ["border_width"] = new[] { nameof(BorderWidth), nameof(BorderSummary) },
        ["border_per_side"] = new[] { nameof(BorderPerSide), nameof(BorderUniform), nameof(BorderSummary) },
        ["border_segmented"] = new[] { nameof(BorderPerSide), nameof(BorderUniform), nameof(BorderSummary) },
        ["highlight_border_color"] = new[] { nameof(HighlightBorderColor) },
        ["highlight_border_width"] = new[] { nameof(HighlightBorderWidth) },
        ["highlight_border_segmented"] = new[] { nameof(HighlightBorderUniform) },
        ["border_top"] = new[] { nameof(BorderTop), nameof(BorderSummary) },
        ["border_right"] = new[] { nameof(BorderRight), nameof(BorderSummary) },
        ["border_bottom"] = new[] { nameof(BorderBottom), nameof(BorderSummary) },
        ["border_left"] = new[] { nameof(BorderLeft), nameof(BorderSummary) },
        ["shadow_mode"] = new[] { nameof(ShadowModeIndex), nameof(IsCustomShadow), nameof(ShadowSummary) },
        ["shadow_color"] = new[] { nameof(ShadowColor) },
        ["shadow_spread"] = new[] { nameof(ShadowSpread) },
        ["shadow_radius"] = new[] { nameof(ShadowRadius) },
        ["shadow_offset_x"] = new[] { nameof(ShadowOffsetX) },
        ["shadow_offset_y"] = new[] { nameof(ShadowOffsetY) },
        ["highlight_shadow"] = new[] { nameof(HighlightShadow), nameof(HighlightShadowSummary) },
        ["highlight_shadow_color"] = new[] { nameof(HighlightShadowColor) },
        ["highlight_shadow_spread"] = new[] { nameof(HighlightShadowSpread) },
        ["highlight_shadow_radius"] = new[] { nameof(HighlightShadowRadius) },
        ["highlight_shadow_offset_x"] = new[] { nameof(HighlightShadowOffsetX) },
        ["highlight_shadow_offset_y"] = new[] { nameof(HighlightShadowOffsetY) },
        ["show_ai_badge"] = new[] { nameof(ShowAiBadge) },
        ["show_preedit"] = new[] { nameof(ShowPreedit) },
        ["show_comment_text"] = new[] { nameof(ShowCommentText) },
        ["show_model_badge"] = new[] { nameof(ShowModelBadge) },
        ["color_ai_badge"] = new[] { nameof(AiBadgeDisplayColor), nameof(HasCustomAiBadgeColor) },
        ["badge_scale"] = new[] { nameof(BadgeScalePercent) },
        ["font_weight"] = new[] { nameof(TextWeight), nameof(HighlightWeight), nameof(LabelWeight), nameof(PagerWeight) },
        ["highlight_font_weight"] = new[] { nameof(HighlightWeight) },
        ["label_font_weight"] = new[] { nameof(LabelWeight), nameof(PagerWeight) },
        ["color_pager"] = new[] { nameof(PagerDisplayColor), nameof(HasCustomPager) },
        ["pager_font_size"] = new[] { nameof(PagerFontSize), nameof(HasCustomPager) },
        ["pager_font_weight"] = new[] { nameof(PagerWeight), nameof(HasCustomPager) },
        ["pager_spacing"] = new[] { nameof(PagerSpacing), nameof(HasCustomPager) },
        ["badge_offset_x"] = new[] { nameof(BadgeOffsetX) },
        ["badge_offset_y"] = new[] { nameof(BadgeOffsetY) },
        ["label_offset_x"] = new[] { nameof(OffsetX), nameof(OffsetChanged) },
        ["label_offset_y"] = new[] { nameof(OffsetY), nameof(OffsetChanged) },
        ["text_offset_x"] = new[] { nameof(OffsetX), nameof(OffsetChanged) },
        ["text_offset_y"] = new[] { nameof(OffsetY), nameof(OffsetChanged) },
        ["comment_offset_x"] = new[] { nameof(OffsetX), nameof(OffsetChanged) },
        ["comment_offset_y"] = new[] { nameof(OffsetY), nameof(OffsetChanged) },
        ["decorations_enabled"] = new[] { nameof(DecorationsEnabled), nameof(DecorationLocked), nameof(DecorationEditable) },
        ["background_image"] = new[] { nameof(HasBackground), nameof(BackgroundInfo) },
        ["background_source"] = new[] { nameof(HasBackgroundSource) },
        ["background_fit"] = new[]
        {
            nameof(BackgroundFitIndex), nameof(ShowBackgroundAlign), nameof(BackgroundScroll), nameof(ShowScrollSpeed),
        },
        ["background_align"] = new[] { nameof(BackgroundAlignIndex) },
        ["background_repeat"] = new[] { nameof(BackgroundRepeatIndex) },
        ["background_scroll"] = new[] { nameof(BackgroundScroll), nameof(ShowBackgroundAlign), nameof(ShowScrollSpeed) },
        ["background_scroll_speed"] = new[] { nameof(BackgroundScrollSpeed) },
        ["background_mask_color"] = new[] { nameof(BackgroundMaskColor) },
        ["background_mask_opacity"] = new[] { nameof(BackgroundMaskPercent) },
        ["background_restore_pixels"] = new[] { nameof(BackgroundRestorePixels) },
        ["background_pixelated"] = new[] { nameof(BackgroundInfo) },
        ["widget_image"] = new[] { nameof(HasWidget), nameof(WidgetInfo) },
        ["widget_source"] = new[] { nameof(HasWidget), nameof(HasWidgetSource) },
        ["widget_remove_background"] = new[] { nameof(WidgetRemoveBackground) },
        ["widget_restore_pixels"] = new[] { nameof(WidgetRestorePixels) },
        ["widget_pixelated"] = new[] { nameof(WidgetInfo) },
        ["widget_size"] = new[] { nameof(WidgetScalePercent) },
        ["widget_anchor"] = new[] { nameof(WidgetAnchorIndex) },
        ["widget_flipped"] = new[] { nameof(WidgetFlipped) },
        ["widget_x"] = new[] { nameof(WidgetX) },
        ["widget_y"] = new[] { nameof(WidgetY) },
        ["frame_mode"] = new[] { nameof(FrameModeIndex), nameof(IsFrameWhole), nameof(IsFramePieces), nameof(ShowFrameControls) },
        ["frame_image"] = new[] { nameof(HasFrameImage), nameof(ShowFrameControls) },
        ["frame_source"] = new[] { nameof(HasFrameSource) },
        ["frame_remove_background"] = new[] { nameof(FrameRemoveBackground) },
        ["frame_restore_pixels"] = new[] { nameof(FrameRestorePixels) },
        ["frame_pixelated"] = new[]
        {
            nameof(FramePixelated), nameof(FrameNotPixelated), nameof(FrameInfo), nameof(FrameScalePercent), nameof(FrameScaleTimes),
        },
        ["frame_slice_top"] = new[] { nameof(FrameSliceTop) },
        ["frame_slice_right"] = new[] { nameof(FrameSliceRight) },
        ["frame_slice_bottom"] = new[] { nameof(FrameSliceBottom) },
        ["frame_slice_left"] = new[] { nameof(FrameSliceLeft) },
        ["frame_edge"] = new[] { nameof(FrameEdgeIndex) },
        ["frame_scale"] = new[] { nameof(FrameScalePercent), nameof(FrameScaleTimes) },
    };

    // ---------------------------------------------------------------- 个性装饰开关

    /// <summary>
    /// 启用个性装饰。开关时换成另一种状态下的那套基础样式（AppearanceFormat.SetDecorations，与 Mac 相同），
    /// 图片和装饰参数保留。
    /// </summary>
    public bool DecorationsEnabled
    {
        get => F("decorations_enabled");
        set
        {
            if (value == DecorationsEnabled) return;
            if (SkinBusy || !_loaded)
            {
                OnPropertyChanged();   // 开关弹回去
                return;
            }
            ApplySettings(AppearanceFormat.SetDecorations(ToSettings(), value));
            ScheduleSave();
        }
    }

    /// <summary>个性装饰页的设置项是否锁住：装饰关闭或正在处理图片时。</summary>
    public bool DecorationLocked => !DecorationsEnabled || SkinBusy;
    public bool DecorationEditable => !DecorationLocked;

    /// <summary>正在导入、处理图片或外观包。</summary>
    [CommunityToolkit.Mvvm.ComponentModel.ObservableProperty]
    private bool _skinBusy;

    partial void OnSkinBusyChanged(bool value)
    {
        OnPropertyChanged(nameof(DecorationLocked));
        OnPropertyChanged(nameof(DecorationEditable));
        OnPropertyChanged(nameof(CanChangeTheme));
        OnPropertyChanged(nameof(SceneEditable));
        NotifyHistory();
    }

    /// <summary>外观菜单、星夜初雪和装饰开关可用：已读到外观且没有在处理图片。</summary>
    public bool CanChangeTheme => !SkinBusy;

    // ---------------------------------------------------------------- 分组摘要（收起时显示在标题行右侧）

    public string FontSummary => FontFamily.Length == 0 ? "系统默认" : FontFamily;

    public string BackgroundSummary => SetSummary(T("background_image"));

    public string WidgetSummary => SetSummary(T("widget_image").Length > 0 ? T("widget_image") : T("widget_source"));

    public string FrameSummary => IsFramePieces ? $"分块拼接，{PieceCount} / 8" : SetSummary(T("frame_image"));

    private static string SetSummary(string name) => name.Length == 0 ? "未设置" : "已设置";

    /// <summary>候选栏一组的摘要（Windows 独有的分组）。</summary>
    public string CandidateBarSummary => $"{(IsVerticalLayout ? "竖排" : "横排")}，每页 {EffectivePageSize} 个";
}
