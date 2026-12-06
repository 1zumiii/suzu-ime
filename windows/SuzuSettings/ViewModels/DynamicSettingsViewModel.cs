using System.Collections.ObjectModel;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>
/// 动态设置页。“输入功能”页（safeOnly = true）只显示安全字段；
/// “AI 与排序”页（safeOnly = false）显示其余字段，并带本地 AI 开关与熔断解除。
/// </summary>
public sealed partial class DynamicSettingsViewModel : PageViewModelBase
{
    private readonly ISettingsService _service;
    private readonly IStatusSource _status;
    private bool _suppressAiToggle;

    public DynamicSettingsViewModel(
        ISettingsService service,
        IFeedbackService feedback,
        IBusyService busy,
        IStatusSource status,
        bool safeOnly)
        : base(feedback, busy)
    {
        _service = service;
        _status = status;
        SafeOnly = safeOnly;
    }

    public bool SafeOnly { get; }
    public bool ShowAiHeader => !SafeOnly;
    public string SaveButtonText => SafeOnly ? "保存并重新部署" : "保存参数并重新部署";

    public ObservableCollection<SettingFieldViewModel> Fields { get; } = new();

    [ObservableProperty]
    private string _aiStatusSummary = "使用本地量化模型结合上文优化首选准确率，全程离线不上传。";

    [ObservableProperty]
    private bool _aiEnabled = true;

    [ObservableProperty]
    private bool _canResetBreaker;

    protected override async Task OnActivateAsync(CancellationToken cancellationToken)
    {
        BindAiStatus(_status.CurrentStatus);

        var (fields, values) = await _service.LoadSettingsAsync();
        if (cancellationToken.IsCancellationRequested) return;

        Fields.Clear();
        string? lastGroup = null;
        foreach (SettingFieldMeta meta in fields.Where(f => f.Safe == SafeOnly))
        {
            string? header = null;
            if (meta.Group != lastGroup && !string.IsNullOrEmpty(meta.Group))
            {
                header = meta.Group;
                lastGroup = meta.Group;
            }
            Fields.Add(SettingFieldViewModel.Create(meta, values, header));
        }
    }

    public void BindAiStatus(ServerStatusInfo? status)
    {
        if (SafeOnly || status == null) return;
        AiStatusSummary = $"当前本地 AI 状态：{status.AiLabel}。全程本地离线推理，不上传输入内容。";
        _suppressAiToggle = true;
        try
        {
            AiEnabled = status.AiState != 0;
        }
        finally
        {
            _suppressAiToggle = false;
        }
        CanResetBreaker = status.AiState == 4;
    }

    [RelayCommand]
    private Task SaveAsync() =>
        BusyAsync(async () =>
        {
            foreach (SettingFieldViewModel f in Fields) f.ClearError();

            var changes = new Dictionary<string, object?>();
            foreach (SettingFieldViewModel f in Fields)
            {
                if (!f.TryCollect(out object? value))
                {
                    Feedback.Show(FeedbackSeverity.Error, "参数校验未通过", "请修正标红项后再保存，已保留你当前的输入。");
                    return;
                }
                changes[f.Path] = value;
            }

            SaveResult res = await _service.SaveSettingsAndDeployAsync(changes);
            if (res.Ok)
            {
                Feedback.Show(FeedbackSeverity.Success, "设置已保存并开始重新部署", "新参数将在几秒内部署完成后生效。");
                return;
            }

            foreach (SettingFieldViewModel f in Fields)
            {
                if (res.FieldErrors.TryGetValue(f.Path, out string? msg)) f.ErrorMessage = msg;
            }
            Feedback.Show(FeedbackSeverity.Error, "保存设置未通过", "请检查下方标红的字段提示，你刚才输入的内容已完整保留。");
        });

    partial void OnAiEnabledChanged(bool value)
    {
        if (_suppressAiToggle) return;
        _ = SetAiEnabledAsync(value);
    }

    /// <summary>用户切换 AI 开关时调用；不置忙碌态，失败时保留用户的开关位置并给出提示。</summary>
    public Task SetAiEnabledAsync(bool enabled) =>
        GuardedAsync(async () =>
        {
            var (ok, error) = await _service.SetAiEnabledAsync(enabled);
            Feedback.Show(
                ok ? FeedbackSeverity.Success : FeedbackSeverity.Warning,
                ok ? "AI 开关已更新" : "AI 状态更新失败",
                ok ? (enabled ? "已启用本地 AI 重排。" : "已关闭本地 AI 重排，当前按纯 Rime 运行。") : (error ?? "未知错误"));
        });

    [RelayCommand]
    private Task ResetBreakerAsync() =>
        BusyAsync(async () =>
        {
            var (ok, error) = await _service.ResetAiBreakerAsync();
            if (ok)
            {
                Feedback.Show(FeedbackSeverity.Success, "已解除 AI 熔断", "计数已清零，模型将在下次输入时重新启用。");
                await _status.RefreshStatusAsync();
                BindAiStatus(_status.CurrentStatus);
            }
            else
            {
                Feedback.Show(FeedbackSeverity.Error, "解除熔断失败", error ?? "未知错误");
            }
        });
}
