using System.Collections.ObjectModel;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

public sealed partial class ModelsViewModel
{
    public const int SingleMode = 0;
    public const int SyzygyMode = 1;
    public const int HenosisMode = 2;

    public const string DownloadUnpublishedText = "下载地址尚未发布。拿到模型文件后，可以放进模型库文件夹。";

    private readonly IPleromaService? _pleroma;
    private readonly IFolderLauncher? _launcher;
    private PleromaLibrary? _library;
    private PleromaSelection? _selection;
    private bool _suppress;
    private CancellationTokenSource? _weightCts;

    private sealed class FusionIntent(string a, string b, double weight, bool showDraft, PleromaPreset? preset = null)
    {
        public string A { get; set; } = a;
        public string B { get; set; } = b;
        public double Weight { get; set; } = weight;
        public bool ShowDraft { get; } = showDraft;
        public PleromaPreset? Preset { get; } = preset;
    }

    // 当前窗口打算启用的组合。下载可以继续完成，但只有当前意图可以提交选择。
    private FusionIntent? _fusionIntent;
    private FusionIntent? Draft => _fusionIntent is { ShowDraft: true } draft ? draft : null;
    private readonly SemaphoreSlim _selectionWriter = new(1);

    private void SetFusionIntent(FusionIntent? intent)
    {
        _weightCts?.Cancel();
        _fusionIntent = intent;
    }

    /// <summary>在组合的下拉框里选了没下载的模型。页面弹出下载提示（ContentDialog）。</summary>
    public event Action<PleromaModel>? DownloadPrompt;

    /// <summary>服务端的 AI 开关（ai.set_enabled），和“AI 与排序”页是同一个。</summary>
    [ObservableProperty]
    private bool _aiEnabled = true;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(IsSyzygy), nameof(IsSingle), nameof(IsHenosis), nameof(IsFused), nameof(ModeBadge), nameof(ModeDescription),
        nameof(InferenceSummary))]
    private int _modeIndex = SingleMode;

    /// <summary>原初（Arche）：一个模型。</summary>
    public bool IsSingle => ModeIndex == SingleMode;

    /// <summary>交织（Syzygy）：两个模型。</summary>
    public bool IsSyzygy => ModeIndex == SyzygyMode;

    /// <summary>汇流（Henosis）：两个模型加精排。</summary>
    public bool IsHenosis => ModeIndex == HenosisMode;

    public bool IsFused => ModeIndex != SingleMode;

    /// <summary>用户选了汇流。Ennoia 还没下载时先按两个模型运行，下载完再启用精排。</summary>
    private bool _wantsHenosis;
    private bool _selectionLoaded;

    /// <summary>这次打开后用户自己切到了原初，不再给没选过组合的用户预先展示汇流。</summary>
    private bool _singlePicked;

    public string ModeBadge => ModeIndex switch
    {
        SyzygyMode => "Syzygy · 交织",
        HenosisMode => "Henosis · 汇流",
        _ => "Arche · 原初",
    };

    public string ModeDescription => ModeIndex switch
    {
        SyzygyMode => "结合两个模型的判断，发挥各自的优势。",
        HenosisMode => "在双模型协同的基础上，借助 Ennoia 进一步优化候选排序。",
        _ => "使用单个模型，兼顾输入准确性与运行效率。",
    };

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

    /// <summary>当前组合是缺模型的预设（还没选过组合时默认的“综合增强”通常如此）。</summary>
    [ObservableProperty]
    private bool _currentPresetNeedsDownload;

    [ObservableProperty]
    private int _presetIndex;

    /// <summary>比例条两端的说明：“模型 A · 40%”、“60% · 模型 B”。</summary>
    public string WeightLabelA => $"{(TitleA.Length > 0 ? TitleA : "模型 A")} · {Math.Round(WeightPercent)}%";

    public string WeightLabelB => $"{100 - Math.Round(WeightPercent)}% · {(TitleB.Length > 0 ? TitleB : "模型 B")}";

    /// <summary>控制条上的权重：“40% : 60%”。</summary>
    public string WeightRatioText => $"{Math.Round(WeightPercent)}:{100 - Math.Round(WeightPercent)}";

    /// <summary>配比调过，和这两个模型的默认值不同：旁边显示还原按钮。</summary>
    public bool WeightChanged => Math.Abs(TunedWeight(CurrentA, CurrentB) * 100 - WeightPercent) >= 0.5;

    /// <summary>模型 A 的权重，0～100。滑块拖动时先改这里，停下片刻再写入。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(WeightAText))]
    [NotifyPropertyChangedFor(nameof(WeightBText))]
    [NotifyPropertyChangedFor(nameof(WeightLabelA))]
    [NotifyPropertyChangedFor(nameof(WeightLabelB))]
    [NotifyPropertyChangedFor(nameof(WeightRatioText))]
    [NotifyPropertyChangedFor(nameof(WeightPercentB))]
    [NotifyPropertyChangedFor(nameof(WeightChanged))]
    private double _weightPercent = 50;

    /// <summary>协同模型（B）的权重，0～100。</summary>
    public double WeightPercentB => 100 - WeightPercent;

    public string WeightAText => $"A · {Math.Round(WeightPercent)}%";

    public string WeightBText => $"{100 - Math.Round(WeightPercent)}% · B";

    public string TitleA => IndexA >= 0 && IndexA < ModelChoices.Count ? ModelChoices[IndexA].ShortTitle : "";

    public string TitleB => IndexB >= 0 && IndexB < ModelChoices.Count ? ModelChoices[IndexB].ShortTitle : "";

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasPleromaStatus), nameof(InferenceSummary))]
    private string _pleromaStatusText = "";

    [ObservableProperty]
    private bool _pleromaStatusOk;

    public bool HasPleromaStatus => PleromaStatusText.Length > 0;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasPleromaError))]
    private string _pleromaError = "";

    public bool HasPleromaError => PleromaError.Length > 0;

    /// <summary>输入法加载模型失败的原因。平时的加载状态只在诊断页显示，失败才在模型页提示。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasLoadError))]
    private string _loadError = "";

    public bool HasLoadError => LoadError.Length > 0;

    /// <summary>诊断页的一行汇总：模式 · 加载状态。</summary>
    public string InferenceSummary
    {
        get
        {
            if (!AiEnabled) return "已关闭";
            string name = ModeIndex switch { SyzygyMode => "交织", HenosisMode => "汇流", _ => "原初" };
            string detail = IsHenosis && Draft == null && Refiner is not { Available: true } ? "Ennoia 还没下载"
                : LibraryInCharge || Draft != null ? PleromaStatusText
                : Items.FirstOrDefault(c => c.IsActive)?.ShortTitle ?? "";
            return detail.Length > 0 ? $"{name} · {detail}" : name;
        }
    }

    // ---- 精排模型（Ennoia）

    private PleromaModel? Refiner => _library?.Refiner;

    public string EnnoiaSizeText => Refiner?.SizeText ?? "";

    public string EnnoiaFileText => $"模型文件 {EnnoiaSizeText}";

    public string EnnoiaName => Refiner?.ShortTitle ?? "Ennoia";

    public bool EnnoiaReady => _selection is { Refine: true } && PleromaStatusOk;

    public string EnnoiaStateText => EnnoiaReady ? "Ennoia 已就绪" : "Ennoia 按需加载";

    // ---- 缺模型：卡片虚化，盖上蒙版，只留下载这一件事（同 Mac 的 ennoiaMask，交织也用）

    /// <summary>当前这一档还没下载的模型：组合的两个，汇流再加 Ennoia。</summary>
    private List<PleromaModel> CardMissing()
    {
        if (!IsFused || _library == null) return new List<PleromaModel>();
        string a = _fusionIntent?.A ?? _selection?.IdA ?? "", b = _fusionIntent?.B ?? _selection?.IdB ?? "";
        PleromaPreset? pair = a.Length > 0 || b.Length > 0 ? new PleromaPreset { A = a, B = b } : DefaultPreset;
        return pair == null ? new List<PleromaModel>() : DownloadList(pair, IsHenosis);
    }

    public bool NeedsModels => CardMissing().Count > 0;

    public bool MissingDownloading => CardMissing().Any(m => m.Id == LibraryDownloadingId);

    public bool MissingIdle => NeedsModels && !MissingDownloading;

    public string MissingTitle
    {
        get
        {
            List<PleromaModel> missing = CardMissing();
            if (missing.FirstOrDefault(m => m.Id == LibraryDownloadingId) is { } now) return $"正在下载 {now.ShortTitle}";
            string names = IsHenosis ? EnnoiaName : string.Join(" 和 ", missing.Select(m => m.ShortTitle));
            return $"下载 {names}，体验 {(IsHenosis ? "Henosis" : "Syzygy")} 的全部潜能";
        }
    }

    public string MissingDownloadText =>
        $"下载（{CardMissing().Sum(m => m.SizeBytes + m.VocabSizeBytes) / (1024.0 * 1024.0):F1} MB）";

    /// <summary>蒙版上可以换的组合：除当前以外的预设。</summary>
    internal IReadOnlyList<PleromaPreset> OtherPresets => ListedPresets.Where((_, i) => i != PresetIndex).ToList();

    /// <summary>组合本身的模型没下载时可以换一个组合；只缺 Ennoia 时不用换（同 Mac）。</summary>
    public bool ShowOtherPresets => MissingIdle && CardMissing().Any(m => m.Role != "refiner") && OtherPresets.Count > 0;

    /// <summary>在蒙版上换组合：模型齐了就启用，没齐就让蒙版改为提示下载它的模型。</summary>
    internal Task ChooseOtherPresetAsync(PleromaPreset p)
    {
        if (IsLibraryDownloading) return Task.CompletedTask;
        if (MissingModels(p).Count == 0) return UsePresetAsync(p, showResult: false);
        // 已经启用着组合（文件被移走）时带上预设，否则草稿会让位给已保存的选择
        bool enabled = _selection is { Enabled: true, Mode: "fused" };
        SetFusionIntent(new FusionIntent(p.A, p.B, p.WeightA, showDraft: true, enabled ? p : null));
        if (_selection != null) ApplySelection(_selection, full: false);
        return Task.CompletedTask;
    }

    public string MissingProgressText => $"{(int)Math.Round(LibraryDownloadPercent)}%";

    /// <summary>从下拉框或模型管理下载别的模型时，卡片里显示进度；蒙版上另有自己的进度。</summary>
    public bool ShowPairDownload => IsLibraryDownloading && !NeedsModels;

    private void NotifyEnnoia()
    {
        DownloadMissingCommand.NotifyCanExecuteChanged();
        foreach (string name in new[]
                 {
                     nameof(EnnoiaSizeText), nameof(EnnoiaFileText), nameof(EnnoiaName), nameof(EnnoiaReady),
                     nameof(EnnoiaStateText), nameof(NeedsModels), nameof(MissingDownloading), nameof(MissingIdle), nameof(MissingTitle),
                     nameof(MissingDownloadText), nameof(ShowOtherPresets), nameof(MissingProgressText), nameof(ShowPairDownload), nameof(InferenceSummary),
                 })
        {
            OnPropertyChanged(name);
        }
    }

    partial void OnLibraryDownloadingIdChanged(string value) => NotifyEnnoia();

    partial void OnLibraryDownloadProgressChanged(double value) => OnPropertyChanged(nameof(MissingProgressText));

    private bool CanDownloadMissing() => !IsLibraryDownloading && CardMissing() is { Count: > 0 } models && models.All(m => m.CanDownload);

    /// <summary>蒙版上的“下载”：补齐这一档缺的全部模型，下载完启用。</summary>
    [RelayCommand(CanExecute = nameof(CanDownloadMissing))]
    private Task DownloadMissing()
    {
        List<PleromaModel> missing = CardMissing();
        if (missing.Count == 0) return Task.CompletedTask;
        if (missing.All(m => m.Role == "refiner")) return DownloadLibraryModelAsync(missing[0]);
        List<PleromaPreset> presets = ListedPresets;
        PleromaPreset preset = PresetIndex >= 0 && PresetIndex < presets.Count ? presets[PresetIndex]
            : new PleromaPreset { DisplayName = "自定义", A = CurrentA, B = CurrentB, WeightA = WeightPercent / 100.0 };
        return UsePresetAsync(preset, henosis: IsHenosis);
    }

    /// <summary>Ennoia 到了而且正选着汇流：启用精排。</summary>
    private async Task EnableRefinerIfWantedAsync()
    {
        if (_wantsHenosis && Refiner is { Available: true } && _selection is { Enabled: true, Mode: "fused", Refine: false })
            await WriteAsync(new Dictionary<string, object> { ["refine"] = true });
    }

    /// <summary>从新功能介绍过来：组合推理已在用、只差 Ennoia 时直接展示汇流，用户点下载后启用。</summary>
    public void ShowHenosis()
    {
        if (Refiner is not { Available: false } || _selection is not { Enabled: true, Mode: "fused" } sel) return;
        _wantsHenosis = true;
        ApplySelection(sel, full: false);
    }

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
    private void CancelLibraryDownload()
    {
        if (_fusionIntent is { Preset: not null } intent)
        {
            SetFusionIntent(intent.ShowDraft ? new FusionIntent(intent.A, intent.B, intent.Weight, showDraft: true) : null);
        }
        _libraryDownloadCts?.Cancel();
    }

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

    private PleromaModel? FindModel(string id) =>
        _library?.Models.FirstOrDefault(m => m.Id == id) ?? _library?.Refiners.FirstOrDefault(m => m.Id == id);

    private string CurrentA => Draft?.A ?? _selection?.IdA ?? "";

    private string CurrentB => Draft?.B ?? _selection?.IdB ?? "";

    /// <summary>这两个模型的默认配比：有对应的预设就用预设的（A、B 对调时取反），否则各占一半（同 Mac）。</summary>
    private double TunedWeight(string a, string b)
    {
        List<PleromaPreset> presets = _library?.Presets ?? new List<PleromaPreset>();
        if (presets.FirstOrDefault(p => p.A == a && p.B == b) is { } same) return same.WeightA;
        if (presets.FirstOrDefault(p => p.A == b && p.B == a) is { } swapped) return 1 - swapped.WeightA;
        return 0.5;
    }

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
                NotifyEnnoia();
            }
        }
        if (full) Voice?.Refresh(ResolveUserDir(), _library?.Models.FirstOrDefault(m => m.Id == "pg200"), _library?.Dir ?? "");
        PleromaSelection? sel = await _pleroma.ReadAsync();
        if (sel != null) ApplySelection(sel, full);
    }

    /// <summary>设置和引导共用的刷新入口。首次名录读取失败时重试，取得名录后只跟随选择与加载状态。</summary>
    public Task PollAsync() => GuardedAsync(async () =>
    {
        await RefreshPleromaAsync(full: _library == null);
        if (IsCatalogUnavailable) await RefreshModelCatalogAsync(CancellationToken.None);
        ShowDefaultHenosis();
    });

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
        List<PleromaModel> all = _library?.Models.Where(m => !catalogIds.Contains(m.Id) && !catalogFiles.Contains(m.File))
                                     .Concat(_library.Refiners).ToList()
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
        OnPropertyChanged(nameof(SingleTitle));
    }

    private void MarkLibraryRows()
    {
        PleromaSelection? s = _selection;
        bool single = s is { Enabled: true, Mode: "single" };
        bool fused = s is { Enabled: true, Mode: "fused" };
        foreach (LibraryRowViewModel r in LibraryRows.Concat(ManagerLibraryRows))
        {
            r.IsSelected = single && s!.IdSingle == r.Model.Id;
            r.InUse = r.IsSelected || (fused && (s!.IdA == r.Model.Id || s.IdB == r.Model.Id || (s.Refine && r.Model.Role == "refiner")));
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
        if (Draft is { Preset: null } && sel is { Enabled: true, Mode: "fused" }) SetFusionIntent(null);
        FusionIntent? draft = Draft;
        // 从没选过组合时默认汇流
        if (full && draft == null && (sel.Refine || (!_selectionLoaded && sel.IdA.Length == 0))) _wantsHenosis = true;
        if (full) _selectionLoaded = true;
        _suppress = true;
        try
        {
            ModeIndex = draft == null && !(sel.Enabled && sel.Mode == "fused") ? SingleMode : _wantsHenosis ? HenosisMode : SyzygyMode;
            IndexA = IndexOfChoice(draft?.A ?? sel.IdA);
            IndexB = IndexOfChoice(draft?.B ?? sel.IdB);
            if (full || draft != null) WeightPercent = Math.Round((draft?.Weight ?? sel.WeightA) * 100);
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
        OnPropertyChanged(nameof(WeightChanged));
        UpdateStatusText(sel);
        ApplyOverride();
        NotifyEnnoia();
        RebuildLibraryRows();
    }

    /// <summary>从没选过组合、也没有模型在用的用户：先展示汇流和“下载并使用”，用户点了才下载。</summary>
    private void ShowDefaultHenosis()
    {
        if (_singlePicked || _fusionIntent != null || Items.Any(c => c.Item is { Active: true, Installed: true }) ||
            _selection is not { Enabled: false, Mode: "fused", IdA.Length: 0 } sel ||
            DefaultPreset is not { } p || MissingModels(p).Count == 0) return;
        _wantsHenosis = true;
        SetFusionIntent(new FusionIntent(p.A, p.B, p.WeightA, showDraft: true));
        ApplySelection(sel, full: false);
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
        PleromaPreset? pending = _fusionIntent?.Preset;
        if (pending != null) i = presets.FindIndex(p => p.Id == pending.Id && p.A == pending.A && p.B == pending.B);
        string a = Draft?.A ?? _selection?.IdA ?? "";
        string b = Draft?.B ?? _selection?.IdB ?? "";
        if (i < 0 && a.Length == 0 && b.Length == 0 && DefaultPreset is { } fallback) i = presets.IndexOf(fallback);
        double w = WeightPercent / 100.0;
        if (i < 0) i = presets.FindIndex(p => p.A == a && p.B == b && Math.Abs(p.WeightA - w) < 0.005);
        CurrentPresetNeedsDownload = i >= 0 && pending == null && MissingModels(presets[i]).Count > 0;
        return i >= 0 ? i : presets.Count;
    }

    private void UpdateStatusText(PleromaSelection sel)
    {
        const string waiting = "等待输入法加载，打字时生效";
        LoadError = Draft == null && sel.Enabled && LibraryInCharge && sel.Status is { State: "failed", Error.Length: > 0 } failed
            ? $"加载失败：{failed.Error}" : "";
        if (Draft != null)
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
        else if (s.State == "ready" && fused && s.LoadedMode == "fused" && s.LoadedModel == sel.ModelA && s.LoadedModelB == sel.ModelB
                 && !string.IsNullOrEmpty(s.LoadedRefiner) == sel.Refine)
        {
            PleromaStatusText = sel.Refine ? "已加载三个模型" : "已加载两个模型";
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

    private async Task<bool> WriteAsync(Dictionary<string, object> changes, CancellationToken cancellationToken = default)
    {
        if (_pleroma == null) return false;
        await _selectionWriter.WaitAsync(cancellationToken);
        try
        {
            cancellationToken.ThrowIfCancellationRequested();
            return await WriteSelectionAsync(changes, fullRefresh: false);
        }
        finally { _selectionWriter.Release(); }
    }

    private async Task<bool> WriteSelectionAsync(Dictionary<string, object> changes, bool fullRefresh)
    {
        PleromaError = "";
        PleromaWriteResult r = await _pleroma!.WriteAsync(changes);
        if (!r.Ok && changes.TryGetValue("refine", out object? refine) && refine is true)
        {
            // Ennoia 的文件可能在设置开着时被移走：重读一遍，先按两个模型保存，卡片改成提示下载（同 Mac）
            await RefreshPleromaAsync(full: true);
            if (Refiner is not { Available: true })
                return await WriteSelectionAsync(new Dictionary<string, object>(changes) { ["refine"] = false }, fullRefresh);
        }
        if (!r.Ok)
        {
            PleromaError = r.Errors.Count > 0
                ? string.Join("，", r.Errors.Values.OrderBy(v => v, StringComparer.Ordinal))
                : r.Message ?? "保存失败";
        }
        await RefreshPleromaAsync(full: fullRefresh);
        return r.Ok;
    }

    // ---- 开关与模式

    partial void OnAiEnabledChanged(bool value)
    {
        OnPropertyChanged(nameof(InferenceSummary));
        if (_suppress) return;
        if (!value)
        {
            SetFusionIntent(null);
            if (_selection != null) ApplySelection(_selection, full: true);
        }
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
        _singlePicked = value == SingleMode;
        NotifyEnnoia();
        if (value != SingleMode) _wantsHenosis = value == HenosisMode;
        _ = GuardedAsync(() => value == SingleMode ? ResumeSingleAsync() : UseFusedAsync());
    }

    /// <summary>
    /// 切到交织或汇流。沿用上次的 A、B；第一次用时先挑已下载的，不够再挑没下载的，各占一半。
    /// 两个都已下载就直接启用；否则进入草稿，等用户下载。
    /// </summary>
    private async Task UseFusedAsync()
    {
        PleromaError = "";
        List<PleromaModel> all = _library?.Models ?? new List<PleromaModel>();
        // 已下载的排在前面
        List<string> ordered = all.Where(m => m.Available).Concat(all.Where(m => !m.Available)).Select(m => m.Id).ToList();
        // 在蒙版上换过组合、还没下载：切换交织和汇流时保留
        string a = CurrentA, b = CurrentB;
        // 第一次用：默认“综合增强”（同 Mac）。两个模型都在就直接启用，否则进草稿，卡片上显示“下载并使用”
        double weight = a.Length == 0 && b.Length == 0 ? 0.5 : Draft?.Weight ?? _selection!.WeightA;
        if (a.Length == 0 && b.Length == 0 && DefaultPreset is { } preset)
        {
            a = preset.A;
            b = preset.B;
            weight = preset.WeightA;
        }
        if (FindModel(a) == null) a = ordered.FirstOrDefault(id => id != b) ?? "";
        if (FindModel(b) == null || b == a) b = ordered.FirstOrDefault(id => id != a) ?? "";
        // 汇流不能调配比，进来时回到默认值
        if (_wantsHenosis) weight = TunedWeight(a, b);

        var intent = new FusionIntent(a, b, weight, showDraft: !IsAvailable(a) || !IsAvailable(b));
        SetFusionIntent(intent);
        if (intent.ShowDraft)
        {
            if (_selection != null) ApplySelection(_selection, full: false);
        }
        else
        {
            await CommitFusionAsync(intent);
        }
    }

    private async Task<bool> CommitFusionAsync(FusionIntent intent)
    {
        if (_pleroma == null) return false;
        await _selectionWriter.WaitAsync();
        try
        {
            if (!ReferenceEquals(_fusionIntent, intent) || intent.A == intent.B ||
                !IsAvailable(intent.A) || !IsAvailable(intent.B)) return false;
            var changes = new Dictionary<string, object>
            {
                ["enabled"] = true, ["mode"] = "fused",
                ["id_a"] = intent.A, ["id_b"] = intent.B, ["weight_a"] = intent.Weight,
            };
            if (Refiner is { } refiner) changes["refine"] = _wantsHenosis && refiner.Available;
            bool saved = await WriteSelectionAsync(changes, fullRefresh: false);
            if (ReferenceEquals(_fusionIntent, intent) && (saved || !intent.ShowDraft))
                SetFusionIntent(null);
            if (saved && _selection != null) ApplySelection(_selection, full: true);
            return saved;
        }
        finally { _selectionWriter.Release(); }
    }

    private async Task CommitDraftIfReadyAsync()
    {
        if (Draft is { Preset: null } draft && await CommitFusionAsync(draft))
        {
            Feedback.Show(FeedbackSeverity.Success, "已启用模型组合", "");
        }
    }

    /// <summary>
    /// 回到单模型：上次用的是模型库里的模型就接着用它，否则交还给下载的模型；
    /// 下载的模型一个都没在用时，换成第一个已在本机的。
    /// </summary>
    private async Task ResumeSingleAsync()
    {
        PleromaError = "";
        bool wasDraft = Draft != null;
        SetFusionIntent(null);
        await _selectionWriter.WaitAsync();
        try
        {
            // 先读完已发送的切换请求。若还在草稿阶段，推理仍使用原来的模型。
            if (wasDraft && !(_selection is { Enabled: true, Mode: "fused" }))
            {
                if (_selection != null) ApplySelection(_selection, full: true);
                return;
            }
            if (_pleroma != null)
            {
                string id = _selection?.IdSingle ?? "";
                if (IsAvailable(id))
                {
                    await WriteSelectionAsync(new() { ["enabled"] = true, ["mode"] = "single" }, fullRefresh: false);
                    return;
                }
                await WriteSelectionAsync(new() { ["enabled"] = false, ["mode"] = "single" }, fullRefresh: false);
            }
        }
        finally { _selectionWriter.Release(); }
        if (!Items.Any(c => c.Item.Active) && Items.FirstOrDefault(c => c.Item.Installed) is { } first)
        {
            await ActivateAsync(first.Item);
        }
    }

    /// <summary>单独使用模型库里的一个模型。</summary>
    internal Task UseLibrarySingleAsync(string id) =>
        GuardedAsync(async () =>
        {
            SetFusionIntent(null);
            if (await WriteAsync(new Dictionary<string, object> { ["enabled"] = true, ["mode"] = "single", ["id_single"] = id }))
            {
                Feedback.Show(FeedbackSeverity.Success, "已切换模型", "");
            }
        });

    /// <summary>改用下载的模型：模型库这边停用，记住单模型模式。没有接入模型库时直接返回成功。</summary>
    private async Task<bool> YieldToCatalogAsync()
    {
        SetFusionIntent(null);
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

        FusionIntent? draft = Draft;
        string curA = CurrentA, curB = CurrentB;
        string mine = isA ? curA : curB, other = isA ? curB : curA;
        if (picked.Id == mine) return;
        string newOther = picked.Id == other ? mine : other;
        // 换了模型，配比回到新组合的默认值
        double weight = isA ? TunedWeight(picked.Id, newOther) : TunedWeight(newOther, picked.Id);

        if (draft != null)
        {
            SetFusionIntent(new FusionIntent(isA ? picked.Id : newOther, isA ? newOther : picked.Id,
                weight, showDraft: true));
            _ = GuardedAsync(async () =>
            {
                await CommitDraftIfReadyAsync();
                if (Draft != null && _selection != null) ApplySelection(_selection, full: false);
            });
            return;
        }

        _fusionIntent = null;
        _weightCts?.Cancel();
        var changes = new Dictionary<string, object> { [isA ? "id_a" : "id_b"] = picked.Id, ["weight_a"] = weight };
        if (newOther != other && newOther.Length > 0) changes[isA ? "id_b" : "id_a"] = newOther;
        _ = GuardedAsync(async () =>
        {
            if (await WriteAsync(changes) && _selection != null) ApplySelection(_selection, full: true);
        });
    }

    partial void OnPresetIndexChanged(int value)
    {
        if (_suppress) return;
        List<PleromaPreset> presets = ListedPresets;
        if (value < 0 || value >= presets.Count) return;   // “自定义”只是显示，不写
        PleromaPreset p = presets[value];
        _ = UsePresetAsync(p, showResult: false);
    }

    /// <summary>配比回到这两个模型的默认值。</summary>
    [RelayCommand]
    private void ResetWeight() => WeightPercent = Math.Round(TunedWeight(CurrentA, CurrentB) * 100);

    partial void OnWeightPercentChanged(double value)
    {
        if (_suppress) return;
        double weight = Math.Clamp(Math.Round(value) / 100.0, 0, 1);
        if (Draft is { } draft) draft.Weight = weight;
        else _fusionIntent = null;
        _suppress = true;
        try { PresetIndex = CurrentPresetIndex(); }
        finally { _suppress = false; }
        if (Draft != null) return;
        // 拖动时连续触发：停下 400 毫秒后再写入，免得输入法跟着每一格重新加载。
        _weightCts?.Cancel();
        _weightCts?.Dispose();
        var cts = new CancellationTokenSource();
        _weightCts = cts;
        _ = CommitWeightAsync(weight, cts.Token);
    }

    private Task CommitWeightAsync(double weight, CancellationToken token) =>
        GuardedAsync(async () =>
        {
            await Task.Delay(400, token);
            await WriteAsync(new Dictionary<string, object> { ["weight_a"] = weight }, token);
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
            if (!await DownloadLibraryAssetAsync(m)) return;
            await CommitDraftIfReadyAsync();
            await EnableRefinerIfWantedAsync();
        });

    private async Task<bool> DownloadLibraryAssetAsync(PleromaModel m)
    {
        ManagerMessage = "";
        if (!m.CanDownload)
        {
            ShowManagerMessage(DownloadUnpublishedText, error: true);
            return false;
        }
        string dir = _library?.Dir ?? "";
        if (_downloader == null || dir.Length == 0)
        {
            ShowManagerMessage("这个版本不支持在线下载模型库里的模型。", error: true);
            return false;
        }
        if (IsLibraryDownloading) return false;

        LibraryDownloadingId = m.Id;
        LibraryDownloadProgress = LibraryPartialProgress(m);
        using var cts = new CancellationTokenSource();
        _libraryDownloadCts = cts;
        try
        {
            using (Busy.Begin())
            {
                var progress = new ThrottledProgress(p =>
                {
                    if (ReferenceEquals(_libraryDownloadCts, cts)) LibraryDownloadProgress = p;
                });
                // 下载循环放到线程池上，界面线程只收限频后的进度
                await Task.Run(() => PleromaDownloads.InstallAsync(_downloader, m, dir, progress, cts.Token));
            }
            ShowManagerMessage($"已下载 {m.DisplayTitle}。", error: false);
            Feedback.Show(FeedbackSeverity.Success, $"已下载 {m.DisplayTitle}", "");
            await RefreshPleromaAsync(full: true);
            return !cts.IsCancellationRequested && IsAvailable(m.Id);
        }
        catch (OperationCanceledException) when (cts.IsCancellationRequested)
        {
            ShowManagerMessage($"已停止下载 {m.DisplayTitle}。已下载的部分保留 {ModelDownloadService.PartialKeepDays} 天，点“继续下载”接着下。",
                error: false);
            return false;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or InvalidOperationException or HttpRequestException)
        {
            ShowManagerMessage($"{m.DisplayTitle} 下载失败：{ex.Message}", error: true);
            Feedback.Show(FeedbackSeverity.Error, $"{m.DisplayTitle} 下载失败", ex.Message);
            return false;
        }
        finally
        {
            _libraryDownloadCts = null;
            LibraryDownloadingId = "";
        }
    }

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

    /// <summary>启用这个预设要下载的全部模型：汇流时连同 Ennoia。</summary>
    internal List<PleromaModel> DownloadList(PleromaPreset p, bool henosis)
    {
        List<PleromaModel> missing = MissingModels(p);
        if (henosis && Refiner is { Available: false } r) missing.Add(r);
        return missing;
    }

    /// <summary>名录里有精排模型，可以用汇流。</summary>
    internal bool HasRefiner => Refiner != null;

    /// <summary>配置里已启用精排。</summary>
    internal bool RefineActive => _selection is { Refine: true };

    /// <summary>预设的两个模型都在名录里，没下载的也都能下载。</summary>
    internal bool CanUsePreset(PleromaPreset p) =>
        FindModel(p.A) != null && FindModel(p.B) != null && MissingModels(p).All(m => m.CanDownload);

    /// <summary>当前启用的正是这个预设（模型和权重都一致）。</summary>
    internal bool IsCurrentPreset(PleromaPreset p) =>
        IsSyzygyActive && _selection!.IdA == p.A && _selection.IdB == p.B && Math.Abs(_selection.WeightA - p.WeightA) < 0.005;

    /// <summary>组合推理已启用（不是还在等下载的草稿）。</summary>
    internal bool IsSyzygyActive => Draft == null && _selection is { Enabled: true, Mode: "fused" };

    /// <summary>输入法有模型可用：组合、模型库里的单个模型，或“模型”页下载的模型。</summary>
    internal bool HasActiveModel =>
        IsSyzygyActive || (LibraryInCharge && _selection!.Mode == "single") ||
        (!LibraryInCharge && Items.Any(c => c.Item.Active && c.Item.Installed));

    /// <summary>预设说明里的短名（同卡片上的名字）。</summary>
    internal string ShortModelName(string id) => FindModel(id)?.ShortTitle ?? id;

    /// <summary>
    /// 下载预设缺的模型（一个接一个），两个都下好就启用这个组合；汇流再接着下 Ennoia，到了自动启用精排。
    /// 下载失败或停止时原因写在 ManagerMessage。henosis 由引导给出（点“使用”才换模式），不给时按当前模式。
    /// </summary>
    internal Task UsePresetAsync(PleromaPreset p, bool showResult = true, bool? henosis = null) =>
        GuardedAsync(async () =>
        {
            List<PleromaModel> missing = MissingModels(p);
            // 只是换了预设、模型都在时不自动下 Ennoia，卡片的蒙版上有下载按钮
            bool withRefiner = (henosis ?? (_wantsHenosis && missing.Count > 0)) && Refiner is { Available: false, CanDownload: true };
            if ((missing.Count > 0 || withRefiner) && IsLibraryDownloading) return;
            if (henosis is { } wanted) _wantsHenosis = wanted;
            ManagerMessage = "";
            var intent = new FusionIntent(p.A, p.B, p.WeightA, showDraft: missing.Count > 0 && Draft != null, p);
            SetFusionIntent(intent);
            try
            {
                foreach (PleromaModel m in missing)
                {
                    if (!ReferenceEquals(_fusionIntent, intent) || !await DownloadLibraryAssetAsync(m)) return;
                }
                if (!await CommitFusionAsync(intent)) return;
                if (withRefiner && Refiner is { } refiner)
                {
                    if (!await DownloadLibraryAssetAsync(refiner)) return;
                    await EnableRefinerIfWantedAsync();
                }
                if (showResult || missing.Count > 0)
                    ShowManagerMessage($"已启用“{p.Name}”，下一次按键生效。", error: false);
            }
            finally
            {
                if (ReferenceEquals(_fusionIntent, intent))
                {
                    SetFusionIntent(intent.ShowDraft ? new FusionIntent(intent.A, intent.B, intent.Weight, showDraft: true) : null);
                    if (_selection != null) ApplySelection(_selection, full: false);
                }
            }
        });
}
