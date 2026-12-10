using System.Collections.ObjectModel;
using System.ComponentModel;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>
/// 使用引导（首次安装后打开，或从导航栏“使用引导”打开）。步骤、文案与 Mac 的 SetupGuideView 对齐：
/// 添加输入法 → 选择推理模式。Mac 的“辅助功能”步骤 Windows 不需要：TSF 直接提供光标前的文字。
/// 推理模式借用“模型”页的视图模型，选择、下载和启用的逻辑与模型页是同一份。
/// </summary>
public sealed partial class SetupGuideViewModel : ObservableObject
{
    public const int InputStep = 0;
    public const int ModelStep = 1;
    private const int StepCount = 2;

    private readonly Func<bool> _isListed;
    private readonly Func<bool> _addSuzu;
    private List<PleromaPreset> _presets = new();

    /// <param name="startStep">从哪一步开始；不给时没添加输入法从第 1 步开始，已添加（重新打开引导）直接到推理模式，同 Mac。
    /// 升级后自动弹出时给 <see cref="ModelStep"/>，只介绍推理模式。</param>
    public SetupGuideViewModel(ModelsViewModel? models, Func<bool>? isListed = null, Func<bool>? addSuzu = null, int? startStep = null)
    {
        Models = models;
        _isListed = isListed ?? InputMethodList.IsSuzuListed;
        _addSuzu = addSuzu ?? InputMethodList.TryAddSuzu;
        _inputListed = _isListed();
        _stepIndex = startStep ?? (_inputListed ? ModelStep : InputStep);
        // 同 Mac：默认展示联合推理（引导页要介绍新功能），只是展示，点“使用”才生效
        _useSyzygy = HasPleroma;
        if (models != null) models.PropertyChanged += OnModelsChanged;
        RefreshModels();
    }

    public ModelsViewModel? Models { get; }

    public bool HasPleroma => Models?.HasPleroma == true;

    // ---- 步骤

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(IsInputStep), nameof(IsModelStep), nameof(StepCaption), nameof(StepTitle),
        nameof(StepSummary), nameof(PrimaryButtonText), nameof(SecondaryButtonText))]
    private int _stepIndex;

    public bool IsInputStep => StepIndex == InputStep;

    public bool IsModelStep => StepIndex == ModelStep;

    public string StepCaption => $"第 {StepIndex + 1} 步，共 {StepCount} 步";

    public string StepTitle => IsInputStep ? "把 Suzu 添加到输入法" : "选择推理模式";

    public string StepSummary => IsInputStep
        ? "添加后，按 Win + 空格就能切换到 Suzu。"
        : "新增联合推理：两个模型按权重一起打分，可按使用场景选组合。模型都在本机运行，不下载也能输入。";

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
    [NotifyPropertyChangedFor(nameof(InputStatusText), nameof(InputRailStatus), nameof(InputNotListed), nameof(InputStepName))]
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
        if (value && IsInputStep) StepIndex = ModelStep;
    }

    /// <summary>对话框开着时定时调用：用户可能在系统设置里添加或移除，模型也可能在下载。</summary>
    public async Task PollAsync()
    {
        InputListed = _isListed();
        if (Models != null) await Models.PollAsync();
    }

    // ---- 第 2 步：推理模式

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(UseSingle), nameof(ModeSubtitle), nameof(ShowPresetRow), nameof(ShowSingleRow))]
    private bool _useSyzygy;

    public bool UseSingle => !UseSyzygy;

    public string ModeSubtitle => UseSyzygy ? "两个模型按权重组合打分" : "用一个模型打分";

    public string ModelRailStatus => ModelReady ? "已就绪" : "可选";

    public string ModelStepName => $"第 2 步，推理模式，{ModelRailStatus}";

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(ModelRailStatus), nameof(ModelStepName))]
    private bool _modelReady;

    // 联合推理：预设下拉框

    public bool ShowPresetRow => UseSyzygy && HasPleroma;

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
    private bool _isLibraryDownloading;

    [ObservableProperty]
    private double _libraryDownloadPercent;

    private PleromaPreset? SelectedPreset =>
        PresetIndex >= 0 && PresetIndex < _presets.Count ? _presets[PresetIndex] : null;

    partial void OnPresetIndexChanged(int value) => RefreshPreset();

    [RelayCommand]
    private Task UsePreset() =>
        Models != null && SelectedPreset is { } p ? Models.UsePresetAsync(p) : Task.CompletedTask;

    [RelayCommand]
    private void CancelDownload() => Models?.CancelLibraryDownloadCommand.Execute(null);

    // 单模型：正在用的模型，没有时是名录里的第一个（推荐模型）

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
        List<PleromaModel> missing = m.MissingModels(p);
        long bytes = missing.Sum(x => x.SizeBytes + x.VocabSizeBytes);
        PresetDetail = missing.Count == 0 ? $"{pair} · 已下载" : $"{pair} · 需下载 {bytes / (1024.0 * 1024.0):F1} MB";
        bool busy = m.IsLibraryDownloading;
        PresetIsCurrent = m.IsCurrentPreset(p);
        ShowPresetUse = !PresetIsCurrent && missing.Count == 0 && !busy;
        ShowPresetDownload = !PresetIsCurrent && missing.Count > 0 && !busy;
    }

    /// <summary>对话框关闭时调用：不再跟着模型页的变化刷新。</summary>
    public void Detach()
    {
        if (Models != null) Models.PropertyChanged -= OnModelsChanged;
    }
}
