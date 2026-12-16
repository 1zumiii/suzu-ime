using System.Collections.ObjectModel;
using System.IO;
using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>“我的规则”里的一张卡片。</summary>
public sealed partial class WorkshopRuleCardViewModel : ObservableObject
{
    private readonly FormulaWorkshopViewModel _owner;

    public WorkshopRuleCardViewModel(FormulaWorkshopViewModel owner, WorkshopRule rule)
    {
        _owner = owner;
        Rule = rule;
        _enabled = rule.Enabled;
    }

    public WorkshopRule Rule { get; }

    public string Glyph => Rule.Mode.Glyph();
    public string Title => Rule.DisplayTitle;
    public string ModeText => Rule.Mode.Title();
    public string Formula => Rule.FormulaDisplay;

    /// <summary>卡片的公式行“AB → AA又BB”：左边是原词占位（固定读音为拼写），右边是公式，不举具体例子。</summary>
    public string MappingSource => Rule.Mode == FormulaRuleMode.Alias
        ? Rule.Preview("").Source
        : Rule.Tokens.Any(t => t.Kind == FormulaTokenKind.Var2) ? "AB" : "A";
    public string MappingTarget => Rule.Mode == FormulaRuleMode.Alias ? Rule.Preview("").Surface : Formula;
    public bool ShowSemantic => Rule.RestoreContext && Rule.Mode != FormulaRuleMode.Alias;
    public double ContentOpacity => Enabled ? 1.0 : 0.48;
    public string ToggleName => $"启用或停用 {Title}";

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(ContentOpacity))]
    private bool _enabled;

    partial void OnEnabledChanged(bool value)
    {
        if (Rule.Enabled == value) return;
        Rule.Enabled = value;
        _ = _owner.PersistAsync();
    }
}

/// <summary>
/// 造词工坊页（ime-198），照 Mac 定稿 FormulaWorkshopView：规则以卡片列出，开关、编辑、删除后立即写入
/// suzu_variants.yaml。写入前用核心 suzu_formula_validate_json（经 SuzuServer 的 formula.validate）校验，
/// 校验不过不写盘，界面恢复为文件里的规则。核心约每 2 秒检查一次文件，改动无需重新部署。
/// </summary>
public sealed partial class FormulaWorkshopViewModel : PageViewModelBase
{
    private readonly IStatusSource? _status;
    private readonly Func<string>? _userDir;
    private readonly Func<string, Task<FormulaValidationResult>> _validate;
    private readonly Func<IEnumerable<string>>? _sharedDirs;
    private Task<PinyinLookup>? _pinyin;

    public FormulaWorkshopViewModel(IFeedbackService feedback, IBusyService busy, IStatusSource? status,
        Func<string>? userDir = null,
        Func<string, Task<FormulaValidationResult>>? validate = null,
        Func<IEnumerable<string>>? sharedDirs = null)
        : base(feedback, busy)
    {
        _status = status;
        _userDir = userDir;
        _validate = validate ?? (yaml => FormulaWorkshopStore.ValidateAsync(yaml));
        _sharedDirs = sharedDirs;
        Cards.CollectionChanged += (_, _) => NotifyCounts();
    }

    /// <summary>选择要导入的规则文件（由组合根注入窗口选择器）。</summary>
    public Func<Task<string?>>? PickImportFile { get; init; }

    /// <summary>选择导出位置，参数为建议文件名。</summary>
    public Func<string, Task<string?>>? PickExportFile { get; init; }

    public ObservableCollection<WorkshopRuleCardViewModel> Cards { get; } = new();

    public IReadOnlyList<WorkshopRule> Rules => Cards.Select(c => c.Rule).ToList();

    public int EnabledCount => Cards.Count(c => c.Enabled);
    public bool IsEmpty => Cards.Count == 0;
    public bool HasRules => Cards.Count > 0;
    public bool CanTry => EnabledCount > 0;
    public string CountText => $"已启用 {EnabledCount} / {Cards.Count} 条规则";

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasError))]
    private string _errorText = "";

    public bool HasError => ErrorText.Length > 0;

    private void NotifyCounts()
    {
        OnPropertyChanged(nameof(EnabledCount));
        OnPropertyChanged(nameof(IsEmpty));
        OnPropertyChanged(nameof(HasRules));
        OnPropertyChanged(nameof(CanTry));
        OnPropertyChanged(nameof(CountText));
    }

    protected override Task OnActivateAsync(CancellationToken cancellationToken)
    {
        Load();
        _ = PinyinAsync();
        return Task.CompletedTask;
    }

    public void Load()
    {
        string yaml = FormulaWorkshopStore.Load(ResolveUserDir());
        SetRules(WorkshopCodec.Parse(yaml));
    }

    private void SetRules(IEnumerable<WorkshopRule> rules)
    {
        foreach (WorkshopRuleCardViewModel old in Cards) old.PropertyChanged -= OnCardChanged;
        Cards.Clear();
        foreach (WorkshopRule r in rules)
        {
            var card = new WorkshopRuleCardViewModel(this, r);
            card.PropertyChanged += OnCardChanged;
            Cards.Add(card);
        }
    }

    private void OnCardChanged(object? sender, System.ComponentModel.PropertyChangedEventArgs e)
    {
        if (e.PropertyName == nameof(WorkshopRuleCardViewModel.Enabled)) NotifyCounts();
    }

    /// <summary>新建或编辑完成后写入；isNew 为 false 时按 Id 替换。</summary>
    public Task ApplyAsync(WorkshopRule updated, bool isNew)
    {
        List<WorkshopRule> next = Rules.ToList();
        if (isNew)
        {
            next.Add(updated);
        }
        else
        {
            int idx = next.FindIndex(r => r.Id == updated.Id);
            if (idx >= 0) next[idx] = updated;
        }
        SetRules(next);
        return PersistAsync();
    }

    public Task DeleteAsync(WorkshopRule rule)
    {
        SetRules(Rules.Where(r => r.Id != rule.Id).ToList());
        return PersistAsync();
    }

    /// <summary>把当前规则写盘；校验不过时提示并恢复为文件里的规则。</summary>
    public async Task PersistAsync()
    {
        string yaml = WorkshopCodec.Serialize(Rules);
        string? error = await SaveYamlAsync(yaml);
        if (error != null)
        {
            Load();
            ErrorText = error;
        }
        else
        {
            ErrorText = "";
        }
    }

    /// <summary>校验后原子写入；成功返回 null，失败返回给用户看的原因。</summary>
    private async Task<string?> SaveYamlAsync(string yaml)
    {
        FormulaValidationResult check = await _validate(yaml);
        if (!check.Ok)
            return string.Join("；", check.Errors.Select(e => e.DisplayText));
        try
        {
            FormulaWorkshopStore.SaveAtomic(ResolveUserDir(), yaml);
            return null;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            return ex.Message;
        }
    }

    /// <summary>编辑弹窗实时校验：把草稿放进当前规则里一起校验，重码等冲突才查得出来。</summary>
    public Task<FormulaValidationResult> ValidateDraftAsync(WorkshopRule draft, bool isNew)
    {
        List<WorkshopRule> list = Rules.ToList();
        if (isNew)
        {
            list.Add(draft);
        }
        else
        {
            int idx = list.FindIndex(r => r.Id == draft.Id);
            if (idx >= 0) list[idx] = draft;
        }
        return _validate(WorkshopCodec.Serialize(list));
    }

    public async Task ImportAsync(string path)
    {
        string text;
        try
        {
            text = await File.ReadAllTextAsync(path);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            ErrorText = "导入失败：" + ex.Message;
            return;
        }
        string? error = await SaveYamlAsync(text);
        Load();
        ErrorText = error == null ? "" : "导入失败：" + error;
    }

    public async Task ExportAsync(string path)
    {
        try
        {
            await File.WriteAllTextAsync(path, WorkshopCodec.Serialize(Rules), new System.Text.UTF8Encoding(false));
            ErrorText = "";
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            ErrorText = "导出失败：" + ex.Message;
        }
    }

    /// <summary>自动注音表，首次进入页面时在后台读取。</summary>
    public Task<PinyinLookup> PinyinAsync() =>
        _pinyin ??= Task.Run(() => PinyinLookup.LoadFrom(SharedDirs()));

    private IEnumerable<string> SharedDirs()
    {
        if (_sharedDirs != null) return _sharedDirs();
        var dirs = new List<string>();
        string? fromStatus = _status?.CurrentStatus?.SharedDir;
        if (!string.IsNullOrWhiteSpace(fromStatus)) dirs.Add(fromStatus);
        // 设置程序装在 <安装目录>\settings，方案数据在 <安装目录>\share
        dirs.Add(Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "..", "share")));
        dirs.Add(Path.Combine(AppContext.BaseDirectory, "share"));
        dirs.Add(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles), "Suzu", "share"));
        return dirs;
    }

    private string ResolveUserDir()
    {
        if (_userDir != null) return _userDir();
        string? fromStatus = _status?.CurrentStatus?.UserDir;
        if (!string.IsNullOrWhiteSpace(fromStatus)) return fromStatus;
        string localAppData = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        return Path.Combine(localAppData, "Suzu", "rime");
    }
}
