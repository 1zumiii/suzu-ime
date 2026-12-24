using System.Text.Json;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

public sealed class LearnedWordsTests
{
    private static readonly DateTime Now = new(2026, 12, 24, 20, 0, 0);

    /// <summary>按核心的规则在内存里列出、删除词汇。</summary>
    private sealed class FakeWords : ILearnedWordsService
    {
        public List<LearnedWord> Words { get; set; } = new();
        public List<LearnedDay> Activity { get; set; } = new();
        public List<(string Action, Dictionary<string, object> Args)> Calls { get; } = new();
        public Func<string, LearnedReply?> Fail { get; set; } = _ => null;

        public Task<LearnedReply> SendAsync(string action, IReadOnlyDictionary<string, object> args)
        {
            Calls.Add((action, new Dictionary<string, object>(args)));
            if (Fail(action) is { } failed) return Task.FromResult(failed);
            int from = (int)args["day_from"], to = (int)args["day_to"];
            var query = Words.Where(w => (w.Text + w.Pinyin).Contains((string)args["query"])).ToList();
            var matched = query.Where(w => w.Day >= from && (to <= 0 || w.Day <= to)).ToList();
            HashSet<string> items = args.TryGetValue("items", out object? raw) ? ((string)raw).Split('\n').ToHashSet() : new();
            switch (action)
            {
                case "user_dict.phrases.remove":
                    Words.RemoveAll(w => items.Contains(w.Id));
                    return Ok("{}");
                case "user_dict.phrases.remove_matching":
                    Words.RemoveAll(w => matched.Contains(w) && !items.Contains(w.Id));
                    return Ok("{}");
                case "user_dict.phrases.clear":
                    Words.Clear();
                    Activity = new();
                    return Ok("{}");
            }
            static object Row(LearnedWord w) => new { code = w.Code, pinyin = w.Pinyin, text = w.Text, count = w.Count, day = w.Day };
            static object Day(LearnedDay d) => new { day = d.Day, count = d.Count };
            return Ok(JsonSerializer.Serialize(new
            {
                entries = matched.Skip((int)args["offset"]).Take((int)args["limit"]).Select(Row),
                days = query.GroupBy(w => w.Day).OrderByDescending(g => g.Key).Select(g => Day(new LearnedDay(g.Key, g.Count()))),
                activity = Activity.Select(Day),
                total = matched.Count,
                all_total = Words.Count,
            }));
        }

        private static Task<LearnedReply> Ok(string json) => Task.FromResult(new LearnedReply(true, json, null));
    }

    private static LearnedWord Word(int i, int day = 20261224) => new($"ci {i}", $"ci {i}", $"词{i}", 1, day);

    private static (FakeWords, LearnedWordsViewModel) Create(int count)
    {
        var svc = new FakeWords { Words = Enumerable.Range(0, count).Select(i => Word(i)).ToList() };
        return (svc, new LearnedWordsViewModel(svc, () => Now));
    }

    [Fact]
    public void Layout_MatchesMac()
    {
        // 与 Mac SelfCheck 的 checkLearnedWords 同一组用例
        var activity = new[] { new LearnedDay(20261224, 5), new LearnedDay(20261130, 1) };
        var bars = LearnedActivityLayout.RecentBars(activity, Now);
        Assert.Equal(30, bars.Count);
        Assert.Equal(20261125, bars[0].Day);
        Assert.Equal(new LearnedActivityLayout.Bar(20261224, 5, true), bars[^1]);
        Assert.Equal(1, bars.Single(b => b.Day == 20261130).Count);

        var (cells, weeks, _) = LearnedActivityLayout.WeekGrid(activity, 16, Now);
        Assert.Equal(16, weeks);
        Assert.Equal(112, cells.Count);
        Assert.Contains(new LearnedActivityLayout.WeekCell(20261224, 15, 3, 5, false), cells);
        Assert.Contains(new LearnedActivityLayout.WeekCell(20261130, 12, 0, 1, false), cells);
        Assert.True(cells[^1].Future);
        Assert.Contains(new LearnedActivityLayout.WeekCell(20270101, 14, 4, 0, false),
            LearnedActivityLayout.WeekGrid(activity, 16, new DateTime(2027, 1, 5)).Cells);

        Assert.Equal(new[] { 0, 1, 4 }, new[]
        {
            LearnedActivityLayout.Tier(0, 5), LearnedActivityLayout.Tier(1, 100), LearnedActivityLayout.Tier(5, 5),
        });
    }

    [Fact]
    public void Range_BoundsAndTitles()
    {
        Assert.Equal((0, 0), LearnedRange.Any.Bounds(Now));
        Assert.Equal((20261218, 0), new LearnedRange.Recent(7).Bounds(Now));
        Assert.Equal((20261201, 20261201), new LearnedRange.OneDay(20261201).Bounds(Now));
        Assert.Equal((0, 1), new LearnedRange.OneDay(0).Bounds(Now));
        Assert.Equal(new[] { "日期未知", "今天", "昨天", "12月1日", "2025年1月2日" },
            new[] { 0, 20261224, 20261223, 20261201, 20250102 }.Select(d => LearnedDate.Title(d, Now)));
    }

    [Fact]
    public async Task Overview_CountsAndOnlyOpensDaysWithWords()
    {
        var (svc, vm) = Create(1);
        // 23 日只剩次数，没有词
        svc.Activity = new() { new(20261201, 9), new(20261222, 2), new(20261223, 9), new(20261224, 4) };
        await vm.LoadAsync(LearnedFilter.Default);
        Assert.Equal((4, 15), (vm.LearnedIn(1), vm.LearnedIn(7)));
        Assert.Equal((3, 4, 6), (vm.StreakDays, vm.ActiveDayCount, vm.AveragePerActiveDay));
        Assert.Equal(20261223, vm.PeakDay!.Day);
        Assert.True(vm.CanOpen(20261224));
        Assert.False(vm.CanOpen(20261223));
    }

    [Fact]
    public async Task Paging_ThenRemove_KeepsRowsInPlace()
    {
        var (svc, vm) = Create(250);
        await vm.LoadAsync(LearnedFilter.Default);
        await vm.LoadMoreAsync();
        Assert.Equal(200, vm.Rows.Count);
        Assert.True(vm.HasMore);

        var list = vm.Rows;
        LearnedWordRow kept = vm.Rows[150];
        await vm.RemoveAsync(vm.Rows[3]);
        Assert.Same(list, vm.Rows);
        Assert.Same(kept, vm.Rows[149]);
        Assert.Equal(200, vm.Rows.Count);
        Assert.Equal(249, vm.AllTotal);
        Assert.Equal("ci 3\t词3", svc.Calls.Single(c => c.Action == "user_dict.phrases.remove").Args["items"]);
    }

    [Fact]
    public async Task SelectAll_CoversUnloadedAndKeepsUnchecked()
    {
        var (svc, vm) = Create(250);
        svc.Words.Add(Word(999, 20261201));
        await vm.LoadAsync(LearnedFilter.Default with { Range = new LearnedRange.Recent(7) });
        vm.SetMultiSelect(true);
        vm.SelectAll(true);
        Assert.True(vm.AllSelected);
        vm.Toggle(vm.Rows[1], range: false);
        Assert.Equal(249, vm.SelectedCount);
        Assert.False(vm.Rows[1].IsSelected);

        await vm.RemoveSelectedAsync();
        Assert.Equal(new[] { "词1", "词999" }, svc.Words.Select(w => w.Text));   // 筛选范围外的不受影响
        Assert.False(vm.IsMultiSelect);
        Assert.Equal(0, vm.SelectedCount);
    }

    [Fact]
    public async Task SelectAll_WithoutFilterMeansClear()
    {
        var (_, vm) = Create(3);
        await vm.LoadAsync(LearnedFilter.Default);
        vm.SelectAll(true);
        Assert.True(vm.SelectedEverything);
        vm.Toggle(vm.Rows[0], range: false);
        Assert.False(vm.SelectedEverything);
        await vm.LoadAsync(LearnedFilter.Default with { Query = "词" });
        vm.SelectAll(true);
        Assert.False(vm.SelectedEverything);
    }

    [Fact]
    public async Task ShiftRange_AndFilterChangeClearsSelection()
    {
        var (_, vm) = Create(20);
        await vm.LoadAsync(LearnedFilter.Default);
        vm.Toggle(vm.Rows[8], range: false);
        vm.Toggle(vm.Rows[5], range: true);
        Assert.Equal(4, vm.SelectedCount);

        await vm.LoadAsync(vm.Filter with { Sort = LearnedSort.Count });   // 换排序，选中的还在
        Assert.Equal(4, vm.SelectedCount);
        Assert.True(vm.Rows[6].IsSelected);
        await vm.LoadAsync(vm.Filter with { Query = "词1" });
        Assert.Equal(0, vm.SelectedCount);
        Assert.False(vm.IsMultiSelect);
    }

    [Fact]
    public async Task Failure_ShowsReasonAndKeepsSelection()
    {
        var (svc, vm) = Create(5);
        await vm.LoadAsync(LearnedFilter.Default);
        vm.Toggle(vm.Rows[0], range: false);
        svc.Fail = a => a == "user_dict.phrases.remove" ? new LearnedReply(false, "", "当前会话为只读实例") : null;
        await vm.RemoveSelectedAsync();
        Assert.Equal("当前会话为只读实例", vm.Error);
        Assert.Equal(1, vm.SelectedCount);
        Assert.Equal(5, vm.Rows.Count);

        svc.Fail = _ => new LearnedReply(false, "", null);
        await vm.LoadAsync(LearnedFilter.Default);
        Assert.Equal("读取失败，请稍后重试。", vm.Error);
    }

    [Fact]
    public void Batches_StayUnderRequestLimit()
    {
        List<string> ids = Enumerable.Range(0, 16000).Select(i => $"zhe shi yi ge hen chang de ci {i}\t这是一个很长的词{i}").ToList();
        List<string> batches = LearnedWordsViewModel.Batches(ids);
        Assert.True(batches.Count > 1);
        Assert.All(batches, b => Assert.True(b.Length <= LearnedWordsViewModel.MaxItemsChars));
        Assert.Equal(ids, batches.SelectMany(b => b.Split('\n')));
    }

    [Fact]
    public async Task Switch_IsOnlyOnPersonalWordsPage()
    {
        static SettingFieldMeta Bool(string path) =>
            new("个人习惯", path, "bool", 0, 0, 0, path, "", true);
        var service = new FakeSettingsService
        {
            Settings = (new() { Bool(PersonalWordsViewModel.SwitchPath), Bool("suzu_personal/recent") }, new()),
        };
        var shell = new ShellViewModel(service);
        var features = new DynamicSettingsViewModel(service, shell, shell, shell, safeOnly: true, excludePath: PersonalWordsViewModel.SwitchPath);
        var only = new DynamicSettingsViewModel(service, shell, shell, shell, safeOnly: true, onlyPath: PersonalWordsViewModel.SwitchPath);
        await features.ActivateAsync(CancellationToken.None);
        await only.ActivateAsync(CancellationToken.None);
        Assert.Equal("suzu_personal/recent", Assert.Single(features.Fields).Path);
        Assert.Equal(PersonalWordsViewModel.SwitchPath, Assert.Single(only.Fields).Path);
    }
}
