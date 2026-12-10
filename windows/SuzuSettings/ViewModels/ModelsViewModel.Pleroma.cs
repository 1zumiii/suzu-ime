using System.Collections.ObjectModel;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>模型库（pleroma/library.json）里的一个模型：单模型列表里的一行，或“模型管理”里的一行。</summary>
public sealed partial class LibraryRowViewModel : ObservableObject
{
    public LibraryRowViewModel(PleromaModel model, ModelsViewModel owner)
    {
        Model = model;
        UseCommand = new AsyncRelayCommand(() => owner.UseLibrarySingleAsync(model.Id));
        DeleteCommand = new AsyncRelayCommand(() => owner.RemoveLibraryModelAsync(model), () => ShowDeleteButton);
        DownloadCommand = new AsyncRelayCommand(() => owner.DownloadLibraryModelAsync(model), () => Model.CanDownload);
        PartialProgress = model.Available ? 0 : owner.LibraryPartialProgress(model);
    }

    /// <summary>上次没下完的进度（0~1）。大于 0 时“下载”显示为“继续下载”。</summary>
    public double PartialProgress { get; }

    public string DownloadButtonText => PartialProgress > 0 ? "继续下载" : "下载";

    public PleromaModel Model { get; }

    public string Title => Model.Title;

    public string StateText => Model.Available ? "已下载"
        : PartialProgress > 0 ? $"已下载 {(int)Math.Floor(PartialProgress * 100)}%，可以继续下载" : "未下载";

    /// <summary>名称下面的一行：说明 · 大小 · 状态。</summary>
    public string Detail => string.Join(" · ", new[] { Model.Note, Model.SizeText, StateText }.Where(s => s.Length > 0));

    /// <summary>单模型模式下正在单独使用它。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(ShowUseButton))]
    private bool _isSelected;

    /// <summary>正在单独使用，或是 Syzygy 组合里的一个。“模型管理”里据此显示“正在使用”、不给删。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(ShowDeleteButton))]
    private bool _inUse;

    partial void OnInUseChanged(bool value) => DeleteCommand.NotifyCanExecuteChanged();

    public bool ShowUseButton => !IsSelected;

    public bool ShowDeleteButton => Model.Available && !InUse;

    public bool ShowDownloadButton => !Model.Available;

    /// <summary>还没发布下载地址时，“下载”按钮禁用，悬停说明原因（null 不弹提示）。</summary>
    public string? DownloadTooltip => Model.CanDownload ? null : ModelsViewModel.DownloadUnpublishedText;

    public string DeleteConfirmText => $"删除 {Title}？再次使用时需要重新下载。";

    public IAsyncRelayCommand UseCommand { get; }

    public IAsyncRelayCommand DeleteCommand { get; }

    public IAsyncRelayCommand DownloadCommand { get; }
}

// 模型页的推理模式：单模型，或两个模型按权重组合（Syzygy）。照 Mac 端
// macos/SuzuSettings/Sources/Models/ModelSettingsView.swift 与 PleromaView.swift 的取舍、顺序和文案。
//
// 和 Mac 不同的一处（用户 2026-12-10 定）：切到 Syzygy 不要求先有两个已下载的模型。模式照常切换，
// 下拉框列出模型库里的全部模型，没下载的旁边有下载图标，选中时提示下载。两个都下载好之前是“草稿”：
// 选择只记在设置页里，输入法继续用原来的模型；两个都齐了才写入并启用组合。
public sealed partial class ModelsViewModel
{
    public const int SingleMode = 0;
    public const int SyzygyMode = 1;

    public const string DownloadUnpublishedText = "下载地址尚未发布。拿到模型文件后，可以放进模型库文件夹。";

    private readonly IPleromaService? _pleroma;
    private readonly IFolderLauncher? _launcher;
    private PleromaLibrary? _library;
    private PleromaSelection? _selection;
    private bool _suppress;
    private CancellationTokenSource? _weightCts;

    // 草稿：用户切到了 Syzygy，但选的两个模型还没都下载好（见文件头）
    private bool _draft;
    private string _draftA = "";
    private string _draftB = "";

    /// <summary>在组合的下拉框里选了没下载的模型。页面弹出下载提示（ContentDialog）。</summary>
    public event Action<PleromaModel>? DownloadPrompt;

    /// <summary>服务端的 AI 开关（ai.set_enabled），和“AI 与排序”页是同一个。</summary>
    [ObservableProperty]
    private bool _aiEnabled = true;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(IsSyzygy))]
    [NotifyPropertyChangedFor(nameof(IsSingle))]
    private int _modeIndex = SingleMode;

    public bool IsSyzygy => ModeIndex == SyzygyMode;

    public bool IsSingle => ModeIndex != SyzygyMode;

    /// <summary>组合下拉框里的模型：模型库里的全部模型，没下载的带下载图标。</summary>
    [ObservableProperty]
    private ObservableCollection<PleromaModel> _modelChoices = new();

    [ObservableProperty]
    private int _indexA = -1;

    [ObservableProperty]
    private int _indexB = -1;

    /// <summary>预设名，最后一项是“自定义”。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(PresetTitle))]
    [NotifyPropertyChangedFor(nameof(HasPresets))]
    private ObservableCollection<string> _presetNames = new() { "自定义" };

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(PresetTitle))]
    private int _presetIndex;

    /// <summary>组合卡片的大标题：与当前组合一致的预设名，否则“自定义”。点它切换预设。</summary>
    public string PresetTitle => PresetIndex >= 0 && PresetIndex < PresetNames.Count ? PresetNames[PresetIndex] : "自定义";

    /// <summary>有可用的预设（两个模型都已下载）。</summary>
    public bool HasPresets => PresetNames.Count > 1;

    /// <summary>名录里的全部预设，含模型还没下载的（预设菜单里列出，选它时提示下载）。</summary>
    public IReadOnlyList<PleromaPreset> AllPresets => _library?.Presets ?? new List<PleromaPreset>();

    /// <summary>预设还缺的模型（没下载的），按 A、B 的顺序。</summary>
    public IReadOnlyList<PleromaModel> MissingModels(PleromaPreset p) =>
        new[] { p.A, p.B }.Select(FindModel).Where(m => m is { Available: false }).Select(m => m!).ToList();

    /// <summary>在预设菜单里选了一个预设：两个模型都在就切过去，否则提示下载缺的那个。</summary>
    public void ChoosePreset(PleromaPreset p)
    {
        IReadOnlyList<PleromaModel> missing = MissingModels(p);
        if (missing.Count > 0)
        {
            DownloadPrompt?.Invoke(missing[0]);
            return;
        }
        int i = AvailablePresets.FindIndex(x => x.A == p.A && x.B == p.B && Math.Abs(x.WeightA - p.WeightA) < 0.005);
        if (i >= 0) PresetIndex = i;
    }

    /// <summary>可选作基础模型（A）的：模型库里的通才；一个通才都没有时列出全部（同 Mac）。</summary>
    public IReadOnlyList<PleromaModel> BaseModelChoices =>
        ModelChoices.Any(m => m.IsGeneralist) ? ModelChoices.Where(m => m.IsGeneralist).ToList() : ModelChoices.ToList();

    /// <summary>比例条两端的说明：“模型 A · 40%”、“60% · 模型 B”。</summary>
    public string WeightLabelA => $"{(TitleA.Length > 0 ? TitleA : "模型 A")} · {Math.Round(WeightPercent)}%";

    public string WeightLabelB => $"{100 - Math.Round(WeightPercent)}% · {(TitleB.Length > 0 ? TitleB : "模型 B")}";

    /// <summary>控制条上的权重：“40% : 60%”。</summary>
    public string WeightRatioText => $"{Math.Round(WeightPercent)}% : {100 - Math.Round(WeightPercent)}%";

    /// <summary>选基础模型（A）或协同模型（B）。没下载的提示下载，两边选成同一个时互换。</summary>
    public void SelectModel(bool isA, PleromaModel m)
    {
        int i = ModelChoices.IndexOf(m);
        if (i < 0) return;
        if (isA) IndexA = i;
        else IndexB = i;
    }

    /// <summary>模型 A 的权重，0～100。滑块拖动时先改这里，停下片刻再写入。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(WeightAText))]
    [NotifyPropertyChangedFor(nameof(WeightBText))]
    [NotifyPropertyChangedFor(nameof(WeightLabelA))]
    [NotifyPropertyChangedFor(nameof(WeightLabelB))]
    [NotifyPropertyChangedFor(nameof(WeightRatioText))]
    [NotifyPropertyChangedFor(nameof(WeightPercentB))]
    private double _weightPercent = 50;

    /// <summary>协同模型（B）的权重，0～100。</summary>
    public double WeightPercentB => 100 - WeightPercent;

    public string WeightAText => $"A · {Math.Round(WeightPercent)}%";

    public string WeightBText => $"{100 - Math.Round(WeightPercent)}% · B";

    public string TitleA => IndexA >= 0 && IndexA < ModelChoices.Count ? ModelChoices[IndexA].Title : "";

    public string TitleB => IndexB >= 0 && IndexB < ModelChoices.Count ? ModelChoices[IndexB].Title : "";

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasPleromaStatus))]
    private string _pleromaStatusText = "";

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(PleromaStatusGlyph))]
    private bool _pleromaStatusOk;

    public bool HasPleromaStatus => PleromaStatusText.Length > 0;

    /// <summary>状态同时用图标和文字表示：已加载打勾，其余是时钟。</summary>
    public string PleromaStatusGlyph => PleromaStatusOk ? "" : "";

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasPleromaError))]
    private string _pleromaError = "";

    public bool HasPleromaError => PleromaError.Length > 0;

    /// <summary>单模型列表里额外列出的模型库通才（与下载模型同名的不重复列）。</summary>
    [ObservableProperty]
    private ObservableCollection<LibraryRowViewModel> _libraryRows = new();

    /// <summary>“模型管理”里列出的模型库模型（与下载模型同名的不重复列）。</summary>
    [ObservableProperty]
    private ObservableCollection<LibraryRowViewModel> _managerLibraryRows = new();

    /// <summary>
    /// “模型管理”对话框里的提示（删除、下载的结果）。对话框开着时窗口底部的反馈条被挡住，所以写在对话框里。
    /// </summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasManagerMessage))]
    private string _managerMessage = "";

    [ObservableProperty]
    private bool _managerMessageIsError;

    public bool HasManagerMessage => ManagerMessage.Length > 0;

    /// <summary>正在下载的模型库模型（id），没有时为空。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(IsLibraryDownloading))]
    private string _libraryDownloadingId = "";

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(LibraryDownloadPercent))]
    private double _libraryDownloadProgress;

    public bool IsLibraryDownloading => LibraryDownloadingId.Length > 0;

    private CancellationTokenSource? _libraryDownloadCts;

    /// <summary>停止正在进行的模型库下载。已下的部分保留，再点“继续下载”接着下。</summary>
    [RelayCommand]
    private void CancelLibraryDownload() => _libraryDownloadCts?.Cancel();

    internal double LibraryPartialProgress(PleromaModel m) =>
        _downloader == null || !m.CanDownload ? 0 : _downloader.PartialProgress(PleromaDownloads.ToCatalogItem(m));

    public double LibraryDownloadPercent => LibraryDownloadProgress * 100.0;

    public bool HasPleroma => _pleroma != null;

    private List<PleromaModel> AvailableModels =>
        _library?.Models.Where(m => m.Available).ToList() ?? new List<PleromaModel>();

    private List<PleromaPreset> AvailablePresets
    {
        get
        {
            var ids = new HashSet<string>(AvailableModels.Select(m => m.Id), StringComparer.Ordinal);
            return _library?.Presets.Where(p => ids.Contains(p.A) && ids.Contains(p.B)).ToList() ?? new List<PleromaPreset>();
        }
    }

    /// <summary>模型库接管了推理：单独使用模型库里的模型，或 Syzygy 组合。</summary>
    private bool LibraryInCharge =>
        _selection is { Enabled: true } s && (s.Mode == "fused" || s.IdSingle.Length > 0);

    private PleromaModel? FindModel(string id) => _library?.Models.FirstOrDefault(m => m.Id == id);

    private bool IsAvailable(string id) => FindModel(id) is { Available: true };

    private void RefreshAiEnabled()
    {
        int? state = _status?.CurrentStatus?.AiState;
        if (state == null) return;
        _suppress = true;
        try { AiEnabled = state != 0; }
        finally { _suppress = false; }
    }

    /// <summary>重读模型库与当前选择。full 时连清单和权重一起重读，否则只看选择与加载状态（页面打开时每秒一次）。</summary>
    internal async Task RefreshPleromaAsync(bool full)
    {
        if (_pleroma == null) return;
        if (full)
        {
            PleromaLibrary? lib = await _pleroma.LibraryAsync();
            if (lib != null)
            {
                _library = lib;
                RebuildChoices();
                RebuildLibraryRows();
            }
        }
        PleromaSelection? sel = await _pleroma.ReadAsync();
        if (sel != null) ApplySelection(sel, full);
    }

    /// <summary>页面打开时每秒调用一次：加载状态由输入法写入，切换开关后也在这里跟上。</summary>
    public Task PollAsync() => GuardedAsync(() => RefreshPleromaAsync(full: false));

    private void RebuildChoices()
    {
        List<PleromaModel> all = _library?.Models.ToList() ?? new List<PleromaModel>();
        _suppress = true;
        try
        {
            // 下载状态变了也要换新列表（下拉框里的下载图标跟着变）
            if (!ModelChoices.Select(m => (m.Id, m.Available)).SequenceEqual(all.Select(m => (m.Id, m.Available))))
            {
                ModelChoices = new ObservableCollection<PleromaModel>(all);
            }
            var names = AvailablePresets.Select(p => p.Name).Append("自定义").ToList();
            if (!PresetNames.SequenceEqual(names)) PresetNames = new ObservableCollection<string>(names);
        }
        finally
        {
            _suppress = false;
        }
    }

    private void RebuildLibraryRows()
    {
        // “模型”页已列出的不再重复列：两份名录的 id 大小写不同（PG200 / pg200），所以按 id（不分大小写）或同一文件名认
        var catalogIds = new HashSet<string>(Items.Select(c => c.Item.Id), StringComparer.OrdinalIgnoreCase);
        var catalogFiles = new HashSet<string>(Items.Select(c => c.Item.File).Where(f => f.Length > 0), StringComparer.OrdinalIgnoreCase);
        List<PleromaModel> all = _library?.Models.Where(m => !catalogIds.Contains(m.Id) && !catalogFiles.Contains(m.File)).ToList()
                                 ?? new List<PleromaModel>();
        List<PleromaModel> singles = all.Where(m => m.Available && m.IsGeneralist).ToList();
        if (!LibraryRows.Select(r => r.Model).SequenceEqual(singles))
        {
            LibraryRows = new ObservableCollection<LibraryRowViewModel>(singles.Select(m => new LibraryRowViewModel(m, this)));
        }
        if (!ManagerLibraryRows.Select(r => r.Model).SequenceEqual(all))
        {
            ManagerLibraryRows = new ObservableCollection<LibraryRowViewModel>(all.Select(m => new LibraryRowViewModel(m, this)));
        }
        MarkLibraryRows();
    }

    private void MarkLibraryRows()
    {
        PleromaSelection? s = _selection;
        bool single = s is { Enabled: true, Mode: "single" };
        bool fused = s is { Enabled: true, Mode: "fused" };
        foreach (LibraryRowViewModel r in LibraryRows.Concat(ManagerLibraryRows))
        {
            r.IsSelected = single && s!.IdSingle == r.Model.Id;
            r.InUse = r.IsSelected || (fused && (s!.IdA == r.Model.Id || s.IdB == r.Model.Id));
        }
    }

    private void ApplyOverride()
    {
        bool overridden = LibraryInCharge;
        foreach (ModelItemViewModel card in Items) card.Overridden = overridden;
    }

    private void ApplySelection(PleromaSelection sel, bool full)
    {
        _selection = sel;
        // 别处（Mac、另一个设置窗口）已经启用了组合：草稿作废，以文件为准
        if (_draft && sel is { Enabled: true, Mode: "fused" }) _draft = false;
        _suppress = true;
        try
        {
            ModeIndex = _draft || (sel.Enabled && sel.Mode == "fused") ? SyzygyMode : SingleMode;
            IndexA = IndexOfChoice(_draft ? _draftA : sel.IdA);
            IndexB = IndexOfChoice(_draft ? _draftB : sel.IdB);
            if (full) WeightPercent = Math.Round(sel.WeightA * 100);
            PresetIndex = CurrentPresetIndex();
        }
        finally
        {
            _suppress = false;
        }
        OnPropertyChanged(nameof(TitleA));
        OnPropertyChanged(nameof(TitleB));
        OnPropertyChanged(nameof(WeightLabelA));
        OnPropertyChanged(nameof(WeightLabelB));
        UpdateStatusText(sel);
        ApplyOverride();
        MarkLibraryRows();
    }

    private int IndexOfChoice(string id)
    {
        for (int i = 0; i < ModelChoices.Count; i++)
        {
            if (ModelChoices[i].Id == id) return i;
        }
        return -1;
    }

    /// <summary>当前组合正好是某个预设时返回它的下标，否则返回“自定义”。</summary>
    private int CurrentPresetIndex()
    {
        List<PleromaPreset> presets = AvailablePresets;
        string a = _draft ? _draftA : _selection?.IdA ?? "";
        string b = _draft ? _draftB : _selection?.IdB ?? "";
        double w = WeightPercent / 100.0;
        int i = presets.FindIndex(p => p.A == a && p.B == b && Math.Abs(p.WeightA - w) < 0.005);
        return i >= 0 ? i : presets.Count;
    }

    private void UpdateStatusText(PleromaSelection sel)
    {
        const string waiting = "等待输入法加载，打字时生效";
        if (_draft)
        {
            PleromaStatusText = (_library?.Models.Count ?? 0) < 2
                ? "模型库里的模型不足两个，还不能组合。输入法仍在使用原来的模型。"
                : "模型 A、B 都下载后才会启用组合。在此之前，输入法仍在使用原来的模型。";
            PleromaStatusOk = false;
            return;
        }
        if (!sel.Enabled || !LibraryInCharge)
        {
            PleromaStatusText = "";
            PleromaStatusOk = false;
            return;
        }
        PleromaStatus? s = sel.Status;
        if (s == null)
        {
            PleromaStatusText = waiting;
            PleromaStatusOk = false;
            return;
        }
        if (s.State == "failed" && !string.IsNullOrEmpty(s.Error))
        {
            PleromaStatusText = $"加载失败：{s.Error}";
            PleromaStatusOk = false;
            return;
        }
        bool fused = sel.Mode == "fused";
        bool wantSingle = !fused || sel.WeightA <= 0 || sel.WeightA >= 1;
        if (s.State == "loading")
        {
            PleromaStatusText = "正在加载";
            PleromaStatusOk = false;
        }
        else if (s.State == "ready" && fused && s.LoadedMode == "fused" && s.LoadedModel == sel.ModelA && s.LoadedModelB == sel.ModelB)
        {
            PleromaStatusText = "已加载两个模型";
            PleromaStatusOk = true;
        }
        else if (s.State == "ready" && s.LoadedMode == "single" && wantSingle && (fused || s.LoadedModel == sel.ModelSingle))
        {
            PleromaStatusText = fused ? "已加载 1 个模型，权重为 0% 的模型不参与计算" : "已加载";
            PleromaStatusOk = true;
        }
        else
        {
            PleromaStatusText = waiting;
            PleromaStatusOk = false;
        }
    }

    private async Task<bool> WriteAsync(Dictionary<string, object> changes)
    {
        if (_pleroma == null) return false;
        PleromaError = "";
        PleromaWriteResult r = await _pleroma.WriteAsync(changes);
        if (!r.Ok)
        {
            PleromaError = r.Errors.Count > 0
                ? string.Join("，", r.Errors.Values.OrderBy(v => v, StringComparer.Ordinal))
                : r.Message ?? "保存失败";
        }
        await RefreshPleromaAsync(full: false);
        return r.Ok;
    }

    // ---- 开关与模式

    partial void OnAiEnabledChanged(bool value)
    {
        if (_suppress) return;
        _ = SetAiEnabledAsync(value);
    }

    private Task SetAiEnabledAsync(bool enabled) =>
        GuardedAsync(async () =>
        {
            var (ok, error) = await _service.SetAiEnabledAsync(enabled);
            if (!ok) Feedback.Show(FeedbackSeverity.Warning, "AI 状态更新失败", error ?? "未知错误");
            if (_status != null)
            {
                try { await _status.RefreshStatusAsync(); }
                catch { /* 刷新失败时下面按请求结果回退 */ }
            }
            if (_status?.CurrentStatus != null)
            {
                RefreshAiEnabled();
            }
            else if (!ok)
            {
                _suppress = true;
                try { AiEnabled = !enabled; }
                finally { _suppress = false; }
            }
        });

    partial void OnModeIndexChanged(int value)
    {
        if (_suppress) return;
        _ = GuardedAsync(() => value == SyzygyMode ? UseSyzygyAsync() : ResumeSingleAsync());
    }

    /// <summary>
    /// 切到 Syzygy。沿用上次的 A、B；第一次用时先挑已下载的，不够再挑没下载的，各占一半。
    /// 两个都已下载就直接启用；否则进入草稿，等用户下载。
    /// </summary>
    private async Task UseSyzygyAsync()
    {
        PleromaError = "";
        List<PleromaModel> all = _library?.Models ?? new List<PleromaModel>();
        // 已下载的排在前面
        List<string> ordered = all.Where(m => m.Available).Concat(all.Where(m => !m.Available)).Select(m => m.Id).ToList();
        string a = _selection?.IdA ?? "", b = _selection?.IdB ?? "";
        if (FindModel(a) == null) a = ordered.FirstOrDefault(id => id != b) ?? "";
        if (FindModel(b) == null || b == a) b = ordered.FirstOrDefault(id => id != a) ?? "";

        if (a.Length > 0 && b.Length > 0 && IsAvailable(a) && IsAvailable(b))
        {
            _draft = false;
            var changes = new Dictionary<string, object> { ["enabled"] = true, ["mode"] = "fused" };
            if (a != _selection?.IdA) changes["id_a"] = a;
            if (b != _selection?.IdB) changes["id_b"] = b;
            if (string.IsNullOrEmpty(_selection?.IdA) && string.IsNullOrEmpty(_selection?.IdB)) changes["weight_a"] = 0.5;
            if (await WriteAsync(changes)) await RefreshPleromaAsync(full: true);
            return;
        }

        _draft = true;
        _draftA = a;
        _draftB = b;
        if (_selection != null) ApplySelection(_selection, full: false);
    }

    /// <summary>草稿里的 A、B 都下载好了：写入并启用组合。</summary>
    private async Task CommitDraftIfReadyAsync()
    {
        if (!_draft || _draftA.Length == 0 || _draftB.Length == 0 || _draftA == _draftB) return;
        if (!IsAvailable(_draftA) || !IsAvailable(_draftB)) return;
        _draft = false;
        var changes = new Dictionary<string, object> { ["enabled"] = true, ["mode"] = "fused", ["id_a"] = _draftA, ["id_b"] = _draftB };
        if (string.IsNullOrEmpty(_selection?.IdA) && string.IsNullOrEmpty(_selection?.IdB)) changes["weight_a"] = 0.5;
        if (await WriteAsync(changes))
        {
            Feedback.Show(FeedbackSeverity.Success, "已启用组合推理", "下一次按键生效，不用重新部署。");
        }
        else
        {
            _draft = true;   // 没写进去：留在草稿，错误已显示
        }
    }

    /// <summary>
    /// 回到单模型：上次用的是模型库里的模型就接着用它，否则交还给下载的模型；
    /// 下载的模型一个都没在用时，换成第一个已在本机的。
    /// </summary>
    private async Task ResumeSingleAsync()
    {
        PleromaError = "";
        bool wasDraft = _draft;
        _draft = false;
        // 草稿期间什么都没写，推理还是原样：只把界面切回来
        if (wasDraft && !(_selection is { Enabled: true, Mode: "fused" }))
        {
            if (_selection != null) ApplySelection(_selection, full: false);
            return;
        }
        string id = _selection?.IdSingle ?? "";
        if (id.Length > 0 && IsAvailable(id))
        {
            await WriteAsync(new Dictionary<string, object> { ["enabled"] = true, ["mode"] = "single" });
            return;
        }
        await WriteAsync(new Dictionary<string, object> { ["enabled"] = false, ["mode"] = "single" });
        if (!Items.Any(c => c.Item.Active) && Items.FirstOrDefault(c => c.Item.Installed) is { } first)
        {
            await ActivateAsync(first.Item);
        }
    }

    /// <summary>单独使用模型库里的一个模型。</summary>
    internal Task UseLibrarySingleAsync(string id) =>
        GuardedAsync(async () =>
        {
            _draft = false;
            if (await WriteAsync(new Dictionary<string, object> { ["enabled"] = true, ["mode"] = "single", ["id_single"] = id }))
            {
                Feedback.Show(FeedbackSeverity.Success, "已切换模型", "下一次按键生效，不用重新部署。");
            }
        });

    /// <summary>改用下载的模型：模型库这边停用，记住单模型模式。没有接入模型库时直接返回成功。</summary>
    private async Task<bool> YieldToCatalogAsync()
    {
        _draft = false;
        if (_pleroma == null || _selection == null) return true;
        if (!_selection.Enabled && _selection.Mode == "single" && _selection.IdSingle.Length == 0) return true;
        return await WriteAsync(new Dictionary<string, object> { ["enabled"] = false, ["mode"] = "single", ["id_single"] = "" });
    }

    // ---- Syzygy 设置区

    partial void OnIndexAChanged(int oldValue, int newValue)
    {
        OnPropertyChanged(nameof(TitleA));
        OnPropertyChanged(nameof(WeightLabelA));
        if (_suppress || newValue < 0 || newValue >= ModelChoices.Count) return;
        PickModel(isA: true, oldValue, ModelChoices[newValue]);
    }

    partial void OnIndexBChanged(int oldValue, int newValue)
    {
        OnPropertyChanged(nameof(TitleB));
        OnPropertyChanged(nameof(WeightLabelB));
        if (_suppress || newValue < 0 || newValue >= ModelChoices.Count) return;
        PickModel(isA: false, oldValue, ModelChoices[newValue]);
    }

    /// <summary>在下拉框里选了模型 A 或 B。两边选成同一个时互换。</summary>
    private void PickModel(bool isA, int oldIndex, PleromaModel picked)
    {
        if (!picked.Available)
        {
            // 没下载：下拉框退回原来的选择，提示下载
            _suppress = true;
            try
            {
                if (isA) IndexA = oldIndex;
                else IndexB = oldIndex;
            }
            finally
            {
                _suppress = false;
            }
            DownloadPrompt?.Invoke(picked);
            return;
        }

        string curA = _draft ? _draftA : _selection?.IdA ?? "";
        string curB = _draft ? _draftB : _selection?.IdB ?? "";
        string mine = isA ? curA : curB, other = isA ? curB : curA;
        if (picked.Id == mine) return;
        string newOther = picked.Id == other ? mine : other;

        if (_draft)
        {
            if (isA) { _draftA = picked.Id; _draftB = newOther; }
            else { _draftB = picked.Id; _draftA = newOther; }
            _ = GuardedAsync(async () =>
            {
                await CommitDraftIfReadyAsync();
                if (_draft && _selection != null) ApplySelection(_selection, full: false);
            });
            return;
        }

        var changes = new Dictionary<string, object> { [isA ? "id_a" : "id_b"] = picked.Id };
        if (newOther != other && newOther.Length > 0) changes[isA ? "id_b" : "id_a"] = newOther;
        _ = GuardedAsync(() => WriteAsync(changes));
    }

    partial void OnPresetIndexChanged(int value)
    {
        if (_suppress) return;
        List<PleromaPreset> presets = AvailablePresets;
        if (value < 0 || value >= presets.Count) return;   // “自定义”只是显示，不写
        PleromaPreset p = presets[value];
        _draft = false;   // 预设只列两个都已下载的组合
        _suppress = true;
        try { WeightPercent = Math.Round(p.WeightA * 100); }
        finally { _suppress = false; }
        _ = GuardedAsync(() => WriteAsync(new Dictionary<string, object>
        {
            ["enabled"] = true, ["mode"] = "fused", ["id_a"] = p.A, ["id_b"] = p.B, ["weight_a"] = p.WeightA,
        }));
    }

    partial void OnWeightPercentChanged(double value)
    {
        if (_suppress) return;
        _suppress = true;
        try { PresetIndex = CurrentPresetIndex(); }
        finally { _suppress = false; }
        // 拖动时连续触发：停下 400 毫秒后再写入，免得输入法跟着每一格重新加载。
        // 草稿里也写：weight_a 不改 enabled，组合启用时直接用这个权重
        _weightCts?.Cancel();
        _weightCts?.Dispose();
        var cts = new CancellationTokenSource();
        _weightCts = cts;
        _ = CommitWeightAsync(cts.Token);
    }

    private Task CommitWeightAsync(CancellationToken token) =>
        GuardedAsync(async () =>
        {
            await Task.Delay(400, token);
            double w = Math.Clamp(Math.Round(WeightPercent) / 100.0, 0, 1);
            await WriteAsync(new Dictionary<string, object> { ["weight_a"] = w });
        });

    // ---- 下载与删除（模型管理、组合下拉框的下载提示）

    /// <summary>下载提示对话框里的说明。</summary>
    public static string DownloadPromptText(PleromaModel m) =>
        m.CanDownload
            ? $"{m.Title}{(m.SizeText.Length > 0 ? $"（{m.SizeText}）" : "")}还没下载。下载后即可参与组合。"
            : $"{m.Title} 还没下载。{DownloadUnpublishedText}";

    /// <summary>
    /// 下载模型库里的模型（见 PleromaDownloads.InstallAsync）。“模型”页已下载的同一文件由核心直接引用，
    /// 显示为已下载，不会走到这里。
    /// </summary>
    internal Task DownloadLibraryModelAsync(PleromaModel m) =>
        GuardedAsync(async () =>
        {
            ManagerMessage = "";
            if (!m.CanDownload)
            {
                ShowManagerMessage(DownloadUnpublishedText, error: true);
                return;
            }
            string dir = _library?.Dir ?? "";
            if (_downloader == null || dir.Length == 0)
            {
                ShowManagerMessage("这个版本不支持在线下载模型库里的模型。", error: true);
                return;
            }
            if (IsLibraryDownloading) return;
            if (!ModelDownloadService.IsSafeFileName(m.File) || !ModelDownloadService.IsSafeFileName(m.Vocab))
            {
                ShowManagerMessage("模型库清单里的文件名不合法，已拒绝下载。", error: true);
                return;
            }

            LibraryDownloadingId = m.Id;
            LibraryDownloadProgress = LibraryPartialProgress(m);
            using var cts = new CancellationTokenSource();
            _libraryDownloadCts = cts;
            try
            {
                using (Busy.Begin())
                {
                    var progress = new Progress<double>(p => LibraryDownloadProgress = p);
                    await PleromaDownloads.InstallAsync(_downloader, m, dir, progress, cts.Token);
                }
                ShowManagerMessage($"已下载 {m.Title}。", error: false);
                Feedback.Show(FeedbackSeverity.Success, $"已下载 {m.Title}", "");
            }
            catch (OperationCanceledException) when (cts.IsCancellationRequested)
            {
                ShowManagerMessage($"已停止下载 {m.Title}。已下载的部分保留 {ModelDownloadService.PartialKeepDays} 天，点“继续下载”接着下。",
                    error: false);
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or InvalidOperationException or HttpRequestException)
            {
                ShowManagerMessage($"{m.Title} 下载失败：{ex.Message}", error: true);
                Feedback.Show(FeedbackSeverity.Error, $"{m.Title} 下载失败", ex.Message);
            }
            finally
            {
                _libraryDownloadCts = null;
                LibraryDownloadingId = "";
            }
            await RefreshPleromaAsync(full: true);
            await CommitDraftIfReadyAsync();
        });

    /// <summary>删除模型库里一个模型的文件。正在使用的由核心拒绝。</summary>
    internal Task RemoveLibraryModelAsync(PleromaModel m) =>
        GuardedAsync(async () =>
        {
            if (_pleroma == null) return;
            ManagerMessage = "";
            var (ok, error) = await _pleroma.RemoveAsync(m.Id);
            if (ok) ShowManagerMessage($"已删除 {m.Title}。", error: false);
            else ShowManagerMessage($"没能删除 {m.Title}：{error ?? "未知错误"}", error: true);
            await RefreshPleromaAsync(full: true);
        });

    /// <summary>删除一个已下载的目录模型。服务端选中的模型由核心拒绝。</summary>
    internal Task RemoveCatalogModelAsync(ModelCatalogItem item) =>
        GuardedAsync(async () =>
        {
            ManagerMessage = "";
            var (ok, error) = await _service.RemoveModelAsync(item.Id);
            if (ok) ShowManagerMessage($"已删除 {item.Title}。", error: false);
            else ShowManagerMessage($"没能删除 {item.Title}：{error ?? "未知错误"}", error: true);
            await ReloadAsync(_activeToken);
        });

    /// <summary>打开“模型管理”时清掉上一次的提示。</summary>
    public void ClearManagerMessage() => ManagerMessage = "";

    private void ShowManagerMessage(string text, bool error)
    {
        ManagerMessageIsError = error;
        ManagerMessage = text;
    }

    [RelayCommand]
    private void OpenLibraryFolder()
    {
        string dir = _library?.Dir ?? "";
        if (dir.Length == 0) return;
        try
        {
            Directory.CreateDirectory(dir);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            // 建不了时下面照常提示打不开
        }
        if (_launcher == null || !_launcher.TryOpenFolder(dir))
        {
            Feedback.Show(FeedbackSeverity.Warning, "没能打开模型库文件夹", dir);
        }
    }
}
