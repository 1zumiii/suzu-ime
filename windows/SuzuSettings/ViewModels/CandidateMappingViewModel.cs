using System.Collections.ObjectModel;
using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>“我的映射”里的一行：平时只显示，点击或点铅笔进入行内编辑。</summary>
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

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(IsDisplaying))]
    private bool _isEditing;

    public bool IsDisplaying => !IsEditing;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(CanCommit))]
    private string _editKey = "";

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(CanCommit))]
    private string _editCandidates = "";

    public bool CanCommit => EditKey.Trim().Length > 0 && EditCandidates.Trim().Length > 0;

    /// <summary>新加还没保存过的行，取消编辑时直接移除。</summary>
    internal bool IsNewDraft { get; set; }

    public string EditName => $"编辑 {Key}";
    public string DeleteName => $"删除 {Key}";

    partial void OnKeyChanged(string value)
    {
        OnPropertyChanged(nameof(EditName));
        OnPropertyChanged(nameof(DeleteName));
    }

    public void BeginEdit() => _owner.BeginEdit(this);
    public Task CommitAsync() => _owner.CommitEditAsync();
    public void Cancel() => _owner.CancelEdit();
    public Task RemoveAsync() => _owner.DeleteAsync(this);
}

/// <summary>
/// 候选映射页，照 Mac 定稿 EmojiMappingView：编辑用户目录下的 emoji_custom.txt。
/// 每行行内编辑，按回车或点对勾即保存整份文件；键全是字母时按拼音匹配，否则按词匹配。保存后几秒内生效。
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
        Rows.CollectionChanged += (_, _) =>
        {
            OnPropertyChanged(nameof(IsEmpty));
            OnPropertyChanged(nameof(HasRows));
            OnPropertyChanged(nameof(CountText));
        };
    }

    public ObservableCollection<CandidateMappingRowViewModel> Rows { get; } = new();

    public bool IsEmpty => Rows.Count == 0;
    public bool HasRows => Rows.Count > 0;
    public string CountText => $"{Rows.Count(r => !r.IsNewDraft)} 项";

    public CandidateMappingRowViewModel? Editing { get; private set; }

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(StatusText), nameof(StatusGlyph), nameof(HasError))]
    private string _errorText = "";

    public bool HasError => ErrorText.Length > 0;

    public string StatusText =>
        HasError ? ErrorText : Editing != null ? "编辑中，按回车保存" : "所有修改均已保存";

    /// <summary>底部状态行图标：出错为警告，编辑中为铅笔，否则为对勾。</summary>
    public string StatusGlyph => HasError ? "" : Editing != null ? "" : "";

    private void SetEditing(CandidateMappingRowViewModel? row)
    {
        Editing = row;
        OnPropertyChanged(nameof(Editing));
        OnPropertyChanged(nameof(StatusText));
        OnPropertyChanged(nameof(StatusGlyph));
        OnPropertyChanged(nameof(CountText));
    }

    protected override Task OnActivateAsync(CancellationToken cancellationToken)
    {
        // 正在编辑时切回本页不覆盖
        if (Editing == null) Load();
        return Task.CompletedTask;
    }

    /// <summary>右上角“添加映射”：末尾加一空行并进入编辑。</summary>
    public async Task AddAsync()
    {
        if (Editing != null) await CommitOrCancelAsync();
        var row = new CandidateMappingRowViewModel(this) { IsNewDraft = true };
        Rows.Add(row);
        row.EditKey = "";
        row.EditCandidates = "";
        row.IsEditing = true;
        SetEditing(row);
    }

    internal async void BeginEdit(CandidateMappingRowViewModel row)
    {
        if (Editing == row) return;
        if (Editing != null) await CommitOrCancelAsync();
        if (!Rows.Contains(row)) return;
        row.EditKey = row.Key;
        row.EditCandidates = row.Candidates;
        row.IsNewDraft = false;
        row.IsEditing = true;
        SetEditing(row);
    }

    /// <summary>保存正在编辑的行；键或候选为空时等同取消。</summary>
    public async Task CommitEditAsync()
    {
        CandidateMappingRowViewModel? row = Editing;
        if (row == null) return;
        string k = row.EditKey.Trim(), c = row.EditCandidates.Trim();
        if (k.Length == 0 || c.Length == 0)
        {
            CancelEdit();
            return;
        }
        string oldKey = row.Key, oldCandidates = row.Candidates;
        bool wasNew = row.IsNewDraft;
        row.Key = k;
        row.Candidates = c;
        if (await SaveAsync(wasNew ? null : new CandidateMapping(oldKey, oldCandidates), new CandidateMapping(k, c)))
        {
            row.IsNewDraft = false;
            row.IsEditing = false;
            SetEditing(null);
            Load();
        }
        else
        {
            // 保存失败：留在编辑状态，文件未改动
            row.Key = oldKey;
            row.Candidates = oldCandidates;
            row.IsNewDraft = wasNew;
        }
    }

    public void CancelEdit()
    {
        CandidateMappingRowViewModel? row = Editing;
        if (row == null) return;
        if (row.IsNewDraft) Rows.Remove(row);
        row.IsEditing = false;
        SetEditing(null);
    }

    /// <summary>点空白处或切到别的行：填全了就保存，否则取消。</summary>
    public Task CommitOrCancelAsync()
    {
        CandidateMappingRowViewModel? row = Editing;
        if (row == null) return Task.CompletedTask;
        if (row.CanCommit) return CommitEditAsync();
        CancelEdit();
        return Task.CompletedTask;
    }

    public async Task DeleteAsync(CandidateMappingRowViewModel row)
    {
        if (Editing == row) SetEditing(null);
        if (!Rows.Remove(row)) return;
        if (row.IsNewDraft) return;
        await SaveAsync(new CandidateMapping(row.Key, row.Candidates), null);
        Load();
    }

    /// <summary>重新读取文件，放弃正在编辑的内容。</summary>
    public Task ReloadAsync() => GuardedAsync(() =>
    {
        SetEditing(null);
        Load();
        return Task.CompletedTask;
    });

    /// <summary>
    /// 重新读文件，只把这一处改动（新增、修改或删除）应用上去再写回；失败时在底部状态行显示原因。
    /// 不整份写回页面上的列表：页面打开期间可能来过同步，旧列表会覆盖掉同步进来的条目。
    /// </summary>
    private Task<bool> SaveAsync(CandidateMapping? old, CandidateMapping? next)
    {
        try
        {
            string dir = ResolveUserDir();
            CandidateMappingStore.Save(dir, CandidateMappingStore.Apply(CandidateMappingStore.Load(dir), old, next));
            ErrorText = "";
            return Task.FromResult(true);
        }
        catch (Exception ex) when (ex is ArgumentException or IOException or UnauthorizedAccessException)
        {
            ErrorText = ex.Message;
            return Task.FromResult(false);
        }
    }

    private void Load()
    {
        Rows.Clear();
        foreach (CandidateMapping m in CandidateMappingStore.Load(ResolveUserDir()))
            Rows.Add(new CandidateMappingRowViewModel(this, m.Key, m.Candidates));
        OnPropertyChanged(nameof(CountText));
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
