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
        RoleText = info.Role == "writer" ? "主写入实例（可保存设置与词库）" : "只读实例（多会话隔离）";
        CoreText = info.CoreReady ? "已就绪" : "未加载（等待核心库）";
        DeployText = info.DeployLabel;
        AiText = info.AiLabel;
        DirsText =
            $"用户目录：{info.UserDir}\n模型目录：{info.ModelsDir}\n共享资源：{info.SharedDir}\n日志目录：{info.LogsDir}";
    }

    [RelayCommand]
    private Task DeployAsync() =>
        BusyAsync(async () =>
        {
            var (ok, error) = await _service.TriggerDeployAsync();
            Feedback.Show(
                ok ? FeedbackSeverity.Success : FeedbackSeverity.Error,
                ok ? "已触发重新部署" : "触发部署失败",
                ok ? "SuzuServer 正在后台重新编译方案与词库。" : (error ?? "未知错误"));
        });

    [RelayCommand]
    private Task SyncAsync() =>
        BusyAsync(async () =>
        {
            var (ok, error) = await _service.TriggerSyncAsync();
            Feedback.Show(
                ok ? FeedbackSeverity.Success : FeedbackSeverity.Error,
                ok ? "已开始同步用户词库" : "同步失败",
                ok ? "同步操作正在后台进行。" : (error ?? "未知错误"));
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
            Feedback.Show(FeedbackSeverity.Warning, "目录暂不存在", "请先等待服务初始化完成。");
        }
        catch (Exception ex)
        {
            Feedback.Show(FeedbackSeverity.Error, "操作未能完成", ex.Message);
        }
    }
}
