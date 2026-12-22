using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>候选栏预览中的一个候选。颜色是 #RRGGBB，视图里再转成画刷。</summary>
public sealed record PreviewCandidate(
    string IndexText,
    string Word,
    string Comment,
    bool IsFirst,
    double IndexFontSize,
    double WordFontSize,
    double CommentFontSize,
    string Background,
    string IndexColor,
    string WordColor,
    string CommentColor,
    int WordWeight,
    double PaddingX,
    double MinHeight,
    double CornerRadius,
    double BadgeOffsetX = 0,
    double BadgeOffsetY = 0,
    string ShadowColor = "",
    double ShadowOutset = 0,
    double ShadowX = 0,
    double ShadowY = 0,
    double BadgeSide = 12,
    int IndexWeight = 400)
{
    public bool HasComment => Comment.Length > 0;

    /// <summary>AI 标志向上偏移为正，画面坐标向下为正。</summary>
    public double BadgeShiftY => -BadgeOffsetY;

    /// <summary>菱形在 Height=0 的 Canvas 里垂直居中用的顶部坐标。</summary>
    public double BadgeHalfNeg => -BadgeSide * 0.5;
}

public sealed partial class AppearanceViewModel : PageViewModelBase
{
    public const int MinPageSize = 3;
    public const int MaxPageSize = 9;
    public const int DefaultPageSize = 5;

    /// <summary>字体下拉框里代表“不指定字体”的一项。</summary>
    public const string DefaultFontChoice = "默认（霞鹜新晰黑）";

    /// <summary>注释与候选字的字号比例，与候选框（kCommentScale）一致。</summary>
    public const double CommentScale = 0.75;

    private static readonly string[] PreviewWords = { "你好世界", "你好", "拟好", "泥嚎", "你豪", "妮好", "霓虹", "逆行", "泥河" };
    private static readonly string[] PreviewComments = { "◇", "", "", "", "", "", "", "", "" };

    private readonly ISettingsService _service;
    private bool _loading;
    private bool _loaded;
    private CancellationTokenSource? _saveCts;

    public AppearanceViewModel(ISettingsService service, IFeedbackService feedback, IBusyService busy)
        : base(feedback, busy)
    {
        _service = service;
        RebuildPreview();
    }

    // ---------------------------------------------------------------- 候选栏

    /// <summary>"horizontal" 或 "vertical"。</summary>
    [ObservableProperty]
    private string _layout = "horizontal";

    /// <summary>数值框的原始输入，用户清空时可能为 NaN；保存与预览使用 <see cref="EffectivePageSize"/>。</summary>
    [ObservableProperty]
    private double _pageSizeInput = DefaultPageSize;

    [ObservableProperty]
    private bool _showComment = true;

    [ObservableProperty]
    private bool _showPagination = true;

    // ---------------------------------------------------------------- 字体

    /// <summary>空串表示默认字体（内置霞鹜新晰黑）。</summary>
    [ObservableProperty]
    private string _fontFamily = "";

    [ObservableProperty]
    private double _fontSize = 16;

    [ObservableProperty]
    private double _labelFontSize = 16;

    [ObservableProperty]
    private bool _boldHighlight;

    // ---------------------------------------------------------------- 配色

    /// <summary>"system"、"light"、"dark" 或 "custom"。</summary>
    [ObservableProperty]
    private string _theme = "system";

    /// <summary>自定义配色。只在 <see cref="Theme"/> 为 custom 时生效，切走再切回来还在。</summary>
    private AppearanceColors _customColors = AppearanceColors.Light;

    /// <summary>设置程序当前是否深色，“跟随系统”时预览和色块据此取内置配色。由页面设置。</summary>
    [ObservableProperty]
    private bool _systemIsDark;

    // ---------------------------------------------------------------- 尺寸与间距

    [ObservableProperty]
    private double _cornerRadius = 6;

    [ObservableProperty]
    private double _itemHeight = 24;

    [ObservableProperty]
    private double _itemPaddingX = 8;

    [ObservableProperty]
    private double _itemSpacing = 6;

    [ObservableProperty]
    private double _panelPaddingX = 8;

    [ObservableProperty]
    private double _panelPaddingY = 7;

    // ---------------------------------------------------------------- 预览

    /// <summary>
    /// 预览候选。每次整体替换成新列表，不在原集合上 Clear/Add：拖动字号滑块时
    /// 会连续重建，逐条增删的集合通知曾让 ItemsRepeater 越界崩溃（E_BOUNDS）。
    /// </summary>
    [ObservableProperty]
    private IReadOnlyList<PreviewCandidate> _previewCandidates = Array.Empty<PreviewCandidate>();

    [ObservableProperty]
    private AppearancePalette _palette = AppearancePalette.Builtin(false);

    public bool IsVerticalLayout => Layout == "vertical";

    public bool IsCustomTheme => Theme == "custom";

    public double PreviewSpacing => ItemSpacing;

    /// <summary>预览里输入码一行与候选文字左对齐：缩进半个候选留白。</summary>
    public double PreviewTextInset => ItemPaddingX / 2;

    /// <summary>预览里显示翻页箭头（示例里总有下一页）。</summary>
    public bool PreviewShowPager => ShowPagination;

    public string FontSizeText => $"{(int)FontSize} pt";
    public string LabelFontSizeText => $"{(int)LabelFontSize} pt";
    public string CornerRadiusText => $"{(int)CornerRadius} px";
    public string ItemHeightText => $"{(int)ItemHeight} px";
    public string ItemPaddingXText => $"{(int)ItemPaddingX} px";
    public string ItemSpacingText => $"{(int)ItemSpacing} px";
    public string PanelPaddingXText => $"{(int)PanelPaddingX} px";
    public string PanelPaddingYText => $"{(int)PanelPaddingY} px";

    public int EffectivePageSize =>
        (int)Math.Clamp(double.IsNaN(PageSizeInput) ? DefaultPageSize : PageSizeInput, MinPageSize, MaxPageSize);

    /// <summary>布局下拉框的索引：0 横排，1 竖排。</summary>
    public int LayoutIndex
    {
        get => IsVerticalLayout ? 1 : 0;
        set
        {
            if (value < 0) return;
            Layout = value == 1 ? "vertical" : "horizontal";
        }
    }

    /// <summary>配色下拉框的索引：0 跟随系统，1 浅色，2 深色，3 自定义。</summary>
    public int ThemeIndex
    {
        get => Theme switch { "light" => 1, "dark" => 2, "custom" => 3, _ => 0 };
        set
        {
            if (value < 0) return;
            Theme = value switch { 1 => "light", 2 => "dark", 3 => "custom", _ => "system" };
        }
    }

    // ---------------------------------------------------------------- 字体列表

    /// <summary>字体下拉框的选项：第一项是默认字体，用户选过但系统里没有的字体也列出来。</summary>
    [ObservableProperty]
    private IReadOnlyList<string> _fontChoices = new[] { DefaultFontChoice };

    private IReadOnlyList<string> _installedFonts = Array.Empty<string>();

    /// <summary>页面打开时传入系统里的字体。</summary>
    public void SetInstalledFonts(IEnumerable<string> fonts)
    {
        _installedFonts = fonts.Where(f => !string.IsNullOrWhiteSpace(f))
            .Distinct(StringComparer.OrdinalIgnoreCase)
            .OrderBy(f => f, StringComparer.CurrentCulture)
            .ToList();
        RebuildFontChoices();
    }

    private void RebuildFontChoices()
    {
        var list = new List<string> { DefaultFontChoice };
        if (FontFamily.Length > 0 && !_installedFonts.Contains(FontFamily, StringComparer.OrdinalIgnoreCase))
        {
            list.Add(FontFamily);
        }
        list.AddRange(_installedFonts);
        FontChoices = list;
        OnPropertyChanged(nameof(SelectedFontChoice));
    }

    public string SelectedFontChoice
    {
        get => FontFamily.Length == 0 ? DefaultFontChoice : FontFamily;
        set
        {
            if (value == null) return;   // 下拉框换列表时会短暂给 null
            FontFamily = value == DefaultFontChoice ? "" : value;
        }
    }

    // ---------------------------------------------------------------- 颜色

    /// <summary>色块显示的颜色：自定义时是自定义配色，否则是当前生效的内置配色。</summary>
    public AppearanceColors DisplayColors => OwnSceneColors() ?? UserColors;

    private AppearanceColors UserColors => IsCustomTheme ? _customColors : BuiltinColors();

    private AppearanceColors BuiltinColors() => ResolvedDark() ? AppearanceColors.Dark : AppearanceColors.Light;

    private bool ResolvedDark() => Theme switch
    {
        "dark" => true,
        "light" => false,
        _ => SystemIsDark,
    };

    /// <summary>
    /// 改一种颜色。还不是自定义配色时先切到自定义，其余颜色沿用当前看到的配色，
    /// 与 Mac 一样改了就生效。颜色没变时什么也不做（打开取色器时会回填一次当前值）。
    /// </summary>
    public void SetColor(string key, string hex)
    {
        string? norm = AppearanceHex.Normalize(hex);
        if (norm == null) return;
        if (AppearanceSchema.Find(key) is { Kind: AppearanceKind.Color })
        {
            if (key == "color_ai_badge")
            {
                if (norm == AiBadgeDisplayColor) return;
                AdoptSceneColors();
            }
            SetX(key, norm);
            return;
        }
        AppearanceColors current = DisplayColors;
        AppearanceColors next = key switch
        {
            "panel_bg" => current with { PanelBackground = norm },
            "highlight_bg" => current with { HighlightBackground = norm },
            "text" => current with { Text = norm },
            "highlight_text" => current with { HighlightText = norm },
            "label" => current with { Label = norm },
            "comment" => current with { Comment = norm },
            _ => current,
        };
        if (next == current) return;
        AdoptSceneColors();
        _customColors = next;
        if (!IsCustomTheme)
        {
            Theme = "custom";   // 触发预览重建和保存
            return;
        }
        OnColorsChanged();
        ScheduleSave();
    }

    /// <summary>当前颜色：六种候选栏颜色用短键，其余（描边、阴影、蒙版）用外观文件的键名。</summary>
    public string GetColor(string key) => key switch
    {
        "panel_bg" => DisplayColors.PanelBackground,
        "highlight_bg" => DisplayColors.HighlightBackground,
        "text" => DisplayColors.Text,
        "highlight_text" => DisplayColors.HighlightText,
        "label" => DisplayColors.Label,
        "comment" => DisplayColors.Comment,
        _ => AppearanceSchema.Find(key) is { Kind: AppearanceKind.Color } ? T(key) : "#000000",
    };

    private void OnColorsChanged()
    {
        OnPropertyChanged(nameof(DisplayColors));
        RebuildPreview();
    }

    // ---------------------------------------------------------------- 预设

    public IReadOnlyList<AppearancePreset> Presets => AppearancePreset.All;

    [RelayCommand]
    private void ApplyPreset(AppearancePreset? preset)
    {
        if (preset == null) return;
        // 一次改完再保存一次，不让中间状态各存一遍。
        bool wasLoading = _loading;
        _loading = true;
        try
        {
            _customColors = preset.Colors;
            Theme = preset.Theme;
            CornerRadius = preset.CornerRadius;
            ItemHeight = preset.ItemHeight;
            ItemPaddingX = preset.ItemPaddingX;
            ItemSpacing = preset.ItemSpacing;
            PanelPaddingX = preset.PanelPaddingX;
            PanelPaddingY = preset.PanelPaddingY;
            ShowPagination = preset.ShowPagination;
            BoldHighlight = preset.BoldHighlight;
            SetX("highlight_font_weight", 0.0, save: false);   // 预设只管加不加粗：高亮字重回到跟随
        }
        finally
        {
            _loading = wasLoading;
        }
        if (SceneOwnsColors)
        {
            SetX("scene_custom_colors", false, save: false);
            SetX("scene_theme", "", save: false);   // 场景会盖住预设的配色
        }
        OnColorsChanged();
        ScheduleSave();
    }

    // ---------------------------------------------------------------- 变更通知

    partial void OnLayoutChanged(string value)
    {
        OnPropertyChanged(nameof(IsVerticalLayout));
        OnPropertyChanged(nameof(LayoutIndex));
        OnPropertyChanged(nameof(CandidateBarSummary));
        Changed();
    }

    partial void OnThemeChanged(string value)
    {
        OnPropertyChanged(nameof(ThemeIndex));
        OnPropertyChanged(nameof(IsCustomTheme));
        OnPropertyChanged(nameof(DisplayColors));
        Changed();
    }

    partial void OnSystemIsDarkChanged(bool value)
    {
        OnPropertyChanged(nameof(DisplayColors));
        RebuildPreview();   // 只影响预览，不保存
    }

    partial void OnFontFamilyChanged(string value)
    {
        OnPropertyChanged(nameof(SelectedFontChoice));
        OnPropertyChanged(nameof(FontSummary));
        Changed();
    }

    partial void OnFontSizeChanged(double value)
    {
        OnPropertyChanged(nameof(FontSizeText));
        Changed();
    }

    partial void OnLabelFontSizeChanged(double value)
    {
        OnPropertyChanged(nameof(LabelFontSizeText));
        Changed();
    }

    partial void OnBoldHighlightChanged(bool value)
    {
        OnPropertyChanged(nameof(HighlightWeight));
        Changed();
    }

    partial void OnPageSizeInputChanged(double value)
    {
        OnPropertyChanged(nameof(EffectivePageSize));
        OnPropertyChanged(nameof(CandidateBarSummary));
        Changed();
    }

    partial void OnShowCommentChanged(bool value) => Changed();

    partial void OnShowPaginationChanged(bool value)
    {
        OnPropertyChanged(nameof(PreviewShowPager));
        Changed();
    }

    partial void OnCornerRadiusChanged(double value)
    {
        OnPropertyChanged(nameof(CornerRadiusText));
        Changed();
    }

    partial void OnItemHeightChanged(double value)
    {
        OnPropertyChanged(nameof(ItemHeightText));
        Changed();
    }

    partial void OnItemPaddingXChanged(double value)
    {
        OnPropertyChanged(nameof(ItemPaddingXText));
        OnPropertyChanged(nameof(PreviewTextInset));
        Changed();
    }

    partial void OnItemSpacingChanged(double value)
    {
        OnPropertyChanged(nameof(ItemSpacingText));
        OnPropertyChanged(nameof(PreviewSpacing));
        Changed();
    }

    partial void OnPanelPaddingXChanged(double value)
    {
        OnPropertyChanged(nameof(PanelPaddingXText));
        Changed();
    }

    partial void OnPanelPaddingYChanged(double value)
    {
        OnPropertyChanged(nameof(PanelPaddingYText));
        Changed();
    }

    private void Changed()
    {
        RebuildPreview();
        ScheduleSave();
    }

    // ---------------------------------------------------------------- 读写

    /// <summary>当前设置对应的保存载荷。</summary>
    public AppearanceSettings ToSettings() =>
        new(Layout, FontSize, EffectivePageSize, ShowComment, Theme)
        {
            FontFamily = FontFamily,
            LabelFontSize = LabelFontSize,
            BoldHighlight = BoldHighlight,
            Colors = _customColors,
            CornerRadius = (int)Math.Round(CornerRadius),
            ItemHeight = (int)Math.Round(ItemHeight),
            ItemPaddingX = (int)Math.Round(ItemPaddingX),
            ItemSpacing = (int)Math.Round(ItemSpacing),
            PanelPaddingX = (int)Math.Round(PanelPaddingX),
            PanelPaddingY = (int)Math.Round(PanelPaddingY),
            ShowPagination = ShowPagination,
            Extras = AppearanceExtras.From(_x),
        };

    protected override async Task OnActivateAsync(CancellationToken cancellationToken)
    {
        Task<string> userDir = ReadUserDirAsync();
        AppearanceSettings? s = await _service.ReadAppearanceAsync();
        _userDir = await userDir;
        if (s == null || cancellationToken.IsCancellationRequested) return;
        ApplySettings(s);
        _loaded = true;
        if (CurrentLook() != _settled) ResetHistory();   // 切走再切回来，外观没变就保留撤销记录
        PruneModels();
    }

    /// <summary>把一份外观整体换进来（读取、开关装饰、导入外观包、恢复上一次的外观），不触发保存。</summary>
    private void ApplySettings(AppearanceSettings s)
    {
        _loading = true;
        try
        {
            Layout = s.Layout;
            FontSize = s.FontSize;
            PageSizeInput = s.PageSize;
            ShowComment = s.ShowComment;
            _customColors = s.Colors;
            Theme = s.Theme;
            FontFamily = s.FontFamily;
            LabelFontSize = s.LabelFontSize;
            BoldHighlight = s.BoldHighlight;
            CornerRadius = s.CornerRadius;
            ItemHeight = s.ItemHeight;
            ItemPaddingX = s.ItemPaddingX;
            ItemSpacing = s.ItemSpacing;
            PanelPaddingX = s.PanelPaddingX;
            PanelPaddingY = s.PanelPaddingY;
            ShowPagination = s.ShowPagination;
            _x = new Dictionary<string, object>(s.Extras.Values);
        }
        finally
        {
            _loading = false;
        }
        RebuildFontChoices();
        SyncScene(reload: true);
        RebuildSceneChoices();
        OnPropertyChanged(nameof(DisplayColors));
        NotifyAllExtras();
    }

    /// <summary>改动后等待多久再保存。连续拖动滑块时只在停下后写一次。</summary>
    public TimeSpan SaveDelay { get; set; } = TimeSpan.FromMilliseconds(300);

    /// <summary>最近一次排队的自动保存（测试用来等待它完成）。</summary>
    public Task PendingSave { get; private set; } = Task.CompletedTask;

    /// <summary>
    /// 外观改动即时生效：每次改动重新计时，停下 <see cref="SaveDelay"/> 后保存一次。
    /// 只有读到服务端的值之后才开始保存，避免用默认值覆盖用户已有的设置。
    /// </summary>
    private void ScheduleSave()
    {
        if (_loading || !_loaded) return;
        NoteEdit();
        QueueSave();
    }

    private void QueueSave()
    {
        _saveCts?.Cancel();
        _saveCts?.Dispose();
        var cts = new CancellationTokenSource();
        _saveCts = cts;
        PendingSave = SaveAfterDelayAsync(cts.Token);
    }

    private async Task SaveAfterDelayAsync(CancellationToken cancellationToken)
    {
        try
        {
            await Task.Delay(SaveDelay, cancellationToken);
        }
        catch (OperationCanceledException)
        {
            return;
        }
        SettleEdit();
        // 一次只发一个保存；排队时又有新改动就让给新的那次（它取的是最新值）。
        await _saveGate.WaitAsync();
        try
        {
            if (cancellationToken.IsCancellationRequested) return;
            await GuardedAsync(async () =>
            {
                var (ok, error) = await SaveLookAsync(ToSettings());
                if (!ok)
                {
                    Feedback.Show(FeedbackSeverity.Error, "外观没有保存", error ?? "未知错误");
                }
            });
        }
        finally
        {
            _saveGate.Release();
        }
    }

    private readonly SemaphoreSlim _saveGate = new(1, 1);

    /// <summary>取消排队中的自动保存并在保存锁内提交外观，防止与并发自动保存交错（C2）。</summary>
    private async Task<(bool Ok, string? Error)> SaveUnderGateAsync(AppearanceSettings settings)
    {
        _saveCts?.Cancel();
        await _saveGate.WaitAsync();
        try
        {
            return await SaveLookAsync(settings);
        }
        finally
        {
            _saveGate.Release();
        }
    }

    private void RebuildPreview()
    {
        if (_loading) return;
        Decor = BuildDecorPreview();
        PanelLook = BuildPanelLook();
        double badgeScale = N("badge_scale");
        // 与候选框 candidate_window.cpp 的 kMarkerSide = 0.74 一致：side = font_size * 0.74 * badge_scale
        double badgeSide = Math.Round(FontSize * 0.74 * badgeScale, 2);
        bool highlightShadow = F("highlight_shadow");
        string highlightShadowColor = highlightShadow ? HalfAlpha(T("highlight_shadow_color")) : "";
        double highlightOutset = N("highlight_shadow_spread") + N("highlight_shadow_radius") / 2;

        AppearancePalette pal = IsCustomTheme
            ? AppearancePalette.Custom(_customColors)
            : AppearancePalette.Builtin(ResolvedDark());
        Palette = pal;
        OnPropertyChanged(nameof(AiBadgeDisplayColor));

        double fontSize = FontSize;
        int count = EffectivePageSize;
        var list = new List<PreviewCandidate>(count);
        for (int i = 0; i < count && i < PreviewWords.Length; i++)
        {
            bool first = i == 0;
            // 预览里的注释只有推理标识 ◇
            string comment = ShowComment && ShowModelBadge ? PreviewComments[i] : "";
            list.Add(new PreviewCandidate(
                IndexText: $"{i + 1}.",
                Word: PreviewWords[i],
                Comment: comment,
                IsFirst: first,
                IndexFontSize: LabelFontSize,
                WordFontSize: fontSize,
                CommentFontSize: fontSize * CommentScale * badgeScale,
                Background: first ? pal.HighlightBackground : "",
                IndexColor: first ? pal.HighlightText : pal.Label,
                WordColor: first ? pal.HighlightText : pal.Text,
                // ◇ 标志：内置配色与候选字同色，自定义配色用注释色（与候选框一致）
                CommentColor: first ? pal.HighlightText : (IsCustomTheme ? pal.Comment : pal.Text),
                WordWeight: (int)(first ? HighlightWeight : TextWeight),
                IndexWeight: (int)LabelWeight,
                PaddingX: ItemPaddingX / 2,
                MinHeight: ItemHeight,
                CornerRadius: CornerRadius,
                BadgeOffsetX: N("badge_offset_x"),
                BadgeOffsetY: N("badge_offset_y"),
                ShadowColor: first ? highlightShadowColor : "",
                ShadowOutset: highlightOutset,
                ShadowX: N("highlight_shadow_offset_x"),
                ShadowY: N("highlight_shadow_offset_y"),
                BadgeSide: badgeSide));
        }
        PreviewCandidates = list;
    }
}
