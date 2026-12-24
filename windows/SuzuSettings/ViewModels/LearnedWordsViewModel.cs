using System.Collections.ObjectModel;
using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>词汇面板里的一行。</summary>
public sealed partial class LearnedWordRow : ObservableObject
{
    private readonly Func<DateTime> _now;

    public LearnedWordRow(LearnedWord word, Func<DateTime> now)
    {
        _word = word;
        _now = now;
    }

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(CountText), nameof(DayText))]
    private LearnedWord _word;

    /// <summary>多选状态：行首显示复选框，不显示删除按钮。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(ShowDelete))]
    private bool _isMultiSelect;

    [ObservableProperty]
    private bool _isSelected;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(ShowDelete))]
    private bool _isHovered;

    public bool ShowDelete => IsHovered && !IsMultiSelect;
    public string Text => Word.Text;
    public string Pinyin => Word.Pinyin;
    public string CountText => Word.Count.ToString();
    public string DayText => LearnedDate.Title(Word.Day, _now());
    public string DeleteName => $"删除 {Word.Text}";

    /// <summary>读屏读出的整行内容。</summary>
    public override string ToString() =>
        $"{Text}，{Pinyin}，学习 {CountText} 次，{DayText}{(IsMultiSelect && IsSelected ? "，已选中" : "")}";
}

/// <summary>
/// 自动学到的词汇（动态个人词汇系统）：主页的数字和图表，以及面板里的筛选、多选和删除。
/// 与 Mac 的 LearnedWordsStore 相同，词汇只存在输入核心里，这里不落盘。
/// </summary>
public sealed partial class LearnedWordsViewModel : ObservableObject
{
    private const int PageSize = 100;
    private const int MaxPage = 1000;          // 核心一次最多给这么多
    internal const int MaxItemsChars = 200_000; // 一次请求最多 1 MiB，条目多时分几次删

    private readonly ILearnedWordsService _service;
    private readonly Func<DateTime> _now;
    private readonly LearnedSelection _selection = new();
    private int _latest;
    private string? _lastToggled;

    public LearnedWordsViewModel(ILearnedWordsService service, Func<DateTime>? now = null)
    {
        _service = service;
        _now = now ?? (() => DateTime.Now);
    }

    public DateTime Now => _now();

    /// <summary>换了筛选就换一个新列表；删除后原地更新，滚动位置不动。</summary>
    [ObservableProperty]
    private ObservableCollection<LearnedWordRow> _rows = new();

    /// <summary>符合关键词的每天有几条词，新的在前。只剩次数、没有词的日子不在里面。</summary>
    [ObservableProperty]
    private IReadOnlyList<LearnedDay> _days = Array.Empty<LearnedDay>();

    /// <summary>每天学了多少次，不受筛选影响，旧的在前。</summary>
    [ObservableProperty]
    private IReadOnlyList<LearnedDay> _activity = Array.Empty<LearnedDay>();

    [ObservableProperty]
    private int _total;

    [ObservableProperty]
    private int _allTotal;

    [ObservableProperty]
    private bool _isLoading;

    /// <summary>正在删除或清空。</summary>
    [ObservableProperty]
    private bool _isBusy;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasError))]
    private string _error = "";

    public bool HasError => Error.Length > 0;

    [ObservableProperty]
    private bool _isMultiSelect;

    public LearnedFilter Filter { get; private set; } = LearnedFilter.Default;

    public bool HasMore => Rows.Count < Total;
    public int SelectedCount => _selection.Count(Total);
    public bool AllSelected => Total > 0 && SelectedCount == Total;
    public bool SelectedEverything => _selection.IsEverything(Filter);

    /// <summary>词删光了也可能还有学习记录和“不再学习”的词，仍然可以清空。</summary>
    public bool CanClear => !IsBusy && (AllTotal > 0 || Activity.Count > 0);

    /// <summary>数据、筛选、选中或忙碌状态变了，一次变化只触发一次。界面据此整体刷新。</summary>
    public event Action? Updated;

    // ---------------------------------------------------------------- 主页上的数字

    private IEnumerable<LearnedDay> ActiveDays => Activity.Where(d => d.Day > 0 && d.Count > 0);

    /// <summary>最近几天学了多少次，今天算第一天。</summary>
    public int LearnedIn(int days)
    {
        int from = LearnedDate.Number(Now.AddDays(1 - days));
        return Activity.Where(d => d.Day >= from).Sum(d => d.Count);
    }

    /// <summary>连续有学习记录的天数；今天还没有记录时从昨天算起。</summary>
    public int StreakDays
    {
        get
        {
            HashSet<int> days = ActiveDays.Select(d => d.Day).ToHashSet();
            DateTime d = Now;
            if (!days.Contains(LearnedDate.Number(d))) d = d.AddDays(-1);
            int n = 0;
            for (; days.Contains(LearnedDate.Number(d)); d = d.AddDays(-1)) n++;
            return n;
        }
    }

    public int ActiveDayCount => ActiveDays.Count();
    public int TotalEvents => ActiveDays.Sum(d => d.Count);
    public int AveragePerActiveDay =>
        ActiveDayCount == 0 ? 0 : (int)Math.Round((double)TotalEvents / ActiveDayCount, MidpointRounding.AwayFromZero);

    /// <summary>次数最多的一天，一样多时取最近的。</summary>
    public LearnedDay? PeakDay => ActiveDays.OrderByDescending(d => d.Count).ThenByDescending(d => d.Day).FirstOrDefault();

    /// <summary>这天还有词可看。核心只留最近的一批词，更早的日子只剩次数，点开也没有内容。</summary>
    public bool CanOpen(int day) => Days.Any(d => d.Day == day && d.Count > 0);

    // ---------------------------------------------------------------- 读取

    public Task LoadAsync(LearnedFilter filter)
    {
        if (!filter.SameWords(Filter)) ClearSelection();
        Filter = filter;
        return FetchAsync(Fetch.Replace, PageSize);
    }

    public Task LoadMoreAsync() =>
        !IsLoading && HasMore ? FetchAsync(Fetch.Append, PageSize) : Task.CompletedTask;

    private enum Fetch { Replace, Append, Refresh }

    private async Task FetchAsync(Fetch mode, int limit)
    {
        int mine = ++_latest;
        IsLoading = true;
        Updated?.Invoke();
        Dictionary<string, object> args = Args();
        args["offset"] = mode == Fetch.Append ? Rows.Count : 0;
        args["limit"] = limit;
        LearnedReply reply = await SendAsync("user_dict.phrases.list", args);
        if (mine != _latest) return;   // 期间又换了筛选：用新的那次

        IsLoading = false;
        LearnedPage? page = reply.Ok ? LearnedPage.Parse(reply.Json) : null;
        if (page == null)
        {
            Error = reply.Error ?? "读取失败，请稍后重试。";
        }
        else
        {
            Error = "";
            Total = page.Total;
            AllTotal = page.AllTotal;
            Days = page.Days;
            Activity = page.Activity;
            switch (mode)
            {
                case Fetch.Replace:
                    Rows = new ObservableCollection<LearnedWordRow>(page.Entries.Select(NewRow));
                    break;
                case Fetch.Append:
                    // 翻页期间又学到新词时，后面的会错开一位：已经有的不再加
                    HashSet<string> have = Rows.Select(r => r.Word.Id).ToHashSet();
                    foreach (LearnedWord w in page.Entries)
                        if (have.Add(w.Id)) Rows.Add(NewRow(w));
                    if (page.Entries.Count == 0) Total = Rows.Count;
                    break;
                default:
                    MergeRows(page.Entries);
                    break;
            }
        }
        Updated?.Invoke();
    }

    /// <summary>原地改成新列表：没变的行不动，列表控件的滚动位置就不会跳。</summary>
    private void MergeRows(IReadOnlyList<LearnedWord> next)
    {
        HashSet<string> keep = next.Select(w => w.Id).ToHashSet();
        for (int i = Rows.Count - 1; i >= 0; i--)
            if (!keep.Contains(Rows[i].Word.Id)) Rows.RemoveAt(i);
        for (int i = 0; i < next.Count; i++)
        {
            if (i < Rows.Count && Rows[i].Word.Id == next[i].Id) Rows[i].Word = next[i];
            else
            {
                for (int j = i + 1; j < Rows.Count; j++)
                {
                    if (Rows[j].Word.Id != next[i].Id) continue;
                    Rows.RemoveAt(j);
                    break;
                }
                Rows.Insert(i, NewRow(next[i]));
            }
        }
    }

    private LearnedWordRow NewRow(LearnedWord w) =>
        new(w, _now) { IsMultiSelect = IsMultiSelect, IsSelected = _selection.Contains(w.Id) };

    private Dictionary<string, object> Args()
    {
        (int from, int to) = Filter.Range.Bounds(Now);
        return new Dictionary<string, object>
        {
            ["query"] = Filter.Query,
            ["day_from"] = from,
            ["day_to"] = to,
            ["sort"] = (int)Filter.Sort,
        };
    }

    private async Task<LearnedReply> SendAsync(string action, Dictionary<string, object> args)
    {
        try
        {
            return await _service.SendAsync(action, args);
        }
        catch (Exception ex)
        {
            ErrorLog.Write(nameof(LearnedWordsViewModel), ex);
            return new LearnedReply(false, "", null);
        }
    }

    // ---------------------------------------------------------------- 多选

    public void SetMultiSelect(bool on)
    {
        if (!on) _selection.SetAll(false);
        IsMultiSelect = on;
        _lastToggled = null;
        SyncRows();
    }

    public void SelectAll(bool on)
    {
        _selection.SetAll(on);
        SyncRows();
    }

    /// <summary>点一行：切换选中。range（按住 Shift）时从上次点的那条一直选到这条。</summary>
    public void Toggle(LearnedWordRow row, bool range)
    {
        bool on = !_selection.Contains(row.Word.Id);
        IsMultiSelect = true;
        int b = Rows.IndexOf(row);
        int a = range ? Rows.ToList().FindIndex(r => r.Word.Id == _lastToggled) : -1;
        IEnumerable<string> ids = a >= 0 && b >= 0
            ? Rows.Skip(Math.Min(a, b)).Take(Math.Abs(a - b) + 1).Select(r => r.Word.Id)
            : new[] { row.Word.Id };
        _selection.Set(ids.ToList(), on);
        _lastToggled = row.Word.Id;
        SyncRows();
    }

    private void ClearSelection()
    {
        _selection.SetAll(false);
        _lastToggled = null;
        IsMultiSelect = false;
    }

    private void SyncRows()
    {
        foreach (LearnedWordRow r in Rows)
        {
            r.IsMultiSelect = IsMultiSelect;
            r.IsSelected = _selection.Contains(r.Word.Id);
        }
        Updated?.Invoke();
    }

    // ---------------------------------------------------------------- 删除

    public Task RemoveAsync(LearnedWordRow row) => ChangeAsync("user_dict.phrases.remove", new[] { row.Word.Id });

    public Task RemoveSelectedAsync()
    {
        if (SelectedCount == 0) return Task.CompletedTask;
        // 全选时把不删的传过去，由核心删掉其余符合筛选条件的，没加载出来的也包括在内
        return _selection.All
            ? ChangeAsync("user_dict.phrases.remove_matching", new[] { string.Join('\n', _selection.Marked) })
            : ChangeAsync("user_dict.phrases.remove", Batches(_selection.Marked));
    }

    public Task ClearAsync() => ChangeAsync("user_dict.phrases.clear", new[] { "" });

    internal static List<string> Batches(IEnumerable<string> ids)
    {
        var batches = new List<string>();
        var sb = new System.Text.StringBuilder();
        foreach (string id in ids)
        {
            if (sb.Length > 0 && sb.Length + id.Length >= MaxItemsChars)
            {
                batches.Add(sb.ToString());
                sb.Clear();
            }
            if (sb.Length > 0) sb.Append('\n');
            sb.Append(id);
        }
        if (sb.Length > 0) batches.Add(sb.ToString());
        return batches;
    }

    /// <summary>改完留在原来的位置：已经加载出来多少，就重新读多少。</summary>
    private async Task ChangeAsync(string action, IReadOnlyList<string> batches)
    {
        if (IsBusy) return;
        IsBusy = true;
        Updated?.Invoke();
        LearnedReply reply = new(true, "", null);
        foreach (string items in batches)
        {
            Dictionary<string, object> args = Args();
            args["items"] = items;
            reply = await SendAsync(action, args);
            if (!reply.Ok) break;
        }
        IsBusy = false;
        if (reply.Ok) ClearSelection();
        await FetchAsync(Fetch.Refresh, Math.Clamp(Rows.Count, PageSize, MaxPage));
        SyncRows();
        if (!reply.Ok)
        {
            Error = reply.Error ?? "没有删除成功，请稍后重试。";
            Updated?.Invoke();
        }
    }
}
