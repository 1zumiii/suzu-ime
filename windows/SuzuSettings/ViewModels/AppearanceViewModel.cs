using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

public sealed partial class AppearanceViewModel : PageViewModelBase
{
    public const int MinPageSize = 3;
    public const int MaxPageSize = 9;
    public const int DefaultPageSize = 5;

    /// <summary>字体下拉框里代表“不指定字体”的一项。</summary>
    public const string DefaultFontChoice = "默认（霞鹜新晰黑）";

    /// <summary>内置字体的字族名，与候选窗的 kBundledFamily 相同。</summary>
    private const string BundledFont = "LXGW Neo XiHei";

    /// <summary>内置的像素字体，与候选窗的 LoadPixelFonts 相同。</summary>
    private static readonly string[] PixelFonts = { "Fusion Pixel 10px Prop zh-Hans", "Fusion Pixel 12px Prop zh-Hans" };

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

    [ObservableProperty]
    private AppearancePalette _palette = AppearancePalette.Builtin(false);

    public bool IsVerticalLayout => Layout == "vertical";

    public bool IsCustomTheme => Theme == "custom";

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
        _installedFonts = fonts.Concat(PixelFonts).Where(f => !string.IsNullOrWhiteSpace(f))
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

    /// <summary>一项字体可以选哪些。候选文字的第一项是默认字体，其余的第一项是跟随，内置字体另列一项。</summary>
    public IReadOnlyList<(string Name, string Value)> FontsFor(ElementField field)
    {
        var list = new List<(string, string)> { field.Follows ? ("跟随候选文字", "") : (DefaultFontChoice, "") };
        if (field.Follows) list.Add(("霞鹜新晰黑（内置）", BundledFont));
        string now = (string)field.Get();
        if (now.Length > 0 && now != BundledFont && !_installedFonts.Contains(now, StringComparer.OrdinalIgnoreCase)) list.Add((now, now));
        list.AddRange(_installedFonts.Where(f => !field.Follows || f != BundledFont).Select(f => (f, f)));
        return list;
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

    private AppearanceColors UserColors => WithFollowing(IsCustomTheme ? _customColors : BuiltinColors());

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
            else if (key == "color_pager")
            {
                if (norm == PagerDisplayColor) return;
                AdoptSceneColors();
            }
            else if (key.StartsWith("color_", StringComparison.Ordinal))
            {
                AdoptSceneColors();
            }
            SetX(key, norm);
            return;
        }
        if (norm == GetColor(key)) return;
        AdoptSceneColors();
        if (key is "label" or "comment") SetX($"{key}_color_from", "own", save: false);
        AppearanceColors current = IsCustomTheme ? _customColors : BuiltinColors();   // 跟随着的颜色不能写进自己的那份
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
        OnPropertyChanged(nameof(ScenePreeditColor));
        OnPropertyChanged(nameof(SceneMarkerColor));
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
        Changed();
    }

    partial void OnItemSpacingChanged(double value)
    {
        OnPropertyChanged(nameof(ItemSpacingText));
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
        Gallery?.CanvasLoaded();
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
            _keptEffects.Clear();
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
        SyncBorder();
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

    /// <summary>
    /// 外观变了：更新画布叠加层和配色。Decor 每次都是新的，画布靠它的通知重画，所以每条改动都要走到这里。
    /// </summary>
    private void RebuildPreview()
    {
        if (_loading) return;
        Decor = BuildDecorPreview();
        Palette = IsCustomTheme ? AppearancePalette.Custom(UserColors) : AppearancePalette.Builtin(ResolvedDark());
        OnPropertyChanged(nameof(AiBadgeDisplayColor));
        OnPropertyChanged(nameof(PagerDisplayColor));
    }
}
