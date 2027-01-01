using System.Collections.ObjectModel;
using System.ComponentModel;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>
/// 使用引导（首次安装后打开，或从导航栏“使用引导”打开）。步骤、文案与 Mac 的 SetupGuideView 对齐：
/// 添加输入法 → 选择输入方案 → 选择推理模式。Mac 的“辅助功能”步骤 Windows 不需要：TSF 直接提供光标前的文字。
/// 输入方案、推理模式分别借用“输入功能”页和“模型与推理”页的视图模型，读写、下载和启用的逻辑与设置页是同一份。
/// </summary>
public sealed partial class SetupGuideViewModel : ObservableObject
{
    public const int InputStep = 0;
    public const int SchemeStep = 1;
    public const int ModelStep = 2;
    private const int StepCount = 3;

    private readonly Func<bool> _isListed;
    private readonly Func<bool> _addSuzu;
    private List<PleromaPreset> _presets = new();

    /// <param name="startStep">从哪一步开始；不给时没添加输入法从第 1 步开始；已添加（安装程序会自动添加）从输入方案开始。</param>
    public SetupGuideViewModel(ModelsViewModel? models, Func<bool>? isListed = null, Func<bool>? addSuzu = null, int? startStep = null,
        DynamicSettingsViewModel? input = null)
    {
        Models = models;
        Input = input;
        _isListed = isListed ?? InputMethodList.IsSuzuListed;
        _addSuzu = addSuzu ?? InputMethodList.TryAddSuzu;
        _inputListed = _isListed();
        _stepIndex = startStep ?? (_inputListed ? SchemeStep : InputStep);
        // 同 Mac：默认展示汇流，只是展示，点“使用”才生效
        _modeIndex = HasPleroma ? ModelsViewModel.HenosisMode : ModelsViewModel.SingleMode;
        if (models != null) models.PropertyChanged += OnModelsChanged;
        RefreshModels();
        if (input != null) input.PropertyChanged += OnInputChanged;
        RefreshScheme();
    }

    public ModelsViewModel? Models { get; }

    /// <summary>“输入功能”页的视图模型，拼音方式在里面。</summary>
    public DynamicSettingsViewModel? Input { get; }

    public bool HasPleroma => Models?.HasPleroma == true;

    // ---- 步骤

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(IsInputStep), nameof(IsSchemeStep), nameof(IsModelStep), nameof(StepCaption), nameof(StepTitle),
        nameof(StepSummary), nameof(PrimaryButtonText), nameof(SecondaryButtonText))]
    private int _stepIndex;

    public bool IsInputStep => StepIndex == InputStep;

    public bool IsSchemeStep => StepIndex == SchemeStep;

    public bool IsModelStep => StepIndex == ModelStep;

    public string StepCaption => $"第 {StepIndex + 1} 步，共 {StepCount} 步";

    public string StepTitle => StepIndex switch
    {
        InputStep => "把 Suzu 添加到输入法",
        SchemeStep => "选择输入方案",
        _ => "选择推理模式",
    };

    public string StepSummary => StepIndex switch
    {
        InputStep => "添加后，按 Win + 空格就能切换到 Suzu。",
        SchemeStep => "之后也可以在设置的“输入功能”页更改。",
        _ => "模型都在本机运行，不下载也能输入。",
    };

    public string PrimaryButtonText => StepIndex == StepCount - 1 ? "完成" : "继续";

    /// <summary>第一步没有“上一步”：ContentDialog 的按钮文字为空时不显示。</summary>
    public string SecondaryButtonText => StepIndex > 0 ? "上一步" : "";

    /// <summary>点主按钮：还有下一步就前进并返回 true（对话框不关）。</summary>
    public bool Advance()
    {
        if (StepIndex >= StepCount - 1) return false;
        StepIndex++;
        return true;
    }

    public void Back()
    {
        if (StepIndex > 0) StepIndex--;
    }

    [RelayCommand]
    private void GoToStep(string index) => StepIndex = int.Parse(index);

    // ---- 第 1 步：添加输入法

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(InputStatusText), nameof(InputRailStatus), nameof(InputNotListed), nameof(InputStepName), nameof(SchemeDone))]
    private bool _inputListed;

    public bool InputNotListed => !InputListed;

    public string InputStatusText => InputListed ? "已添加" : "尚未添加";

    public string InputRailStatus => InputListed ? "已添加" : "必需";

    /// <summary>左侧步骤按钮的读屏名称。</summary>
    public string InputStepName => $"第 1 步，添加输入法，{InputRailStatus}";

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasAddError))]
    private string _addError = "";

    public bool HasAddError => AddError.Length > 0;

    [RelayCommand]
    private void AddInput()
    {
        AddError = "";
        if (_addSuzu())
        {
            InputListed = true;
            return;
        }
        AddError = "没能自动添加。请按下面的步骤在 Windows 设置里添加。";
    }

    partial void OnInputListedChanged(bool value)
    {
        if (value) AddError = "";
        // 用户刚添加好（在这里或在系统设置里）：进入下一步，同 Mac
        if (value && IsInputStep) StepIndex = SchemeStep;
    }

    /// <summary>对话框开着时定时调用：用户可能在系统设置里添加或移除，模型也可能在下载。</summary>
    public async Task PollAsync()
    {
        InputListed = _isListed();
        // 刚装好时服务可能还没启动，没读到设置就再读一次
        if (Input is { ShuangpinField: null, IsLoading: false }) await Input.ActivateAsync(CancellationToken.None);
        if (Models != null) await Models.PollAsync();
    }

    // ---- 第 2 步：输入方案。点选后立即保存

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(SchemeDone))]
    private bool _hasScheme;

    /// <summary>默认全拼，添加输入法后就能用。</summary>
    public bool SchemeDone => InputListed && HasScheme;

    [ObservableProperty]
    private bool _useFullPinyin;

    [ObservableProperty]
    private bool _useShuangpin;

    [ObservableProperty]
    private bool _useCode;

    /// <summary>装有形码方案（五笔等）时才列出这一项。</summary>
    [ObservableProperty]
    private bool _hasCode;

    [ObservableProperty]
    private string _codeDetail = "";

    [ObservableProperty]
    private IReadOnlyList<string> _codeChoices = Array.Empty<string>();

    /// <summary><see cref="CodeChoices"/> 里的下标；没选形码时为 -1。</summary>
    [ObservableProperty]
    private int _codeIndex = -1;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(SchemeStepName))]
    private string _schemeRailStatus = "可选";

    public string SchemeStepName => $"第 2 步，输入方案，{SchemeRailStatus}";

    [ObservableProperty]
    private string _fullPinyinDetail = "";

    [ObservableProperty]
    private string _shuangpinDetail = "";

    [ObservableProperty]
    private IReadOnlyList<string> _schemeChoices = Array.Empty<string>();

    /// <summary><see cref="SchemeChoices"/> 里的下标；全拼时为 -1。</summary>
    [ObservableProperty]
    private int _schemeIndex = -1;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasSchemeError))]
    private string _schemeError = "";

    public bool HasSchemeError => SchemeError.Length > 0;

    public void SetPinyinMode(bool shuangpin) => Input?.SetPinyinMode(shuangpin);

    // 换选项列表时下拉框会短暂给出 -1，SetShuangpinScheme 不理会
    partial void OnSchemeIndexChanged(int value)
    {
        if (Input?.Mode == InputMode.Shuangpin) Input.SetModeScheme(value);
    }

    partial void OnCodeIndexChanged(int value)
    {
        if (Input?.Mode == InputMode.Code) Input.SetModeScheme(value);
    }

    public void SetCodeMode() => Input?.SetMode(InputMode.Code);

    private void OnInputChanged(object? sender, PropertyChangedEventArgs e) => RefreshScheme();

    private void RefreshScheme()
    {
        if (Input?.ShuangpinField is not { } f)
        {
            HasScheme = false;
            SchemeError = Input?.LoadError ?? "";
            return;
        }
        InputMode mode = Input.Mode;
        int current = mode == InputMode.Shuangpin ? Math.Max(0, f.SelectedIndex) : 0;
        string Help(int i) => f.Meta.OptionHelp is { } h && i < h.Count ? h[i] : "";
        FullPinyinDetail = Help(0);
        ShuangpinDetail = current > 0 ? Help(current) : "每个音节只按两个键，支持小鹤、自然码、微软等方案。";
        if (!SchemeChoices.SequenceEqual(Input.ShuangpinSchemes)) SchemeChoices = Input.ShuangpinSchemes;
        SchemeIndex = current - 1;
        HasCode = Input.CodeField != null;
        CodeDetail = Input.CodeField?.CurrentHelp ?? "";
        if (!CodeChoices.SequenceEqual(Input.CodeSchemes)) CodeChoices = Input.CodeSchemes;
        CodeIndex = mode == InputMode.Code ? Input.ModeSchemeIndex : -1;
        UseFullPinyin = mode == InputMode.FullPinyin;
        UseShuangpin = mode == InputMode.Shuangpin;
        UseCode = mode == InputMode.Code;
        SchemeRailStatus = UseCode ? CodeChoices[CodeIndex] : f.Options[current];
        SchemeError = Input.SaveError;
        HasScheme = true;
    }

    // ---- 第 3 步：推理模式

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(UseHenosis), nameof(ModeSubtitle), nameof(ShowPresetRow), nameof(ShowSingleRow))]
    private int _modeIndex;

    partial void OnModeIndexChanged(int value) => RefreshPreset();

    public bool UseHenosis => ModeIndex == ModelsViewModel.HenosisMode;

    public string ModeSubtitle => ModeIndex switch
    {
        ModelsViewModel.HenosisMode => "适合连续输入",
        ModelsViewModel.SyzygyMode => "适合日常输入",
        _ => "适合轻量使用",
    };

    public string ModelRailStatus => ModelReady ? "已就绪" : "可选";

    public string ModelStepName => $"第 3 步，推理模式，{ModelRailStatus}";

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(ModelRailStatus), nameof(ModelStepName))]
    private bool _modelReady;

    // 交织、汇流：预设下拉框

    public bool ShowPresetRow => ModeIndex != ModelsViewModel.SingleMode && HasPleroma;

    /// <summary>预设下拉框，缺模型的带下载图标（同模型页）。</summary>
    [ObservableProperty]
    private ObservableCollection<PresetChoice> _presetChoices = new();

    [ObservableProperty]
    private int _presetIndex = -1;

    [ObservableProperty]
    private string _presetDetail = "";

    [ObservableProperty]
    private bool _presetIsCurrent;

    [ObservableProperty]
    private bool _showPresetUse;

    [ObservableProperty]
    private bool _showPresetDownload;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(CanSwitchMode))]
    private bool _isLibraryDownloading;

    public bool CanSwitchMode => !IsLibraryDownloading;

    [ObservableProperty]
    private double _libraryDownloadPercent;

    private PleromaPreset? SelectedPreset =>
        PresetIndex >= 0 && PresetIndex < _presets.Count ? _presets[PresetIndex] : null;

    partial void OnPresetIndexChanged(int value) => RefreshPreset();

    [RelayCommand]
    private Task UsePreset() =>
        Models != null && SelectedPreset is { } p ? Models.UsePresetAsync(p, henosis: UseHenosis) : Task.CompletedTask;

    [RelayCommand]
    private void CancelDownload() => Models?.CancelLibraryDownloadCommand.Execute(null);

    // 原初：正在用的模型，没有时是名录里的第一个（推荐模型）

    public bool ShowSingleRow => !ShowPresetRow;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasFeaturedModel), nameof(NoFeaturedModel))]
    private ModelItemViewModel? _featuredModel;

    public bool HasFeaturedModel => FeaturedModel != null;

    public bool NoFeaturedModel => FeaturedModel == null;

    // 下载、启用的结果（主窗口的提示条被对话框挡住，写在引导页里）

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasMessage))]
    private string _message = "";

    [ObservableProperty]
    private bool _messageIsError;

    public bool HasMessage => Message.Length > 0;

    private void OnModelsChanged(object? sender, PropertyChangedEventArgs e) => RefreshModels();

    private void RefreshModels()
    {
        ModelsViewModel? m = Models;
        if (m == null) return;

        // 下拉框只列能用的预设（模型都在名录里，没下载的能下载）；名称变了才换列表，免得选中项跳动
        List<PleromaPreset> presets = m.AllPresets.Where(m.CanUsePreset).ToList();
        var choices = presets.Select(p => new PresetChoice(p.Name, p, m.MissingModels(p).Count > 0)).ToList();
        if (!choices.Select(c => (c.Preset!.Id, c.Name, c.NeedsDownload))
                .SequenceEqual(PresetChoices.Select(c => (c.Preset!.Id, c.Name, c.NeedsDownload))))
        {
            string? keep = SelectedPreset?.Id;
            _presets = presets;
            PresetChoices = new ObservableCollection<PresetChoice>(choices);
            int index = presets.FindIndex(p => p.Id == keep);
            if (index < 0) index = presets.FindIndex(m.IsCurrentPreset);
            if (index < 0) index = presets.FindIndex(p => p.Id == "general");
            PresetIndex = index >= 0 ? index : presets.Count > 0 ? 0 : -1;
        }
        RefreshPreset();

        IsLibraryDownloading = m.IsLibraryDownloading;
        LibraryDownloadPercent = m.LibraryDownloadPercent;

        ModelItemViewModel? featured = m.Items.FirstOrDefault(c => c.Item.Active) ?? m.Items.FirstOrDefault();
        if (!ReferenceEquals(featured, FeaturedModel)) FeaturedModel = featured;

        ModelReady = m.HasActiveModel;
        if (m.HasPleromaError)
        {
            Message = m.PleromaError;
            MessageIsError = true;
        }
        else
        {
            Message = m.ManagerMessage;
            MessageIsError = m.ManagerMessageIsError;
        }
    }

    private void RefreshPreset()
    {
        ModelsViewModel? m = Models;
        PleromaPreset? p = SelectedPreset;
        if (m == null || p == null)
        {
            PresetDetail = "";
            PresetIsCurrent = ShowPresetUse = ShowPresetDownload = false;
            return;
        }
        int a = (int)Math.Round(p.WeightA * 100);
        string pair = $"{m.ShortModelName(p.A)} {a}% + {m.ShortModelName(p.B)} {100 - a}%";
        bool henosis = UseHenosis && m.HasRefiner;
        if (henosis) pair += $" + {m.EnnoiaName}";
        List<PleromaModel> missing = m.DownloadList(p, henosis);
        long bytes = missing.Sum(x => x.SizeBytes + x.VocabSizeBytes);
        PresetDetail = missing.Count == 0 ? $"{pair} · 已下载" : $"{pair} · 需下载 {bytes / (1024.0 * 1024.0):F1} MB";
        bool busy = m.IsLibraryDownloading;
        PresetIsCurrent = m.IsCurrentPreset(p) && m.RefineActive == henosis;
        ShowPresetUse = !PresetIsCurrent && missing.Count == 0 && !busy;
        ShowPresetDownload = !PresetIsCurrent && missing.Count > 0 && !busy;
    }

    /// <summary>对话框关闭时调用：不再跟着设置页的变化刷新。</summary>
    public void Detach()
    {
        if (Models != null) Models.PropertyChanged -= OnModelsChanged;
        if (Input != null) Input.PropertyChanged -= OnInputChanged;
    }
}
