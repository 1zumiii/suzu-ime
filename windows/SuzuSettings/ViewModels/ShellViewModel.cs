using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>导航分区：标签、页眉文案和对应的页面视图模型。</summary>
public sealed record NavSection(string Tag, string Title, string Subtitle, PageViewModelBase Page)
{
    /// <summary>标题同行的小字；没有时为空。</summary>
    public string TitleNote { get; init; } = "";
}

/// <summary>
/// 窗口壳层视图模型：持有忙碌状态、反馈条、服务状态与当前页面，
/// 同时作为各页面视图模型共用的 <see cref="IFeedbackService"/> / <see cref="IBusyService"/> / <see cref="IStatusSource"/>。
/// </summary>
public sealed partial class ShellViewModel : ObservableObject, IFeedbackService, IBusyService, IStatusSource
{
    private readonly ISettingsService _service;
    private readonly Dictionary<string, NavSection> _sections = new();
    private CancellationTokenSource? _pageCts;
    private int _busyCount;

    public ShellViewModel(ISettingsService service)
    {
        _service = service;
    }

    [ObservableProperty]
    private string _connectionBadge = "连接服务中…";

    [ObservableProperty]
    private string _pageTitle = "方寸绘境";

    /// <summary>标题同行的小字（个人词汇系统的“Mneme”）。</summary>
    [ObservableProperty]
    private string _pageTitleNote = "";

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasPageSubtitle))]
    private string _pageSubtitle = "";

    public bool HasPageSubtitle => PageSubtitle.Length > 0;

    [ObservableProperty]
    private PageViewModelBase? _currentPage;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(ShowRefresh))]
    private string _currentTag = "appearance";

    /// <summary>这些页面的内容自动同步，不需要“刷新”；服务离线时仍然显示，好让用户连上后重试。</summary>
    private static readonly HashSet<string> NoRefreshTags = new(StringComparer.Ordinal) { "features", "shortcuts", "mapping", "workshop", "migration", "about" };

    public bool ShowRefresh => _offlineMessage != null || !NoRefreshTags.Contains(CurrentTag);

    [ObservableProperty]
    [NotifyCanExecuteChangedFor(nameof(RefreshCommand))]
    private bool _isBusy;

    [ObservableProperty]
    private bool _isFeedbackOpen;

    [ObservableProperty]
    private FeedbackSeverity _feedbackSeverity = FeedbackSeverity.Informational;

    [ObservableProperty]
    private string _feedbackTitle = "";

    [ObservableProperty]
    private string _feedbackMessage = "";

    public ServerStatusInfo? CurrentStatus { get; private set; }

    /// <summary>更新检查。为 null 时不显示新版本标记（单测、开发时直接运行）。</summary>
    public IUpdater? Updater { get; init; }

    /// <summary>有新版本时导航里“关于”上的标记。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasUpdateBadge))]
    [NotifyPropertyChangedFor(nameof(UpdateBannerText))]
    private string _updateBadgeVersion = "";

    public bool HasUpdateBadge => UpdateBadgeVersion.Length > 0;

    public string UpdateBannerText => UpdateBadgeVersion.Length > 0 ? $"更新到 v{UpdateBadgeVersion}" : "";

    /// <summary>白霜词库有新版本时导航里“词库”上的标记。</summary>
    [ObservableProperty]
    private bool _hasDictUpdateBadge;

    /// <summary>按状态文件刷新新版本标记（后台检查、状态页的检查和跳过都会改这个文件）。</summary>
    public void RefreshUpdateBadge()
    {
        if (Updater == null) return;
        UpdateBadgeVersion = UpdateService.AvailableUpdate(Updater.LoadState(), Updater.InstalledVersion)?.Version ?? "";
    }

    /// <summary>打开设置时距上次检查满 1 小时就顺手查一次，查到新版本只标出来，不弹通知。</summary>
    public async Task CheckUpdateIfDueAsync()
    {
        if (Updater?.InstalledVersion == null) return;
        UpdateState state = Updater.LoadState();
        if (!UpdateService.ShouldAutoCheck(state, DateTimeOffset.Now, UpdateService.SettingsLaunchCheckInterval)) return;
        try
        {
            ReleaseInfo? latest = await Updater.FetchLatestAsync(CancellationToken.None);
            Updater.SaveState(Updater.LoadState() with { LastCheckedAt = DateTimeOffset.Now, CachedLatest = latest });
        }
        catch (Exception ex) when (ex is HttpRequestException or TaskCanceledException or System.Text.Json.JsonException)
        {
            return;
        }
        RefreshUpdateBadge();
    }

    /// <summary>服务离线时的提示内容；为 null 表示在线或还没检查过。切页时据此保留离线提示。</summary>
    private string? _offlineMessage;

    /// <summary>注册导航分区。页面视图模型依赖壳层，所以由组合根先建壳层、再建页面、最后注册。</summary>
    public void RegisterSections(IEnumerable<NavSection> sections)
    {
        _sections.Clear();
        foreach (NavSection section in sections)
        {
            _sections[section.Tag] = section;
        }
    }

    /// <summary>按标签取页面的视图模型（使用引导借用“模型”页的）。</summary>
    public PageViewModelBase? PageFor(string tag) =>
        _sections.TryGetValue(tag, out NavSection? section) ? section.Page : null;

    /// <summary>
    /// 操作结果的一次性提示（已保存、已下载、某操作失败）：窗口底部的浮动通知，几秒后自动淡出（同 Mac AppToast）。
    /// 需要一直看得到的问题（服务未运行）仍用内容区顶部的横幅，见 <see cref="ShowBanner"/>。
    /// </summary>
    public void Show(FeedbackSeverity severity, string title, string message) => ShowToast(severity, title, message, null, null);

    public void Show(FeedbackSeverity severity, string title, string message, string actionText, Func<Task> action) =>
        ShowToast(severity, title, message, actionText, action);

    private void ShowToast(FeedbackSeverity severity, string title, string message, string? actionText, Func<Task>? action)
    {
        string text = string.IsNullOrWhiteSpace(message) ? title.Trim()
            : string.IsNullOrWhiteSpace(title) ? message.Trim()
            : $"{title.Trim()}：{message.Trim()}";
        if (text.Length == 0) return;
        ToastSeverity = severity;
        ToastText = text;
        ToastActionText = actionText;
        ToastAction = action;
        ToastSerial++;
    }

    /// <summary>浮动通知的内容；<see cref="ToastSerial"/> 每次显示加一，同一句话再来一遍也会重新计时。</summary>
    [ObservableProperty]
    private string _toastText = "";

    [ObservableProperty]
    private FeedbackSeverity _toastSeverity = FeedbackSeverity.Informational;

    [ObservableProperty]
    private int _toastSerial;

    /// <summary>这条提示的按钮；没有按钮时为 null。</summary>
    public string? ToastActionText { get; private set; }
    public Func<Task>? ToastAction { get; private set; }

    private void ShowBanner(FeedbackSeverity severity, string title, string message)
    {
        FeedbackSeverity = severity;
        FeedbackTitle = title;
        FeedbackMessage = message;
        IsFeedbackOpen = true;
    }

    public IDisposable Begin()
    {
        _busyCount++;
        IsBusy = true;
        return new BusyScope(this);
    }

    private void EndBusy()
    {
        if (_busyCount > 0) _busyCount--;
        IsBusy = _busyCount > 0;
    }

    public async Task RefreshStatusAsync()
    {
        using (Begin())
        {
            try
            {
                var (status, info) = await _service.GetStatusAsync();
                if (status != ControlStatus.Ok || info == null)
                {
                    CurrentStatus = null;
                    ConnectionBadge = "服务未连接";
                    _offlineMessage = "在任意输入框打字时服务会自动启动，之后点“刷新”。";
                    ShowOffline();
                    return;
                }
                _offlineMessage = null;
                OnPropertyChanged(nameof(ShowRefresh));
                CurrentStatus = info;
                ConnectionBadge = info.Role == "writer" ? "服务在线" : "只读会话";
            }
            catch (Exception ex)
            {
                CurrentStatus = null;
                ConnectionBadge = "服务未连接";
                _offlineMessage = ErrorLog.FirstLine(ex.Message);
                ShowOffline();
            }
        }
    }

    /// <summary>首次显示窗口时调用：先同步服务状态，并启动应用级网络线路探测。</summary>
    public async Task InitializeAsync()
    {
        NetworkRoutes.Shared.BindDefault();
        RefreshUpdateBadge();
        // 先并发探测各站点与 CDN 线路，各功能共用结果；再静默查更新与词库更新，避免原站不通时傻等
        _ = RunStartupNetworkChecksAsync();
        await RefreshStatusAsync();
    }

    private async Task RunStartupNetworkChecksAsync()
    {
        await NetworkRoutes.Shared.ProbeIfNeededAsync();
        _ = CheckUpdateIfDueAsync();
        if (_sections.TryGetValue("dicts", out NavSection? dicts) && dicts.Page is DictsViewModel vm)
            _ = vm.CheckPackUpdateOnStartupAsync();
    }

    /// <summary>切换到指定分区：取消上一个页面尚未完成的加载，再激活新页面。</summary>
    public async Task SelectSectionAsync(string? tag)
    {
        string key = string.IsNullOrEmpty(tag) ? "appearance" : tag;
        CurrentTag = key;
        if (!_sections.TryGetValue(key, out NavSection? section))
        {
            PageTitle = "设置";
            PageTitleNote = "";
            PageSubtitle = "";
            return;
        }

        _pageCts?.Cancel();
        _pageCts?.Dispose();
        var cts = new CancellationTokenSource();
        _pageCts = cts;

        // 横幅只用来显示服务离线（属于整个窗口，切页保留）；操作提示是浮动通知，自己会淡出。
        if (_offlineMessage != null) ShowOffline();
        else IsFeedbackOpen = false;
        RefreshUpdateBadge();
        PageTitle = section.Title;
        PageTitleNote = section.TitleNote;
        PageSubtitle = section.Subtitle;
        CurrentPage = section.Page;
        await section.Page.ActivateAsync(cts.Token);
    }

    private void ShowOffline()
    {
        ShowBanner(FeedbackSeverity.Warning, "输入法服务未运行", _offlineMessage ?? "");
        OnPropertyChanged(nameof(ShowRefresh));
    }

    private bool CanRefresh() => !IsBusy;

    [RelayCommand(CanExecute = nameof(CanRefresh))]
    private async Task RefreshAsync()
    {
        await RefreshStatusAsync();
        await SelectSectionAsync(CurrentTag);
    }

    private sealed class BusyScope : IDisposable
    {
        private ShellViewModel? _owner;

        public BusyScope(ShellViewModel owner) => _owner = owner;

        public void Dispose()
        {
            _owner?.EndBusy();
            _owner = null;
        }
    }
}
