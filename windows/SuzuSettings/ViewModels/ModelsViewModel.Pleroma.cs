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

    public string Title => Model.DisplayTitle;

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
/// <summary>组合预设下拉框的一项。缺模型的预设带下载图标，选中后下载再启用（同模型下拉框）。</summary>
public sealed class PresetChoice
{
    public PresetChoice(string name, PleromaPreset? preset, bool needsDownload)
    {
        Name = name;
        Preset = preset;
        NeedsDownload = needsDownload;
    }

    public string Name { get; }

    /// <summary>为空时是“自定义”：当前组合不是任何预设。</summary>
    public PleromaPreset? Preset { get; }

    public bool NeedsDownload { get; }

    public override string ToString() => Name;
}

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
    private double? _draftWeight;

    /// <summary>选中了缺模型的预设、正在下载：下拉框先停在它上面，下完启用。</summary>
    private PleromaPreset? _pendingPreset;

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

    /// <summary>名录里的全部预设（缺模型的带下载图标），最后一项是“自定义”。</summary>
    [ObservableProperty]
    private ObservableCollection<PresetChoice> _presetChoices = new() { new PresetChoice("自定义", null, false) };

    /// <summary>当前组合是缺模型的预设（还没选过组合时默认的“综合增强”通常如此）：卡片上显示“下载并使用”。</summary>
    [ObservableProperty]
    private bool _currentPresetNeedsDownload;

    [ObservableProperty]
    private int _presetIndex;

    /// <summary>比例条两端的说明：“模型 A · 40%”、“60% · 模型 B”。</summary>
    public string WeightLabelA => $"{(TitleA.Length > 0 ? TitleA : "模型 A")} · {Math.Round(WeightPercent)}%";

    public string WeightLabelB => $"{100 - Math.Round(WeightPercent)}% · {(TitleB.Length > 0 ? TitleB : "模型 B")}";

    /// <summary>控制条上的权重：“40% : 60%”。</summary>
    public string WeightRatioText => $"{Math.Round(WeightPercent)}% : {100 - Math.Round(WeightPercent)}%";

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

    public string TitleA => IndexA >= 0 && IndexA < ModelChoices.Count ? ModelChoices[IndexA].ShortTitle : "";

    public string TitleB => IndexB >= 0 && IndexB < ModelChoices.Count ? ModelChoices[IndexB].ShortTitle : "";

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

    /// <summary>下拉框列出的预设：两个模型都在名录里，没下载的能下载。</summary>
    private List<PleromaPreset> ListedPresets => _library?.Presets.Where(CanUsePreset).ToList() ?? new List<PleromaPreset>();

    /// <summary>默认预设“综合增强”（名录 id general），没有时用第一个。</summary>
    private PleromaPreset? DefaultPreset
    {
        get
        {
            List<PleromaPreset> presets = ListedPresets;
            return presets.FirstOrDefault(p => p.Id == "general") ?? presets.FirstOrDefault();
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
            if (!ModelChoices.Select(m => (m.Id, m.Available, m.DisplayTitle)).SequenceEqual(all.Select(m => (m.Id, m.Available, m.DisplayTitle))))
            {
                ModelChoices = new ObservableCollection<PleromaModel>(all);
            }
            var choices = ListedPresets.Select(p => new PresetChoice(p.Name, p, MissingModels(p).Count > 0))
                .Append(new PresetChoice("自定义", null, false)).ToList();
            if (!PresetChoices.Select(c => (c.Name, c.Preset?.Id, c.NeedsDownload))
                    .SequenceEqual(choices.Select(c => (c.Name, c.Preset?.Id, c.NeedsDownload))))
            {
                PresetChoices = new ObservableCollection<PresetChoice>(choices);
            }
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
        // 单模型只用“模型”页随包名录里的模型，联合推理的模型只在组合里选（用户 2026-12-10 定）。
        // 例外：以前已经单独选用了某个联合推理模型的，留着这一行，让用户看得到正在用什么、也能换回去
        PleromaSelection? sel = _selection;
        List<PleromaModel> singles = all.Where(m => sel is { Enabled: true, Mode: "single" } && sel.IdSingle == m.Id).ToList();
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
        RebuildLibraryRows();
    }

    private int IndexOfChoice(string id)
    {
        for (int i = 0; i < ModelChoices.Count; i++)
        {
            if (ModelChoices[i].Id == id) return i;
        }
        return -1;
    }

    /// <summary>
    /// 当前组合正好是某个预设时返回它的下标，否则返回“自定义”。正在为某个预设下载时停在它上面；
    /// 还没选过组合时是默认的“综合增强”（同 Mac）。
    /// </summary>
    private int CurrentPresetIndex()
    {
        List<PleromaPreset> presets = ListedPresets;
        int i = -1;
        if (_pendingPreset is { } pending) i = presets.FindIndex(p => p.Id == pending.Id && p.A == pending.A && p.B == pending.B);
        string a = _draft ? _draftA : _selection?.IdA ?? "";
        string b = _draft ? _draftB : _selection?.IdB ?? "";
        if (i < 0 && a.Length == 0 && b.Length == 0 && DefaultPreset is { } fallback) i = presets.IndexOf(fallback);
        double w = WeightPercent / 100.0;
        if (i < 0) i = presets.FindIndex(p => p.A == a && p.B == b && Math.Abs(p.WeightA - w) < 0.005);
        CurrentPresetNeedsDownload = i >= 0 && _pendingPreset == null && MissingModels(presets[i]).Count > 0;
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
        // 第一次用：默认“综合增强”（同 Mac）。两个模型都在就直接启用，否则进草稿，卡片上显示“下载并使用”
        _draftWeight = null;
        if (a.Length == 0 && b.Length == 0 && DefaultPreset is { } preset)
        {
            a = preset.A;
            b = preset.B;
            _draftWeight = preset.WeightA;
            if (IsAvailable(a) && IsAvailable(b))
            {
                _draft = false;
                if (await WriteAsync(new Dictionary<string, object>
                    {
                        ["enabled"] = true, ["mode"] = "fused", ["id_a"] = a, ["id_b"] = b, ["weight_a"] = preset.WeightA,
                    }))
                {
                    await RefreshPleromaAsync(full: true);
                }
                return;
            }
        }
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
        if (_draftWeight is { } dw)
        {
            _suppress = true;
            try { WeightPercent = Math.Round(dw * 100); }
            finally { _suppress = false; }
        }
        if (_selection != null) ApplySelection(_selection, full: false);
    }

    /// <summary>草稿里的 A、B 都下载好了：写入并启用组合。</summary>
    private async Task CommitDraftIfReadyAsync()
    {
        if (!_draft || _draftA.Length == 0 || _draftB.Length == 0 || _draftA == _draftB) return;
        if (!IsAvailable(_draftA) || !IsAvailable(_draftB)) return;
        _draft = false;
        var changes = new Dictionary<string, object> { ["enabled"] = true, ["mode"] = "fused", ["id_a"] = _draftA, ["id_b"] = _draftB };
        if (string.IsNullOrEmpty(_selection?.IdA) && string.IsNullOrEmpty(_selection?.IdB)) changes["weight_a"] = _draftWeight ?? 0.5;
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
        List<PleromaPreset> presets = ListedPresets;
        if (value < 0 || value >= presets.Count) return;   // “自定义”只是显示，不写
        PleromaPreset p = presets[value];
        if (MissingModels(p).Count > 0)
        {
            // 缺模型：先下载，下完启用（同模型下拉框选了没下载的模型）
            _ = UsePresetAsync(p);
            return;
        }
        _draft = false;
        _suppress = true;
        try { WeightPercent = Math.Round(p.WeightA * 100); }
        finally { _suppress = false; }
        _ = GuardedAsync(() => WriteAsync(new Dictionary<string, object>
        {
            ["enabled"] = true, ["mode"] = "fused", ["id_a"] = p.A, ["id_b"] = p.B, ["weight_a"] = p.WeightA,
        }));
    }

    /// <summary>卡片上的“下载并使用”：下载当前（默认）预设缺的模型并启用。</summary>
    [RelayCommand]
    private Task DownloadCurrentPreset()
    {
        List<PleromaPreset> presets = ListedPresets;
        return PresetIndex >= 0 && PresetIndex < presets.Count ? UsePresetAsync(presets[PresetIndex]) : Task.CompletedTask;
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
            ? $"{m.DisplayTitle}{(m.SizeText.Length > 0 ? $"（{m.SizeText}）" : "")}还没下载。下载后即可参与组合。"
            : $"{m.DisplayTitle} 还没下载。{DownloadUnpublishedText}";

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
                ShowManagerMessage($"已下载 {m.DisplayTitle}。", error: false);
                Feedback.Show(FeedbackSeverity.Success, $"已下载 {m.DisplayTitle}", "");
            }
            catch (OperationCanceledException) when (cts.IsCancellationRequested)
            {
                ShowManagerMessage($"已停止下载 {m.DisplayTitle}。已下载的部分保留 {ModelDownloadService.PartialKeepDays} 天，点“继续下载”接着下。",
                    error: false);
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or InvalidOperationException or HttpRequestException)
            {
                ShowManagerMessage($"{m.DisplayTitle} 下载失败：{ex.Message}", error: true);
                Feedback.Show(FeedbackSeverity.Error, $"{m.DisplayTitle} 下载失败", ex.Message);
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
            if (ok) ShowManagerMessage($"已删除 {m.DisplayTitle}。", error: false);
            else ShowManagerMessage($"没能删除 {m.DisplayTitle}：{error ?? "未知错误"}", error: true);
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

    // ---- 使用引导（SetupGuideDialog）：同 Mac 的 SetupPresetRow，列出全部预设，缺模型的下载后启用

    /// <summary>名录里的全部预设，包括还要下载模型的。</summary>
    internal IReadOnlyList<PleromaPreset> AllPresets => _library?.Presets ?? new List<PleromaPreset>();

    /// <summary>预设里还没下载的模型。</summary>
    internal List<PleromaModel> MissingModels(PleromaPreset p) =>
        new[] { p.A, p.B }.Distinct(StringComparer.Ordinal)
            .Select(FindModel).OfType<PleromaModel>().Where(m => !m.Available).ToList();

    /// <summary>预设的两个模型都在名录里，没下载的也都能下载。</summary>
    internal bool CanUsePreset(PleromaPreset p) =>
        FindModel(p.A) != null && FindModel(p.B) != null && MissingModels(p).All(m => m.CanDownload);

    /// <summary>当前启用的正是这个预设（模型和权重都一致）。</summary>
    internal bool IsCurrentPreset(PleromaPreset p) =>
        IsSyzygyActive && _selection!.IdA == p.A && _selection.IdB == p.B && Math.Abs(_selection.WeightA - p.WeightA) < 0.005;

    /// <summary>组合推理已启用（不是还在等下载的草稿）。</summary>
    internal bool IsSyzygyActive => !_draft && _selection is { Enabled: true, Mode: "fused" };

    /// <summary>输入法有模型可用：组合、模型库里的单个模型，或“模型”页下载的模型。</summary>
    internal bool HasActiveModel =>
        IsSyzygyActive || (LibraryInCharge && _selection!.Mode == "single") ||
        (!LibraryInCharge && Items.Any(c => c.Item.Active && c.Item.Installed));

    /// <summary>预设说明里的短名（同卡片上的名字）。</summary>
    internal string ShortModelName(string id) => FindModel(id)?.ShortTitle ?? id;

    /// <summary>下载预设缺的模型（一个接一个），都下好后启用这个组合。下载失败或停止时不启用，原因写在 ManagerMessage。</summary>
    internal Task UsePresetAsync(PleromaPreset p) =>
        GuardedAsync(async () =>
        {
            if (IsLibraryDownloading) return;
            ManagerMessage = "";
            _pendingPreset = p;
            try
            {
                foreach (PleromaModel m in MissingModels(p))
                {
                    await DownloadLibraryModelAsync(m);
                    if (!IsAvailable(m.Id)) return;   // 失败或停止：原因已写在 ManagerMessage，下拉框退回当前组合
                }
            }
            finally
            {
                _pendingPreset = null;
                if (_selection != null) ApplySelection(_selection, full: false);
            }
            _draft = false;
            if (await WriteAsync(new Dictionary<string, object>
                {
                    ["enabled"] = true, ["mode"] = "fused", ["id_a"] = p.A, ["id_b"] = p.B, ["weight_a"] = p.WeightA,
                }))
            {
                await RefreshPleromaAsync(full: true);
                ShowManagerMessage($"已启用“{p.Name}”，下一次按键生效。", error: false);
            }
        });
}
