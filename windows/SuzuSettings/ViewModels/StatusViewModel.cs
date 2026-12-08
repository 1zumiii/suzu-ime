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
    private bool _isDownloading;

    public bool CanInstall => HasUpdate && !IsDownloading;

    [ObservableProperty]
    private double _downloadPercent;

    private bool _bindingAutoCheck;

    [ObservableProperty]
    private bool _autoCheck = true;

    partial void OnAvailableUpdateChanged(ReleaseInfo? value) => OnPropertyChanged(nameof(CanInstall));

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
        });

    [RelayCommand]
    private async Task InstallUpdateAsync()
    {
        if (_updater == null || AvailableUpdate is not { } rel || IsDownloading) return;
        IsDownloading = true;
        DownloadPercent = 0;
        UpdateText = $"正在下载 {rel.Version}";
        try
        {
            var progress = new Progress<double>(p => DownloadPercent = p * 100);
            string msi = await _updater.DownloadAsync(rel, progress, CancellationToken.None);
            UpdateText = $"{rel.Version} 已下载，正在打开安装程序";
            _updater.LaunchInstaller(msi);
        }
        catch (Exception ex)
        {
            ErrorLog.Write(nameof(StatusViewModel), ex);
            UpdateText = $"有新版本 {rel.Version}";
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
        if (_updater == null || AvailableUpdate is not { } rel) return;
        _updater.SaveState(_updater.LoadState() with { SkippedVersion = rel.Version });
        BindUpdateState();
        Feedback.Show(FeedbackSeverity.Informational, $"已跳过 {rel.Version}", "有更新的版本时会再提醒。");
    }

    [RelayCommand]
    private void OpenReleaseNotes()
    {
        string url = AvailableUpdate?.HtmlUrl is { Length: > 0 } u ? u : UpdateService.ReleasesPage;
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
