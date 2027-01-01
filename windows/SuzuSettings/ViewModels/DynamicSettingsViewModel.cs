using System.Collections.ObjectModel;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>
/// 动态设置页。“输入功能”页（safeOnly = true）只显示安全字段；
/// “AI 与排序”页（safeOnly = false）显示其余字段，并带本地 AI 开关与熔断解除。
/// 可再按分组筛选：“快捷键”页只显示快捷键与输入工具两组，“输入功能”页把它们排除。
/// 也可按字段筛选：动态个人词汇的开关只在“个人词汇系统”页显示。
/// </summary>
public sealed partial class DynamicSettingsViewModel : PageViewModelBase
{
    private readonly ISettingsService _service;
    private readonly IStatusSource _status;
    private readonly SettingsSnapshotStore _snapshots;
    private bool _suppressAiToggle;

    public DynamicSettingsViewModel(
        ISettingsService service,
        IFeedbackService feedback,
        IBusyService busy,
        IStatusSource status,
        bool safeOnly,
        IReadOnlyList<string>? onlyGroups = null,
        IReadOnlyList<string>? excludeGroups = null,
        SettingsSnapshotStore? snapshots = null,
        ShuangpinMemory? shuangpinMemory = null,
        string? onlyPath = null,
        string? excludePath = null)
        : base(feedback, busy)
    {
        _shuangpinMemory = shuangpinMemory ?? new ShuangpinMemory();
        _service = service;
        _snapshots = snapshots ?? new SettingsSnapshotStore(service);
        _status = status;
        SafeOnly = safeOnly;
        _onlyGroups = onlyGroups;
        _excludeGroups = excludeGroups;
        _onlyPath = onlyPath;
        _excludePath = excludePath;
    }

    private readonly IReadOnlyList<string>? _onlyGroups;
    private readonly IReadOnlyList<string>? _excludeGroups;
    private readonly string? _onlyPath;
    private readonly string? _excludePath;

    public bool SafeOnly { get; }

    /// <summary>字段下方的只读说明（“快捷键”页用）。</summary>
    public IReadOnlyList<ShortcutRefGroup> ReferenceGroups { get; init; } = Array.Empty<ShortcutRefGroup>();
    public bool HasReference => ReferenceGroups.Count > 0;

    /// <summary>候选窗大小和“英文状态”一组，只在“输入功能”页有。</summary>
    public InputPrefs? English { get; init; }
    public bool HasEnglish => English != null;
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

    /// <summary>字段列表。字段集合变了才换一个新列表（不原地清空，原因见 <see cref="ModelsViewModel.Items"/>）；只是值变了就原地更新。</summary>
    [ObservableProperty]
    private ObservableCollection<SettingFieldViewModel> _fields = new();

    [ObservableProperty]
    private string _aiStatusSummary = "全程离线，不上传输入内容";

    [ObservableProperty]
    private bool _aiEnabled = true;

    [ObservableProperty]
    private bool _canResetBreaker;

    /// <summary>正在从服务读取设置。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(ShowSkeleton))]
    private bool _isLoading;

    /// <summary>读取失败时页内显示的说明；空串表示没有错误。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasLoadError))]
    private string _loadError = "";

    public bool HasLoadError => LoadError.Length > 0;

    /// <summary>最近一次保存失败的原因，保存成功后清空。使用引导的对话框挡住主窗口的提示，在引导里显示它。</summary>
    [ObservableProperty]
    private string _saveError = "";

    /// <summary>还没有任何数据、正在读取时显示骨架屏。有快照时直接显示快照，不显示骨架屏。</summary>
    public bool ShowSkeleton => IsLoading && Fields.Count == 0;

    /// <summary>
    /// 切到本页时调用。导航不等数据：有共享快照就立即显示（与进场动画同一帧），
    /// 没有就显示骨架屏；再在后台读取最新值，只更新变了的控件。
    /// </summary>
    protected override async Task OnActivateAsync(CancellationToken cancellationToken)
    {
        BindAiStatus(_status.CurrentStatus);
        if (_snapshots.Current is { } cached) Apply(cached);

        IsLoading = true;
        SettingsSnapshot? fresh;
        try
        {
            fresh = await _snapshots.RefreshAsync();
        }
        finally
        {
            if (!cancellationToken.IsCancellationRequested) IsLoading = false;
        }
        // 用户已切到别的页：这次结果不再套用（快照本身已更新，下次进来直接用）
        if (cancellationToken.IsCancellationRequested) return;

        if (fresh == null)
        {
            LoadError = Fields.Count == 0
                ? "无法读取设置：输入法服务没有响应。在任意输入框打字会启动服务，之后点“重试”。"
                : "无法从输入法服务读取最新设置，下面是上次读到的值。";
            return;
        }
        LoadError = "";
        Apply(fresh);
        _activation = cancellationToken;
        RestartShuangpinWatch();
    }

    [RelayCommand]
    private Task RetryAsync() => ActivateAsync(CancellationToken.None);

    private IEnumerable<SettingFieldMeta> Visible(SettingsSnapshot snapshot) =>
        snapshot.Fields.Where(f => f.Safe == SafeOnly &&
            (_onlyGroups == null || _onlyGroups.Contains(f.Group)) &&
            (_excludeGroups == null || !_excludeGroups.Contains(f.Group)) &&
            (_onlyPath == null || f.Path == _onlyPath) &&
            (_excludePath == null || f.Path != _excludePath));

    /// <summary>
    /// 套用快照。字段没变（同样的字段、同样的顺序）时原地更新值，控件不重建；
    /// 用户正在改、还没保存的字段不覆盖。字段变了才换整个列表。
    /// </summary>
    private void Apply(SettingsSnapshot snapshot)
    {
        List<SettingFieldMeta> metas = Visible(snapshot).ToList();
        if (Fields.Count == metas.Count && Fields.Select(f => (f.Path, f.IsAvailable)).SequenceEqual(metas.Select(m => (m.Path, m.Available))))
        {
            foreach (SettingFieldViewModel f in Fields)
            {
                if (HasUnsavedEdit(f)) continue;
                if (f.ApplyServerValue(snapshot.Values) && f.TryCollect(out object? v)) _saved[f.Path] = v;
            }
            OnPropertyChanged(nameof(CanResetDefaults));
            UpdateDependencies();
            UpdateRawPreeditShown();
            return;
        }

        foreach (SettingFieldViewModel old in Fields) old.ValueChanged -= OnFieldValueChanged;
        var next = new ObservableCollection<SettingFieldViewModel>();
        _saved.Clear();
        string? lastGroup = null;
        foreach (SettingFieldMeta meta in metas)
        {
            string? header = null;
            if (meta.Group != lastGroup && !string.IsNullOrEmpty(meta.Group))
            {
                header = meta.Group;
                lastGroup = meta.Group;
            }
            SettingFieldViewModel field = SettingFieldViewModel.Create(meta, snapshot.Values, header);
            if (field.TryCollect(out object? v)) _saved[field.Path] = v;
            field.ValueChanged += OnFieldValueChanged;
            next.Add(field);
        }
        Fields = next;
        UpdateDependencies();
    }

    private const string MixedModePath = "llm_rerank/mixed_mode";
    private const string MixedAmbiguousPath = "llm_rerank/mixed_ambiguous";
    private const int MixedModeBoth = 2;
    private const string CodeSchemePath = "suzu_table/scheme";
    private const string CodeMixedPath = "suzu_table/mixed_pinyin";

    /// <summary>“增强英文识别”只作用于小写混输：混输模式不是“大小写”时置灰（值保留）。混输模式不在本页时不限制。</summary>
    private void UpdateDependencies()
    {
        var mode = Fields.OfType<ChoiceFieldViewModel>().FirstOrDefault(f => f.Path == MixedModePath);
        var ambiguous = Fields.OfType<BoolFieldViewModel>().FirstOrDefault(f => f.Path == MixedAmbiguousPath);
        if (ambiguous != null) ambiguous.DependencyMet = mode == null || mode.SelectedIndex == MixedModeBoth;
        // “拼音混输”只在选了码表方案时有用
        var scheme = Fields.OfType<ChoiceFieldViewModel>().FirstOrDefault(f => f.Path == CodeSchemePath);
        var codeMixed = Fields.OfType<BoolFieldViewModel>().FirstOrDefault(f => f.Path == CodeMixedPath);
        if (codeMixed != null) codeMixed.DependencyMet = scheme == null || scheme.SelectedIndex > 0;
    }

    /// <summary>控件上的值与最近保存的值不同：用户改了、保存还没完成（或数值框正被清空重填）。</summary>
    private bool HasUnsavedEdit(SettingFieldViewModel f)
    {
        if (f is NumberFieldViewModel n && (double.IsNaN(n.Number) || n.IsOutOfRange)) return true;
        if (f is KeyFieldViewModel { IsRecording: true }) return true;
        return f.TryCollect(out object? v) && (!_saved.TryGetValue(f.Path, out object? old) || !Equals(old, v));
    }
    public void BindAiStatus(ServerStatusInfo? status)
    {
        if (SafeOnly || status == null) return;
        AiStatusSummary = $"{status.AiLabel} · 全程离线，不上传输入内容";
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
        if (sender is ChoiceFieldViewModel) UpdateDependencies();
        if (sender is ChoiceFieldViewModel { Path: ShuangpinState.SchemePath } sp) OnShuangpinChanged(sp);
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
    /// 改动即时保存：只发变了的字段，写入覆盖文件后由核心自动换上。
    /// </summary>
    private async Task SaveChangesAsync()
    {
        var changes = new Dictionary<string, object?>();
        foreach (SettingFieldViewModel f in Fields)
        {
            f.ClearError();
            if (!f.TryCollect(out object? value)) return;   // 数值框清空或超范围：标红，等用户填好
            if (!_saved.TryGetValue(f.Path, out object? old) || !Equals(old, value))
            {
                changes[f.Path] = value;
            }
        }
        if (changes.Count == 0) return;

        SaveResult res = await _service.SaveSettingsAsync(changes);
        SaveError = res.Ok ? "" : ErrorLog.FirstLine(res.FieldErrors.Values.FirstOrDefault() ?? res.ErrorMessage ?? "输入法服务没有响应。");
        if (res.Ok)
        {
            foreach (var kv in changes) _saved[kv.Key] = kv.Value;
            _snapshots.ApplySaved(changes);
            // 数字框显示的可能还是编辑中的文本。只在服务端确认后提示实际写入值。
            if (changes.Count == 1 &&
                Fields.OfType<NumberFieldViewModel>().FirstOrDefault(f => changes.ContainsKey(f.Path)) is { } number &&
                number.TryCollect(out var current) && Equals(current, changes[number.Path]))
            {
                Feedback.Show(FeedbackSeverity.Success, "已保存", $"{number.Label} {current}");
            }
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
        // 复选框没有自己的报错行：错误显示在所在卡片上
        foreach (BoolFieldViewModel host in DisplayFields.OfType<BoolFieldViewModel>())
        {
            BoolFieldViewModel? bad = host.InlineOptions.FirstOrDefault(o => o.HasError);
            if (bad != null && !host.HasError) host.ErrorMessage = $"{bad.Label}：{bad.ErrorMessage}";
        }
        // 只有真的标红了字段才让用户看下方；整体错误（如只读会话）直接写在提示里。
        string? general = res.FieldErrors
            .Where(kv => !Fields.Any(f => f.Path == kv.Key))
            .Select(kv => kv.Value)
            .FirstOrDefault();
        Feedback.Show(FeedbackSeverity.Error, "设置没有保存", marked > 0
            ? "见标红项"
            : ErrorLog.FirstLine(general ?? res.ErrorMessage ?? "输入法服务没有响应。"));
    }

    private const string ShuangpinSchemePath = "suzu_shuangpin/scheme";
    private const string ShuangpinRawPreeditPath = "suzu_shuangpin/raw_preedit";

    /// <summary>本页有没有和默认值不同的字段。“恢复默认”按钮据此启用。</summary>
    public bool CanResetDefaults => Fields.Any(f => !f.IsDefault);

    /// <summary>以复选框并进上一张开关卡片的字段路径前缀。</summary>
    private const string InlineOptionPrefix = "suzu_fuzzy/";

    /// <summary>
    /// 页面上逐张显示的卡片。与 <see cref="Fields"/> 相同，只是 <see cref="InlineOptionPrefix"/> 开头的开关
    /// 并进同组前一张开关卡片（<see cref="BoolFieldViewModel.InlineOptions"/>），不再各占一张。
    /// </summary>
    public IReadOnlyList<SettingFieldViewModel> DisplayFields { get; private set; } = Array.Empty<SettingFieldViewModel>();

    internal static IReadOnlyList<SettingFieldViewModel> BuildDisplayFields(IEnumerable<SettingFieldViewModel> fields)
    {
        var shown = new List<SettingFieldViewModel>();
        BoolFieldViewModel? host = null;
        List<BoolFieldViewModel>? options = null;
        void Flush()
        {
            if (host != null) host.InlineOptions = options is { Count: > 0 } ? options : Array.Empty<BoolFieldViewModel>();
            host = null;
            options = null;
        }
        foreach (SettingFieldViewModel f in fields)
        {
            if (!f.IsShown) continue;
            if (f is BoolFieldViewModel b && b.Path.StartsWith(InlineOptionPrefix, StringComparison.Ordinal) &&
                host != null && b.Meta.Group == host.Meta.Group && !b.HasGroupHeader)
            {
                (options ??= new List<BoolFieldViewModel>()).Add(b);
                continue;
            }
            Flush();
            if (f is BoolFieldViewModel nextHost && !nextHost.Path.StartsWith(InlineOptionPrefix, StringComparison.Ordinal))
                host = nextHost;
            shown.Add(f);
        }
        Flush();
        return shown;
    }

    partial void OnFieldsChanged(ObservableCollection<SettingFieldViewModel> value)
    {
        UpdateRawPreeditShown(rebuild: false);
        DisplayFields = BuildDisplayFields(value);
        OnPropertyChanged(nameof(DisplayFields));
        OnPropertyChanged(nameof(CanResetDefaults));
        OnPropertyChanged(nameof(ShowSkeleton));
    }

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
                Feedback.Show(FeedbackSeverity.Success, "已恢复 AI 排序", "");
                await _status.RefreshStatusAsync();
                BindAiStatus(_status.CurrentStatus);
            }
            else
            {
                Feedback.Show(FeedbackSeverity.Error, "没能恢复 AI 排序", error ?? "未知错误");
            }
        });
}
