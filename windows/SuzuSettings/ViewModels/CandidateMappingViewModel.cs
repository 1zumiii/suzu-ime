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

    protected override Task OnActivateAsync(CancellationToken cancellationToken)
    {
        // 有未保存的改动时切回本页不覆盖
        if (IsDirty) return Task.CompletedTask;
        Load();
        return Task.CompletedTask;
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
