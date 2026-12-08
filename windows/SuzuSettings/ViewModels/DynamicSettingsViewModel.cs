using System.Collections.ObjectModel;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>
/// 动态设置页。“输入功能”页（safeOnly = true）只显示安全字段；
/// “AI 与排序”页（safeOnly = false）显示其余字段，并带本地 AI 开关与熔断解除。
/// 可再按分组筛选：“快捷键”页只显示快捷键分组，“输入功能”页把它排除。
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
        bool safeOnly,
        string? onlyGroup = null,
        string? excludeGroup = null)
        : base(feedback, busy)
    {
        _service = service;
        _status = status;
        SafeOnly = safeOnly;
        _onlyGroup = onlyGroup;
        _excludeGroup = excludeGroup;
    }

    private readonly string? _onlyGroup;
    private readonly string? _excludeGroup;

    public bool SafeOnly { get; }

    /// <summary>字段下方的只读说明（“快捷键”页用）。</summary>
    public IReadOnlyList<ShortcutRefGroup> ReferenceGroups { get; init; } = Array.Empty<ShortcutRefGroup>();
    public bool HasReference => ReferenceGroups.Count > 0;
    public bool ShowAiHeader => !SafeOnly;

    /// <summary>改动后等多久再保存。连续点数值框时只在停下后保存一次。</summary>
    public TimeSpan SaveDelay { get; set; } = TimeSpan.FromMilliseconds(600);

    /// <summary>最近一次排队的自动保存（测试用来等待它完成）。</summary>
    public Task PendingSave { get; private set; } = Task.CompletedTask;

    private CancellationTokenSource? _saveCts;

    /// <summary>保存一次只跑一个：上一次的 IPC 没回来时，新的改动等它结束再发，避免旧值后到覆盖新值。</summary>
    private readonly SemaphoreSlim _saveGate = new(1, 1);

    /// <summary>上次成功保存（或从服务端读到）的值，只把变了的字段发给服务端。</summary>
    private readonly Dictionary<string, object?> _saved = new();

    /// <summary>字段列表。每次加载换一个新列表，原因见 <see cref="ModelsViewModel.Items"/>。</summary>
    [ObservableProperty]
    private ObservableCollection<SettingFieldViewModel> _fields = new();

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

        foreach (SettingFieldViewModel old in Fields) old.ValueChanged -= OnFieldValueChanged;
        var next = new ObservableCollection<SettingFieldViewModel>();
        _saved.Clear();
        string? lastGroup = null;
        foreach (SettingFieldMeta meta in fields.Where(f => f.Safe == SafeOnly &&
                     (_onlyGroup == null || f.Group == _onlyGroup) &&
                     (_excludeGroup == null || f.Group != _excludeGroup)))
        {
            string? header = null;
            if (meta.Group != lastGroup && !string.IsNullOrEmpty(meta.Group))
            {
                header = meta.Group;
                lastGroup = meta.Group;
            }
            SettingFieldViewModel field = SettingFieldViewModel.Create(meta, values, header);
            if (field.TryCollect(out object? v)) _saved[field.Path] = v;
            field.ValueChanged += OnFieldValueChanged;
            next.Add(field);
        }
        Fields = next;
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

    private void OnFieldValueChanged(object? sender, EventArgs e)
    {
        OnPropertyChanged(nameof(CanResetDefaults));
        _saveCts?.Cancel();
        _saveCts?.Dispose();
        var cts = new CancellationTokenSource();
        _saveCts = cts;
        PendingSave = SaveAfterDelayAsync(cts.Token);
    }

    private async Task SaveAfterDelayAsync(CancellationToken cancellationToken, TimeSpan? delay = null)
    {
        try
        {
            await Task.Delay(delay ?? SaveDelay, cancellationToken);
        }
        catch (OperationCanceledException)
        {
            return;
        }
        await _saveGate.WaitAsync();
        try
        {
            // 排队期间又有新改动：交给更新的那次保存，它会带上全部最新值。
            if (cancellationToken.IsCancellationRequested) return;
            await GuardedAsync(SaveChangesAsync);
        }
        finally
        {
            _saveGate.Release();
        }
    }

    /// <summary>
    /// 改动即时保存：只发变了的字段，写入覆盖文件后由核心热重载，无需重新部署。
    /// </summary>
    private async Task SaveChangesAsync()
    {
        var changes = new Dictionary<string, object?>();
        foreach (SettingFieldViewModel f in Fields)
        {
            f.ClearError();
            if (!f.TryCollect(out object? value)) return;   // 数值框清空：标红，等用户填好
            if (!_saved.TryGetValue(f.Path, out object? old) || !Equals(old, value))
            {
                changes[f.Path] = value;
            }
        }
        if (changes.Count == 0) return;

        SaveResult res = await _service.SaveSettingsAsync(changes);
        if (res.Ok)
        {
            // 成功不弹提示：改动即生效，值就显示在控件上。
            foreach (var kv in changes) _saved[kv.Key] = kv.Value;
            return;
        }

        int marked = 0;
        foreach (SettingFieldViewModel f in Fields)
        {
            if (res.FieldErrors.TryGetValue(f.Path, out string? msg))
            {
                f.ErrorMessage = msg;
                marked++;
            }
        }
        // 只有真的标红了字段才让用户看下方；整体错误（如只读会话）直接写在提示里。
        string? general = res.FieldErrors
            .Where(kv => !Fields.Any(f => f.Path == kv.Key))
            .Select(kv => kv.Value)
            .FirstOrDefault();
        Feedback.Show(FeedbackSeverity.Error, "设置没有保存", marked > 0
            ? "请看下方标红的提示。"
            : ErrorLog.FirstLine(general ?? res.ErrorMessage ?? "输入法服务没有响应。"));
    }

    /// <summary>本页有没有和默认值不同的字段。“恢复默认”按钮据此启用。</summary>
    public bool CanResetDefaults => Fields.Any(f => !f.IsDefault);

    partial void OnFieldsChanged(ObservableCollection<SettingFieldViewModel> value) =>
        OnPropertyChanged(nameof(CanResetDefaults));

    /// <summary>把本页显示的字段全部恢复为默认值，并立即保存一次。</summary>
    [RelayCommand]
    private Task ResetDefaultsAsync()
    {
        foreach (SettingFieldViewModel f in Fields) f.ResetToDefault();
        _saveCts?.Cancel();
        _saveCts?.Dispose();
        var cts = new CancellationTokenSource();
        _saveCts = cts;
        PendingSave = SaveAfterDelayAsync(cts.Token, TimeSpan.Zero);
        return PendingSave;
    }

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
            // 成功时开关位置和状态文字已经说明结果，只在失败时提示。
            if (!ok) Feedback.Show(FeedbackSeverity.Warning, "AI 状态更新失败", error ?? "未知错误");
            // 以服务端的实际状态为准：失败时开关回到原位，成功时状态文字跟着更新。
            try
            {
                await _status.RefreshStatusAsync();
            }
            catch
            {
                // 刷新失败时下面按请求结果回退
            }
            if (_status.CurrentStatus != null)
            {
                BindAiStatus(_status.CurrentStatus);
            }
            else if (!ok)
            {
                _suppressAiToggle = true;
                try { AiEnabled = !enabled; }
                finally { _suppressAiToggle = false; }
            }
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
