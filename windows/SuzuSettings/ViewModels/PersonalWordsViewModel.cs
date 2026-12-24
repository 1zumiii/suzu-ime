using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>个人词汇系统页：自动学到的词汇（开关、数字、图表、词汇面板），以及手写的候选映射。</summary>
public sealed class PersonalWordsViewModel : PageViewModelBase
{
    /// <summary>动态个人词汇的开关，只在本页显示，“输入功能”页把它排除。</summary>
    public const string SwitchPath = "suzu_personal/phrases";

    private readonly DynamicSettingsViewModel _settings;

    public PersonalWordsViewModel(IFeedbackService feedback, IBusyService busy,
        DynamicSettingsViewModel settings, LearnedWordsViewModel learned, CandidateMappingViewModel mapping)
        : base(feedback, busy)
    {
        _settings = settings;
        Learned = learned;
        Mapping = mapping;
        _settings.PropertyChanged += (_, e) =>
        {
            if (e.PropertyName != nameof(DynamicSettingsViewModel.Fields)) return;
            OnPropertyChanged(nameof(Switch));
            OnPropertyChanged(nameof(HasSwitch));
        };
    }

    public LearnedWordsViewModel Learned { get; }
    public CandidateMappingViewModel Mapping { get; }

    /// <summary>开关；还没读到设置，或核心太旧没有这一项时为 null。</summary>
    public BoolFieldViewModel? Switch => _settings.Fields.OfType<BoolFieldViewModel>().FirstOrDefault();
    public bool HasSwitch => Switch != null;

    protected override Task OnActivateAsync(CancellationToken cancellationToken) => Task.WhenAll(
        _settings.ActivateAsync(cancellationToken),
        Learned.LoadAsync(Models.LearnedFilter.Default),
        Mapping.ActivateAsync(cancellationToken));
}
