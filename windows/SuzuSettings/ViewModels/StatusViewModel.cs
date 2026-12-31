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
    private readonly SynchronizationContext? _uiContext;
    private bool _bindingRoutes;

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
        _uiContext = SynchronizationContext.Current;
        NetworkRoutes.Shared.Changed += OnNetworkRoutesChanged;
        BindNetworkRoutes(NetworkRoutes.Shared.Snapshot);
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

    /// <summary>推理模式和加载状态的来源，与“模型与推理”页是同一份。</summary>
    public ModelsViewModel? Models { get; init; }

    /// <summary>推理模式一行：模式 · 加载状态。</summary>
    [ObservableProperty]
    private string _inferenceText = Placeholder;

    /// <summary>页面打开时定时调用。</summary>
    public async Task PollInferenceAsync()
    {
        if (Models == null) return;
        await Models.PollAsync();
        InferenceText = Models.InferenceSummary;
    }

    protected override async Task OnActivateAsync(CancellationToken cancellationToken)
    {
        BindStatus(_status.CurrentStatus);
        BindNetworkRoutes(NetworkRoutes.Shared.Snapshot);
        if (Models == null) return;
        await Models.ActivateAsync(cancellationToken);
        InferenceText = Models.InferenceSummary;
    }

    // ---------------------------------------------------------------- 网络线路

    public IReadOnlyList<string> ResourceRouteOptions { get; } = new[]
    {
        "自动",
        "GitHub",
        "Cloudflare 镜像",
        "EdgeOne 镜像",
    };

    public IReadOnlyList<string> ModelRouteOptions { get; } = new[]
    {
        "自动",
        "Hugging Face",
        "HF-Mirror",
        "Cloudflare 镜像",
        "EdgeOne 镜像",
    };

    [ObservableProperty]
    private int _selectedResourceRouteIndex;

    [ObservableProperty]
    private int _selectedModelRouteIndex;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasResourceRouteHint))]
    private string _resourceRouteHint = "";

    public bool HasResourceRouteHint => ResourceRouteHint.Length > 0;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasModelRouteHint))]
    private string _modelRouteHint = "";

    public bool HasModelRouteHint => ModelRouteHint.Length > 0;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(CanProbeRoutes))]
    private bool _isProbingRoutes;

    public bool CanProbeRoutes => !IsProbingRoutes;

    [ObservableProperty]
    private string _gitHubStatusText = "未探测";

    [ObservableProperty]
    private string _cloudflareStatusText = "未探测";

    [ObservableProperty]
    private string _edgeOneStatusText = "未探测";

    [ObservableProperty]
    private string _huggingFaceStatusText = "未探测";

    [ObservableProperty]
    private string _hfMirrorStatusText = "未探测";

    /// <summary>供页面刷新状态圆点与文字颜色。</summary>
    public NetworkRouteSnapshot CurrentRoutesSnapshot { get; private set; } = NetworkRouteSnapshot.Initial();

    partial void OnSelectedResourceRouteIndexChanged(int value)
    {
        if (_bindingRoutes) return;
        ResourceRoutePreference pref = value switch
        {
            1 => ResourceRoutePreference.GitHub,
            2 => ResourceRoutePreference.Cloudflare,
            3 => ResourceRoutePreference.EdgeOne,
            _ => ResourceRoutePreference.Auto,
        };
        NetworkRoutes.Shared.SetResourceRoute(pref);
    }

    partial void OnSelectedModelRouteIndexChanged(int value)
    {
        if (_bindingRoutes) return;
        ModelRoutePreference pref = value switch
        {
            1 => ModelRoutePreference.HuggingFace,
            2 => ModelRoutePreference.HfMirror,
            3 => ModelRoutePreference.Cloudflare,
            4 => ModelRoutePreference.EdgeOne,
            _ => ModelRoutePreference.Auto,
        };
        NetworkRoutes.Shared.SetModelRoute(pref);
    }

    [RelayCommand]
    private Task ProbeRoutesAsync() => NetworkRoutes.Shared.ProbeAllAsync();

    private void OnNetworkRoutesChanged()
    {
        if (_uiContext != null) _uiContext.Post(_ => BindNetworkRoutes(NetworkRoutes.Shared.Snapshot), null);
        else BindNetworkRoutes(NetworkRoutes.Shared.Snapshot);
    }

    private void BindNetworkRoutes(NetworkRouteSnapshot snap)
    {
        CurrentRoutesSnapshot = snap;
        _bindingRoutes = true;
        SelectedResourceRouteIndex = snap.Config.ResourceRoute switch
        {
            ResourceRoutePreference.GitHub => 1,
            ResourceRoutePreference.Cloudflare => 2,
            ResourceRoutePreference.EdgeOne => 3,
            _ => 0,
        };
        SelectedModelRouteIndex = snap.Config.ModelRoute switch
        {
            ModelRoutePreference.HuggingFace => 1,
            ModelRoutePreference.HfMirror => 2,
            ModelRoutePreference.Cloudflare => 3,
            ModelRoutePreference.EdgeOne => 4,
            _ => 0,
        };
        _bindingRoutes = false;

        ResourceRouteHint = snap.Config.ResourceRoute == ResourceRoutePreference.Auto && snap.LastProbedAt != null
            ? $"当前使用：{NetworkRoutes.DisplayName(snap.EffectiveResourceEndpoint)}"
            : "";
        ModelRouteHint = snap.Config.ModelRoute == ModelRoutePreference.Auto && snap.LastProbedAt != null
            ? $"当前使用：{NetworkRoutes.DisplayName(snap.EffectiveModelEndpoint)}"
            : "";
        IsProbingRoutes = snap.IsProbing;
        GitHubStatusText = FormatProbe(snap.StatusOf(RouteEndpoint.GitHub));
        CloudflareStatusText = FormatProbe(snap.StatusOf(RouteEndpoint.Cloudflare));
        EdgeOneStatusText = FormatProbe(snap.StatusOf(RouteEndpoint.EdgeOne));
        HuggingFaceStatusText = FormatProbe(snap.StatusOf(RouteEndpoint.HuggingFace));
        HfMirrorStatusText = FormatProbe(snap.StatusOf(RouteEndpoint.HfMirror));
        OnPropertyChanged(nameof(CurrentRoutesSnapshot));
    }

    private static string FormatProbe(RouteProbeStatus status) => status.Kind switch
    {
        RouteProbeKind.Probing => "探测中…",
        RouteProbeKind.Reachable => $"{status.LatencyMs} ms",
        RouteProbeKind.Unreachable => "不可用",
        _ => "未探测",
    };

    // ---------------------------------------------------------------- 运行状态与维护工具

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
        DirsText = info.UserDir;
    }

    [RelayCommand]
    private Task RebuildIndexAsync() =>
        BusyAsync(async () =>
        {
            var (ok, error) = await _service.RebuildIndexAsync();
            Feedback.Show(
                ok ? FeedbackSeverity.Success : FeedbackSeverity.Error,
                ok ? "已开始重建词库索引" : "无法重建词库索引",
                ok ? "" : (error ?? "请检查输入法服务是否正在运行。"));
        });

    [RelayCommand]
    private Task SyncAsync() =>
        BusyAsync(async () =>
        {
            var (ok, error) = await _service.TriggerSyncAsync();
            Feedback.Show(
                ok ? FeedbackSeverity.Success : FeedbackSeverity.Error,
                ok ? "已开始同步用户数据" : "没能同步",
                ok ? "" : (error ?? "未知错误"));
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
            Feedback.Show(FeedbackSeverity.Warning, "目录还不存在", "");
        }
        catch (Exception ex)
        {
            ErrorLog.Write(nameof(StatusViewModel), ex);
            Feedback.Show(FeedbackSeverity.Error, "操作未能完成", ErrorLog.FirstLine(ex.Message));
        }
    }
}
