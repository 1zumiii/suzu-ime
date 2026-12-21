using System.Diagnostics;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>关于页视图模型：版本信息、软件更新、项目链接与作者许可。</summary>
public sealed partial class AboutViewModel : PageViewModelBase
{
    public const string WebsiteUrl = "https://suzu-ime.com/";
    public const string IssuesUrl = "https://github.com/1zumiii/suzu-ime/issues";
    public const string ReleasesUrl = UpdateService.ReleasesPage;
    public const string RepoUrl = UpdateService.RepoWeb;
    public const string AuthorUrl = "https://github.com/1zumiii";
    public const string LicenseUrl = "https://github.com/1zumiii/suzu-ime/blob/main/LICENSE";
    public const string NoticeUrl = "https://github.com/1zumiii/suzu-ime/blob/main/NOTICE.md";

    private const string Placeholder = "—";
    private readonly IUpdater? _updater;

    public AboutViewModel(
        IFeedbackService feedback,
        IBusyService busy,
        IUpdater? updater = null)
        : base(feedback, busy)
    {
        _updater = updater;
    }

    protected override Task OnActivateAsync(CancellationToken cancellationToken)
    {
        BindUpdateState();
        return Task.CompletedTask;
    }

    // ---------------------------------------------------------------- 版本与更新

    /// <summary>本机装的是安装包（查得到版本）才提供更新；开发时直接运行不检查。</summary>
    public bool CanUpdate => _updater?.InstalledVersion != null;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HeaderVersionText))]
    private string _versionText = Placeholder;

    public string HeaderVersionText => _updater?.InstalledVersion is { } v ? $"v{v}" : VersionText;

    [ObservableProperty]
    private string _updateText = "";

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasUpdate))]
    private ReleaseInfo? _availableUpdate;

    public bool HasUpdate => AvailableUpdate != null;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(CanInstall))]
    [NotifyPropertyChangedFor(nameof(IsNotDownloading))]
    private bool _isDownloading;

    public bool IsNotDownloading => !IsDownloading;

    public bool CanInstall => HasUpdate && !IsDownloading;

    [ObservableProperty]
    private double _downloadPercent;

    /// <summary>“发现新版本”一行：版本号与安装包大小。</summary>
    public string UpdateSummaryText => AvailableUpdate is { } rel
        ? rel.AssetSize > 0 ? $"发现新版本 {rel.Version} · {FormatBytes(rel.AssetSize)}" : $"发现新版本 {rel.Version}"
        : "";

    // ---------------------------------------------------------------- 更新弹窗

    public Func<Task>? ShowUpdateDialog
    {
        get => _showUpdateDialog;
        set
        {
            _showUpdateDialog = value;
            if (value != null && _dialogPending)
            {
                _dialogPending = false;
                _ = value();
            }
        }
    }

    private Func<Task>? _showUpdateDialog;
    private bool _dialogPending;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(DialogTitle))]
    [NotifyPropertyChangedFor(nameof(DialogSubtitle))]
    private ReleaseInfo? _dialogRelease;

    public string DialogTitle => DialogRelease is { } rel ? $"Suzu {rel.Version} 可用" : "";

    public string DialogSubtitle
    {
        get
        {
            if (DialogRelease is not { } rel) return "";
            var parts = new List<string> { $"当前版本 {_updater?.InstalledVersion?.ToString() ?? "开发版"}" };
            if (rel.AssetSize > 0) parts.Add(FormatBytes(rel.AssetSize));
            if (rel.Title.Length > 0) parts.Add(rel.Title);
            return string.Join(" · ", parts);
        }
    }

    public string DialogNotes => DialogRelease is { Notes.Length: > 0 } rel ? ReleaseNotes.TrimmedForApp(rel.Notes) : "此版本没有更新说明。";

    [ObservableProperty]
    private bool _isPreview;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasDialogStatus))]
    private string _dialogStatus = "";

    public bool HasDialogStatus => DialogStatus.Length > 0;

    [ObservableProperty]
    private bool _dialogStatusIsError;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(CanDownloadInDialog))]
    private string? _launchedInstaller;

    public bool CanDownloadInDialog => !IsDownloading && LaunchedInstaller == null;

    partial void OnIsDownloadingChanged(bool value) => OnPropertyChanged(nameof(CanDownloadInDialog));

    private CancellationTokenSource? _downloadCts;

    partial void OnDialogReleaseChanged(ReleaseInfo? value) => OnPropertyChanged(nameof(DialogNotes));

    private void RequestUpdateDialog()
    {
        if (DialogRelease == null) return;
        if (_showUpdateDialog != null) _ = _showUpdateDialog();
        else _dialogPending = true;
    }

    [RelayCommand]
    private void ShowUpdate()
    {
        if (AvailableUpdate is not { } rel) return;
        if (!IsPreview && !Equals(DialogRelease, rel))
        {
            DialogRelease = rel;
            LaunchedInstaller = null;
            if (!IsDownloading) DialogStatus = "";
        }
        RequestUpdateDialog();
    }

    public void ShowUpdatePreview()
    {
        IsPreview = true;
        DialogStatus = "";
        DialogStatusIsError = false;
        LaunchedInstaller = null;
        DialogRelease = ReleaseNotes.PreviewRelease(_updater?.InstalledVersion);
        RequestUpdateDialog();
    }

    public void OnUpdateDialogClosed()
    {
        if (!IsPreview) return;
        IsPreview = false;
        DialogStatus = "";
        DialogRelease = AvailableUpdate;
    }

    [RelayCommand]
    private void CancelDownload() => _downloadCts?.Cancel();

    [RelayCommand]
    private void ReopenInstaller()
    {
        if (_updater == null || LaunchedInstaller is not { } path) return;
        try
        {
            _updater.LaunchInstaller(path);
        }
        catch (Exception ex)
        {
            ErrorLog.Write(nameof(AboutViewModel), ex);
            DialogStatus = "没能打开安装程序：" + ErrorLog.FirstLine(ex.Message);
            DialogStatusIsError = true;
        }
    }

    private sealed class UiProgress<T>(Action<T> handler) : IProgress<T>
    {
        private readonly SynchronizationContext? _context = SynchronizationContext.Current;

        public void Report(T value)
        {
            if (_context == null) handler(value);
            else _context.Post(_ => handler(value), null);
        }
    }

    internal static string FormatBytes(long bytes) =>
        bytes >= 1_000_000 ? $"{bytes / 1_000_000.0:0.0} MB" : bytes >= 1_000 ? $"{bytes / 1_000.0:0} KB" : $"{bytes} 字节";

    private bool _bindingAutoCheck;

    [ObservableProperty]
    private bool _autoCheck = true;

    partial void OnAvailableUpdateChanged(ReleaseInfo? value)
    {
        OnPropertyChanged(nameof(CanInstall));
        OnPropertyChanged(nameof(UpdateSummaryText));
        if (!IsPreview && !IsDownloading && !Equals(DialogRelease, value))
        {
            DialogRelease = value;
            LaunchedInstaller = null;
            DialogStatus = "";
        }
    }

    partial void OnAutoCheckChanged(bool value)
    {
        if (_bindingAutoCheck || _updater == null) return;
        _updater.SaveState(_updater.LoadState() with { AutoCheckEnabled = value });
    }

    /// <summary>更新状态变了（检查、跳过）时通知壳层刷新导航上的新版本标记。</summary>
    public Action? UpdateStateChanged { get; init; }

    private void BindUpdateState()
    {
        if (_updater == null) return;
        UpdateStateChanged?.Invoke();
        SemVer? current = _updater.InstalledVersion;
        VersionText = current?.ToString() ?? "开发版（未安装）";
        UpdateState state = _updater.LoadState();
        _bindingAutoCheck = true;
        AutoCheck = state.AutoCheckEnabled;
        _bindingAutoCheck = false;
        AvailableUpdate = UpdateService.AvailableUpdate(state, current);
        UpdateText = AvailableUpdate is { } rel
            ? $"有新版本 {rel.Version}"
            : state.LastCheckedAt != null ? "已是最新版本" : "";
        CheckUpdateTip = state.LastCheckedAt is { } at ? $"上次检查：{at.ToLocalTime():yyyy-MM-dd HH:mm}" : "还没有检查过";
    }

    [ObservableProperty]
    private string _checkUpdateTip = "还没有检查过";

    [RelayCommand]
    private Task CheckUpdateAsync() =>
        BusyAsync(async () =>
        {
            if (_updater == null || _updater.InstalledVersion is not { } current) return;
            ReleaseInfo? latest = await _updater.FetchLatestAsync(CancellationToken.None);
            UpdateState state = _updater.LoadState() with { LastCheckedAt = DateTimeOffset.Now, CachedLatest = latest };
            if (latest != null && state.SkippedVersion == latest.Version) state = state with { SkippedVersion = null };
            _updater.SaveState(state);
            BindUpdateState();
            if (AvailableUpdate == null)
            {
                Feedback.Show(FeedbackSeverity.Success, $"已是最新版本 {current}", "");
            }
            else if (!IsPreview)
            {
                DialogRelease = AvailableUpdate;
                RequestUpdateDialog();
            }
        });

    [RelayCommand]
    private async Task InstallUpdateAsync()
    {
        if (IsPreview)
        {
            DialogStatus = "这是预览数据，不会下载或安装。";
            DialogStatusIsError = false;
            return;
        }
        if (_updater == null || AvailableUpdate is not { } rel || IsDownloading) return;
        IsDownloading = true;
        DownloadPercent = 0;
        DialogStatusIsError = false;
        DialogStatus = "正在下载…";
        UpdateText = $"正在下载 {rel.Version}";
        _downloadCts?.Dispose();
        _downloadCts = new CancellationTokenSource();
        try
        {
            bool finished = false;
            var progress = new UiProgress<double>(p =>
            {
                if (finished) return;
                DownloadPercent = p * 100;
                if (rel.AssetSize > 0)
                {
                    DialogStatus = $"正在下载… {FormatBytes((long)(p * rel.AssetSize))} / {FormatBytes(rel.AssetSize)}";
                }
            });
            string installer = await _updater.DownloadAsync(rel, progress, _downloadCts.Token);
            finished = true;
            UpdateText = $"{rel.Version} 已下载，正在打开安装程序";
            _updater.LaunchInstaller(installer);
            LaunchedInstaller = installer;
            DialogStatus = "已打开安装程序，请按提示完成更新。";
        }
        catch (OperationCanceledException)
        {
            UpdateText = $"有新版本 {rel.Version}";
            DialogStatus = "";
        }
        catch (Exception ex)
        {
            ErrorLog.Write(nameof(AboutViewModel), ex);
            UpdateText = $"有新版本 {rel.Version}";
            DialogStatus = "没能下载新版本：" + ErrorLog.FirstLine(ex.Message);
            DialogStatusIsError = true;
            Feedback.Show(FeedbackSeverity.Error, "没能下载新版本", ErrorLog.FirstLine(ex.Message));
        }
        finally
        {
            IsDownloading = false;
        }
    }

    [RelayCommand]
    private void SkipUpdate()
    {
        if (IsPreview)
        {
            OnUpdateDialogClosed();
            return;
        }
        if (_updater == null || AvailableUpdate is not { } rel) return;
        _updater.SaveState(_updater.LoadState() with { SkippedVersion = rel.Version });
        BindUpdateState();
        Feedback.Show(FeedbackSeverity.Informational, $"已跳过 {rel.Version}", "");
    }

    [RelayCommand]
    private void OpenReleaseNotes()
    {
        string url = (DialogRelease ?? AvailableUpdate)?.HtmlUrl is { Length: > 0 } u ? u : UpdateService.ReleasesPage;
        OpenExternalUrl(url);
    }

    [RelayCommand]
    private void OpenUrl(string? url)
    {
        if (!string.IsNullOrWhiteSpace(url)) OpenExternalUrl(url);
    }

    private void OpenExternalUrl(string url)
    {
        if (_updater != null)
        {
            _updater.OpenUrl(url);
            return;
        }
        try
        {
            Process.Start(new ProcessStartInfo(url) { UseShellExecute = true });
        }
        catch (Exception ex)
        {
            ErrorLog.Write(nameof(AboutViewModel), ex);
        }
    }
}
