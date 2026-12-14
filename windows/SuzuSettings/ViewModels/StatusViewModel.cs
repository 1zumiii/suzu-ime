using System.Diagnostics;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

public sealed partial class StatusViewModel : PageViewModelBase
{
    private const string Placeholder = "—";

    private readonly ISettingsService _service;
    private readonly IStatusSource _status;
    private readonly IFolderLauncher _launcher;
    private readonly IUpdater? _updater;

    public StatusViewModel(
        ISettingsService service,
        IFeedbackService feedback,
        IBusyService busy,
        IStatusSource status,
        IFolderLauncher launcher,
        IUpdater? updater = null)
        : base(feedback, busy)
    {
        _service = service;
        _status = status;
        _launcher = launcher;
        _updater = updater;
    }

    [ObservableProperty]
    private string _instanceText = Placeholder;

    [ObservableProperty]
    private string _roleText = Placeholder;

    [ObservableProperty]
    private string _coreText = Placeholder;

    [ObservableProperty]
    private string _deployText = Placeholder;

    [ObservableProperty]
    private string _aiText = Placeholder;

    [ObservableProperty]
    private string _dirsText = "";

    protected override Task OnActivateAsync(CancellationToken cancellationToken)
    {
        BindStatus(_status.CurrentStatus);
        BindUpdateState();
        return Task.CompletedTask;
    }

    // ---------------------------------------------------------------- 版本与更新

    /// <summary>本机装的是安装包（查得到版本）才提供更新；开发时直接运行不检查。</summary>
    public bool CanUpdate => _updater?.InstalledVersion != null;

    [ObservableProperty]
    private string _versionText = Placeholder;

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

    /// <summary>状态页“发现新版本”一行：版本号与安装包大小。</summary>
    public string UpdateSummaryText => AvailableUpdate is { } rel
        ? rel.AssetSize > 0 ? $"发现新版本 {rel.Version} · {FormatBytes(rel.AssetSize)}" : $"发现新版本 {rel.Version}"
        : "";

    // ---------------------------------------------------------------- 更新弹窗

    /// <summary>
    /// 打开更新弹窗，由状态页设置（页面没打开时为 null，要弹的请求先记下，页面打开后补弹）。
    /// 手动检查发现新版本时自动弹出；自动检查只在状态页显示“发现新版本〔查看更新〕”。
    /// </summary>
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

    /// <summary>弹窗里显示的版本（新版本或预览数据）。</summary>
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

    /// <summary>弹窗正文：截掉“下载”一节后的说明；没有说明时给一句提示。</summary>
    public string DialogNotes => DialogRelease is { Notes.Length: > 0 } rel ? ReleaseNotes.TrimmedForApp(rel.Notes) : "此版本没有更新说明。";

    /// <summary>预览数据（--preview-update）：不下载，不写更新状态。</summary>
    [ObservableProperty]
    private bool _isPreview;

    /// <summary>弹窗底部的提示：下载进度、出错原因、安装程序已打开、预览数据说明。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasDialogStatus))]
    private string _dialogStatus = "";

    public bool HasDialogStatus => DialogStatus.Length > 0;

    [ObservableProperty]
    private bool _dialogStatusIsError;

    /// <summary>安装程序已打开，可以“重新打开安装程序”。</summary>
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

    /// <summary>状态页“查看更新”。</summary>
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

    /// <summary>用内置的 v1.7.0 说明打开更新弹窗，供查看界面（--preview-update）；不下载，不写更新状态。</summary>
    public void ShowUpdatePreview()
    {
        IsPreview = true;
        DialogStatus = "";
        DialogStatusIsError = false;
        LaunchedInstaller = null;
        DialogRelease = ReleaseNotes.PreviewRelease(_updater?.InstalledVersion);
        RequestUpdateDialog();
    }

    /// <summary>弹窗关上了：预览结束，回到真实的更新状态。</summary>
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
            ErrorLog.Write(nameof(StatusViewModel), ex);
            DialogStatus = "没能打开安装程序：" + ErrorLog.FirstLine(ex.Message);
            DialogStatusIsError = true;
        }
    }

    /// <summary>
    /// 下载进度：有界面线程时投递回界面线程（同 Progress&lt;T&gt;），没有时（单测）直接调用，
    /// 避免进度回调晚于“已打开安装程序”落到线程池上、把提示改回“正在下载”。
    /// </summary>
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

    /// <summary>“检查更新”按钮的提示：上次检查的时间。</summary>
    [ObservableProperty]
    private string _checkUpdateTip = "还没有检查过";

    [RelayCommand]
    private Task CheckUpdateAsync() =>
        BusyAsync(async () =>
        {
            if (_updater == null || _updater.InstalledVersion is not { } current) return;
            ReleaseInfo? latest = await _updater.FetchLatestAsync(CancellationToken.None);
            UpdateState state = _updater.LoadState() with { LastCheckedAt = DateTimeOffset.Now, CachedLatest = latest };
            // 手动检查时取消“跳过”，让用户能装上刚跳过的版本
            if (latest != null && state.SkippedVersion == latest.Version) state = state with { SkippedVersion = null };
            _updater.SaveState(state);
            BindUpdateState();
            if (AvailableUpdate == null)
            {
                Feedback.Show(FeedbackSeverity.Success, "已是最新版本", $"当前版本 {current}。");
            }
            else if (!IsPreview)
            {
                // 手动检查发现新版本：直接弹出更新说明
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
            ErrorLog.Write(nameof(StatusViewModel), ex);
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
        Feedback.Show(FeedbackSeverity.Informational, $"已跳过 {rel.Version}", "有更新的版本时会再提醒。");
    }

    [RelayCommand]
    private void OpenReleaseNotes()
    {
        string url = (DialogRelease ?? AvailableUpdate)?.HtmlUrl is { Length: > 0 } u ? u : UpdateService.ReleasesPage;
        _updater?.OpenUrl(url);
    }

    public void BindStatus(ServerStatusInfo? info)
    {
        if (info == null)
        {
            InstanceText = RoleText = CoreText = DeployText = AiText = Placeholder;
            DirsText = "";
            return;
        }
        InstanceText = info.InstanceId;
        RoleText = info.Role == "writer" ? "可以保存" : "只读（另一个登录会话正在使用 Suzu）";
        CoreText = info.CoreReady ? "已就绪" : "正在加载";
        DeployText = info.DeployLabel;
        AiText = info.AiLabel;
        DirsText =
            info.UserDir;
    }

    [RelayCommand]
    private Task DeployAsync() =>
        BusyAsync(async () =>
        {
            var (ok, error) = await _service.TriggerDeployAsync();
            Feedback.Show(
                ok ? FeedbackSeverity.Success : FeedbackSeverity.Error,
                ok ? "已开始重新部署" : "没能重新部署",
                ok ? "几秒后生效。" : (error ?? "未知错误"));
        });

    [RelayCommand]
    private Task SyncAsync() =>
        BusyAsync(async () =>
        {
            var (ok, error) = await _service.TriggerSyncAsync();
            Feedback.Show(
                ok ? FeedbackSeverity.Success : FeedbackSeverity.Error,
                ok ? "已开始同步用户数据" : "没能同步",
                ok ? "同步在后台进行。" : (error ?? "未知错误"));
        });

    [RelayCommand]
    private void OpenUserDir() => OpenFolder(_status.CurrentStatus?.UserDir);

    [RelayCommand]
    private void OpenLogsDir() => OpenFolder(_status.CurrentStatus?.LogsDir);

    /// <summary>
    /// 启动安装目录里的 uninstall.exe（设置程序在 安装目录\settings 下）。卸载程序自己有确认页，
    /// 会申请管理员权限，并结束设置程序。找不到时（开发版、旧的 MSI 版）打开系统的“已安装的应用”。
    /// </summary>
    [RelayCommand]
    private void Uninstall()
    {
        try
        {
            string uninstaller = Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "..", "uninstall.exe"));
            string target = File.Exists(uninstaller) ? uninstaller : "ms-settings:appsfeatures";
            Process.Start(new ProcessStartInfo(target) { UseShellExecute = true });
        }
        catch (System.ComponentModel.Win32Exception ex) when (ex.NativeErrorCode == 1223)
        {
            // 用户在 UAC 里点了“否”
        }
        catch (Exception ex)
        {
            ErrorLog.Write(nameof(StatusViewModel), ex);
            Feedback.Show(FeedbackSeverity.Error, "没能打开卸载程序", ErrorLog.FirstLine(ex.Message));
        }
    }

    private void OpenFolder(string? path)
    {
        try
        {
            if (_launcher.TryOpenFolder(path)) return;
            Feedback.Show(FeedbackSeverity.Warning, "目录还不存在", "输入法服务启动后再试。");
        }
        catch (Exception ex)
        {
            ErrorLog.Write(nameof(StatusViewModel), ex);
            Feedback.Show(FeedbackSeverity.Error, "操作未能完成", ErrorLog.FirstLine(ex.Message));
        }
    }
}
