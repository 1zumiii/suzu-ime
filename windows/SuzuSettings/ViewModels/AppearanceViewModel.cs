using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>候选栏预览中的一行候选。字号随用户设置的候选字号联动。</summary>
public sealed record PreviewCandidate(
    string IndexText,
    string Word,
    string Comment,
    bool IsFirst,
    double IndexFontSize,
    double WordFontSize,
    double CommentFontSize,
    string Theme)
{
    public bool HasComment => Comment.Length > 0;
}

public sealed partial class AppearanceViewModel : PageViewModelBase
{
    public const int MinPageSize = 3;
    public const int MaxPageSize = 9;
    public const int DefaultPageSize = 5;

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

    /// <summary>"horizontal" 或 "vertical"。</summary>
    [ObservableProperty]
    private string _layout = "horizontal";

    [ObservableProperty]
    private double _fontSize = 16;

    /// <summary>数值框的原始输入，用户清空时可能为 NaN；保存与预览使用 <see cref="EffectivePageSize"/>。</summary>
    [ObservableProperty]
    private double _pageSizeInput = DefaultPageSize;

    [ObservableProperty]
    private bool _showComment = true;

    /// <summary>"system"、"light" 或 "dark"。</summary>
    [ObservableProperty]
    private string _theme = "system";

    /// <summary>
    /// 预览候选。每次整体替换成新列表，不在原集合上 Clear/Add：拖动字号滑块时
    /// 会连续重建，逐条增删的集合通知曾让 ItemsRepeater 越界崩溃（E_BOUNDS）。
    /// </summary>
    [ObservableProperty]
    private IReadOnlyList<PreviewCandidate> _previewCandidates = Array.Empty<PreviewCandidate>();

    public bool IsVerticalLayout => Layout == "vertical";

    public double PreviewSpacing => IsVerticalLayout ? 6 : 14;

    public string FontSizeText => $"{(int)FontSize} pt";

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

    /// <summary>主题下拉框的索引：0 跟随系统，1 浅色，2 深色。</summary>
    public int ThemeIndex
    {
        get => Theme switch { "light" => 1, "dark" => 2, _ => 0 };
        set
        {
            if (value < 0) return;
            Theme = value switch { 1 => "light", 2 => "dark", _ => "system" };
        }
    }

    partial void OnLayoutChanged(string value)
    {
        OnPropertyChanged(nameof(IsVerticalLayout));
        OnPropertyChanged(nameof(PreviewSpacing));
        OnPropertyChanged(nameof(LayoutIndex));
        RebuildPreview();
        ScheduleSave();
    }

    partial void OnThemeChanged(string value)
    {
        OnPropertyChanged(nameof(ThemeIndex));
        RebuildPreview();
        ScheduleSave();
    }

    partial void OnFontSizeChanged(double value)
    {
        OnPropertyChanged(nameof(FontSizeText));
        RebuildPreview();
        ScheduleSave();
    }

    partial void OnPageSizeInputChanged(double value)
    {
        OnPropertyChanged(nameof(EffectivePageSize));
        RebuildPreview();
        ScheduleSave();
    }

    partial void OnShowCommentChanged(bool value)
    {
        RebuildPreview();
        ScheduleSave();
    }

    /// <summary>当前设置对应的保存载荷。</summary>
    public AppearanceSettings ToSettings() =>
        new(Layout, (int)FontSize, EffectivePageSize, ShowComment, Theme);

    protected override async Task OnActivateAsync(CancellationToken cancellationToken)
    {
        AppearanceSettings? s = await _service.ReadAppearanceAsync();
        if (s == null || cancellationToken.IsCancellationRequested) return;

        _loading = true;
        try
        {
            Layout = s.Layout;
            FontSize = s.FontSize;
            PageSizeInput = s.PageSize;
            ShowComment = s.ShowComment;
            Theme = s.Theme;
        }
        finally
        {
            _loading = false;
        }
        _loaded = true;
        RebuildPreview();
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
        // 一次只发一个保存；排队时又有新改动就让给新的那次（它取的是最新值）。
        await _saveGate.WaitAsync();
        try
        {
            if (cancellationToken.IsCancellationRequested) return;
            await GuardedAsync(async () =>
            {
                var (ok, error) = await _service.SaveAppearanceAsync(ToSettings());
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

    private void RebuildPreview()
    {
        if (_loading) return;

        double fontSize = FontSize;
        int count = EffectivePageSize;
        var list = new List<PreviewCandidate>(count);
        for (int i = 0; i < count && i < PreviewWords.Length; i++)
        {
            string comment = ShowComment ? PreviewComments[i] : "";
            list.Add(new PreviewCandidate(
                IndexText: $"{i + 1}.",
                Word: PreviewWords[i],
                Comment: comment,
                IsFirst: i == 0,
                IndexFontSize: fontSize,
                WordFontSize: fontSize,
                CommentFontSize: fontSize,
                Theme: Theme));
        }
        PreviewCandidates = list;
    }
}
