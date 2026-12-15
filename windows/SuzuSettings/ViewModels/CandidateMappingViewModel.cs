using System.Collections.ObjectModel;
using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>候选映射的一行，可直接编辑。</summary>
public sealed partial class CandidateMappingRowViewModel : ObservableObject
{
    private readonly CandidateMappingViewModel _owner;

    public CandidateMappingRowViewModel(CandidateMappingViewModel owner, string key = "", string candidates = "")
    {
        _owner = owner;
        _key = key;
        _candidates = candidates;
    }

    [ObservableProperty]
    private string _key;

    [ObservableProperty]
    private string _candidates;

    partial void OnKeyChanged(string value) => _owner.MarkDirty();

    partial void OnCandidatesChanged(string value) => _owner.MarkDirty();

    public void Remove() => _owner.RemoveRow(this);
}

/// <summary>
/// 候选映射页（照 Mac 的“候选映射”）：编辑用户目录下的 emoji_custom.txt。
/// 键全是字母时按拼音匹配，否则按词匹配；候选插在拼音首选或该词之后。保存后几秒内生效。
/// </summary>
public sealed partial class CandidateMappingViewModel : PageViewModelBase
{
    private readonly IStatusSource? _status;
    private readonly Func<string>? _userDir;

    public CandidateMappingViewModel(IFeedbackService feedback, IBusyService busy, IStatusSource? status,
        Func<string>? userDir = null)
        : base(feedback, busy)
    {
        _status = status;
        _userDir = userDir;
        Rows.CollectionChanged += (_, _) => OnPropertyChanged(nameof(IsEmpty));
    }

    public ObservableCollection<CandidateMappingRowViewModel> Rows { get; } = new();

    public bool IsEmpty => Rows.Count == 0;

    [ObservableProperty]
    private bool _isDirty;

    // ---- 造词工坊（suzu_variants.yaml）----
    [ObservableProperty]
    private bool _isWorkshopTab;

    public bool IsFixedTab => !IsWorkshopTab;

    partial void OnIsWorkshopTabChanged(bool value) => OnPropertyChanged(nameof(IsFixedTab));

    [ObservableProperty]
    private string _formulaYaml = "";

    [ObservableProperty]
    private bool _formulaDirty;

    [ObservableProperty]
    private bool _formulaValid = true;

    [ObservableProperty]
    private string _formulaStatsText = "默认空规则";

    public ObservableCollection<string> FormulaErrors { get; } = new();
    public ObservableCollection<string> FormulaWarnings { get; } = new();
    public ObservableCollection<string> FormulaPreviews { get; } = new();

    public bool HasFormulaErrors => FormulaErrors.Count > 0;
    public bool HasFormulaWarnings => FormulaWarnings.Count > 0;
    public bool HasFormulaPreviews => FormulaPreviews.Count > 0;
    public bool CanSaveFormula => FormulaDirty && FormulaValid;

    partial void OnFormulaYamlChanged(string value)
    {
        if (!_loading)
        {
            FormulaDirty = true;
            OnPropertyChanged(nameof(CanSaveFormula));
        }
    }

    partial void OnFormulaDirtyChanged(bool value) => OnPropertyChanged(nameof(CanSaveFormula));
    partial void OnFormulaValidChanged(bool value) => OnPropertyChanged(nameof(CanSaveFormula));

    private bool _loading;

    internal void MarkDirty()
    {
        if (!_loading) IsDirty = true;
    }

    public void AddRow()
    {
        Rows.Add(new CandidateMappingRowViewModel(this));
        IsDirty = true;
    }

    internal void RemoveRow(CandidateMappingRowViewModel row)
    {
        if (Rows.Remove(row)) IsDirty = true;
    }

    protected override async Task OnActivateAsync(CancellationToken cancellationToken)
    {
        // 有未保存的改动时切回本页不覆盖
        if (!IsDirty) Load();
        if (!FormulaDirty) await ReloadFormulaAsync();
    }

    public async Task ReloadFormulaAsync()
    {
        _loading = true;
        try
        {
            FormulaYaml = FormulaWorkshopStore.Load(ResolveUserDir());
            FormulaDirty = false;
        }
        finally
        {
            _loading = false;
        }
        await ValidateFormulaAsync();
    }

    public async Task ValidateFormulaAsync()
    {
        FormulaValidationResult res = await FormulaWorkshopStore.ValidateAsync(FormulaYaml);
        FormulaValid = res.Ok;
        FormulaStatsText = $"显式项 {res.CompiledItems} · 重组模板 {res.InverseRules}";
        FormulaErrors.Clear();
        foreach (var e in res.Errors) FormulaErrors.Add(e.DisplayText);
        FormulaWarnings.Clear();
        foreach (var w in res.Warnings) FormulaWarnings.Add(w.DisplayText);
        FormulaPreviews.Clear();
        foreach (var p in res.Previews.Take(30)) FormulaPreviews.Add(p.DisplayLine);
        OnPropertyChanged(nameof(HasFormulaErrors));
        OnPropertyChanged(nameof(HasFormulaWarnings));
        OnPropertyChanged(nameof(HasFormulaPreviews));
        OnPropertyChanged(nameof(CanSaveFormula));
    }

    public void AppendInverseRule(string template, bool restoreContext)
    {
        string baseYaml = EnsureFormulaHeader(FormulaYaml);
        string prefix = template == "AA又BB" ? "open-repeat" : "open-double";
        string rid = NextFormulaRuleId(baseYaml, prefix);
        string block = $"  - id: {rid}\n    inverse: {template}\n" + (restoreContext ? "    context: source\n" : "");
        FormulaYaml = baseYaml + block;
    }

    public void AppendAliasRule(string surface, string spelling)
    {
        if (string.IsNullOrWhiteSpace(surface) || string.IsNullOrWhiteSpace(spelling)) return;
        string baseYaml = EnsureFormulaHeader(FormulaYaml);
        string rid = NextFormulaRuleId(baseYaml, "alias");
        FormulaYaml = baseYaml + $"  - id: {rid}\n    form: \"{surface.Trim()}\"\n    spelling: \"{spelling.Trim()}\"\n";
    }

    public void ClearFormulaYaml()
    {
        FormulaYaml = "";
    }

    public async Task SaveFormulaAsync()
    {
        await ValidateFormulaAsync();
        if (!FormulaValid)
        {
            Feedback.Show(FeedbackSeverity.Error, "规则校验未通过", "请先修复错误后再保存，原有规则未改动。");
            return;
        }
        try
        {
            FormulaWorkshopStore.SaveAtomic(ResolveUserDir(), FormulaYaml);
            FormulaDirty = false;
            Feedback.Show(FeedbackSeverity.Success, "已保存造词工坊规则", $"{FormulaStatsText}，将在下次组字生效。");
        }
        catch (Exception ex)
        {
            Feedback.Show(FeedbackSeverity.Error, "保存失败", ex.Message);
        }
    }

    private static string EnsureFormulaHeader(string yaml)
    {
        if (string.IsNullOrWhiteSpace(yaml)) return "version: 1\nrules:\n";
        string outYaml = yaml.EndsWith('\n') ? yaml : yaml + "\n";
        if (!outYaml.Contains("rules:")) outYaml += "rules:\n";
        return outYaml;
    }

    private static string NextFormulaRuleId(string yaml, string prefix)
    {
        int i = 1;
        while (yaml.Contains($"id: {prefix}-{i}")) i++;
        return $"{prefix}-{i}";
    }

    /// <summary>重新读取文件，放弃未保存的改动。</summary>
    public Task ReloadAsync() => GuardedAsync(() =>
    {
        Load();
        return Task.CompletedTask;
    });

    public Task SaveAsync() => GuardedAsync(() =>
    {
        int n;
        try
        {
            n = CandidateMappingStore.Save(ResolveUserDir(),
                Rows.Select(r => new CandidateMapping(r.Key, r.Candidates)).ToList());
        }
        catch (ArgumentException ex)
        {
            Feedback.Show(FeedbackSeverity.Error, "没有保存", ex.Message);
            return Task.CompletedTask;
        }
        Load();
        Feedback.Show(FeedbackSeverity.Success, "已保存", $"共 {n} 条映射，几秒后生效。");
        return Task.CompletedTask;
    });

    private void Load()
    {
        _loading = true;
        try
        {
            Rows.Clear();
            foreach (CandidateMapping m in CandidateMappingStore.Load(ResolveUserDir()))
                Rows.Add(new CandidateMappingRowViewModel(this, m.Key, m.Candidates));
            IsDirty = false;
        }
        finally
        {
            _loading = false;
        }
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
