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

    public StatusViewModel(
        ISettingsService service,
        IFeedbackService feedback,
        IBusyService busy,
        IStatusSource status,
        IFolderLauncher launcher)
        : base(feedback, busy)
    {
        _service = service;
        _status = status;
        _launcher = launcher;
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
        return Task.CompletedTask;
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
