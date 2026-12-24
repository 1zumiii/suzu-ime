using System.Text.Json;

namespace SuzuSettings.Models;

/// <summary>自动学到的一条词汇。<see cref="Id"/> 也是删除时传给核心的一行。</summary>
public sealed record LearnedWord(string Code, string Pinyin, string Text, int Count, int Day)
{
    public string Id => $"{Code}\t{Text}";
}

/// <summary>某一天的数量：学了多少次，或有几条词。</summary>
public sealed record LearnedDay(int Day, int Count);

/// <summary>日期写成 20261224 这样的整数，0 为不知道。</summary>
public static class LearnedDate
{
    public static int Number(DateTime d) => d.Year * 10000 + d.Month * 100 + d.Day;

    public static DateTime Date(int day) => new(day / 10000, day / 100 % 100, day % 100);

    public static string Title(int day, DateTime now)
    {
        if (day == 0) return "日期未知";
        if (day == Number(now)) return "今天";
        if (day == Number(now.AddDays(-1))) return "昨天";
        string monthDay = $"{day / 100 % 100}月{day % 100}日";
        return day / 10000 == now.Year ? monthDay : $"{day / 10000}年{monthDay}";
    }
}

/// <summary>日期范围：全部、最近几天，或某一天。</summary>
public abstract record LearnedRange
{
    public sealed record All : LearnedRange;
    public sealed record Recent(int Days) : LearnedRange;
    public sealed record OneDay(int Day) : LearnedRange;

    public static readonly LearnedRange Any = new All();

    /// <summary>传给核心的起止日期，含两端，0 为不限。今天算第一天；日期未知的词核心当作第 0 天。</summary>
    public (int From, int To) Bounds(DateTime now) => this switch
    {
        Recent r => (LearnedDate.Number(now.AddDays(1 - r.Days)), 0),
        OneDay { Day: 0 } => (0, 1),
        OneDay d => (d.Day, d.Day),
        _ => (0, 0),
    };

    public string Title(DateTime now) => this switch
    {
        Recent r => $"最近 {r.Days} 天",
        OneDay d => LearnedDate.Title(d.Day, now),
        _ => "全部日期",
    };
}

public enum LearnedSort
{
    Recent = 0,
    Count = 1,
}

public sealed record LearnedFilter(string Query, LearnedRange Range, LearnedSort Sort)
{
    public static readonly LearnedFilter Default = new("", LearnedRange.Any, LearnedSort.Recent);

    /// <summary>换了排序，选中的还在；换了范围或关键词就不算数了。</summary>
    public bool SameWords(LearnedFilter other) => Query == other.Query && Range == other.Range;
}

/// <summary>选中的词。全选时只记不要的，没有加载出来的也算在内。</summary>
public sealed class LearnedSelection
{
    private readonly HashSet<string> _marked = new(StringComparer.Ordinal);

    public bool All { get; private set; }

    /// <summary><see cref="All"/> 时是没选的，否则是选了的。</summary>
    public IReadOnlyCollection<string> Marked => _marked;

    public bool Contains(string id) => _marked.Contains(id) != All;

    public int Count(int total) => All ? Math.Max(0, total - _marked.Count) : _marked.Count;

    /// <summary>没加筛选又一条不留，就是要清空重来。不能当成逐条删除：删过的词以后不再学习。</summary>
    public bool IsEverything(LearnedFilter filter) => All && _marked.Count == 0 && filter.SameWords(LearnedFilter.Default);

    public void Set(IEnumerable<string> ids, bool on)
    {
        if (on != All) _marked.UnionWith(ids);
        else _marked.ExceptWith(ids);
    }

    public void SetAll(bool on)
    {
        All = on;
        _marked.Clear();
    }
}

/// <summary>核心返回的一页词汇。</summary>
public sealed record LearnedPage(
    IReadOnlyList<LearnedWord> Entries,
    IReadOnlyList<LearnedDay> Days,
    IReadOnlyList<LearnedDay> Activity,
    int Total,
    int AllTotal)
{
    public static LearnedPage? Parse(string json)
    {
        try
        {
            using JsonDocument doc = JsonDocument.Parse(json);
            JsonElement root = doc.RootElement;
            static List<LearnedDay> Days(JsonElement list) => list.EnumerateArray()
                .Select(d => new LearnedDay(d.GetProperty("day").GetInt32(), d.GetProperty("count").GetInt32())).ToList();
            return new LearnedPage(
                root.GetProperty("entries").EnumerateArray().Select(e => new LearnedWord(
                    e.GetProperty("code").GetString() ?? "",
                    e.GetProperty("pinyin").GetString() ?? "",
                    e.GetProperty("text").GetString() ?? "",
                    e.GetProperty("count").GetInt32(),
                    e.GetProperty("day").GetInt32())).ToList(),
                Days(root.GetProperty("days")),
                Days(root.GetProperty("activity")),
                root.GetProperty("total").GetInt32(),
                root.GetProperty("all_total").GetInt32());
        }
        catch (Exception ex) when (ex is JsonException or KeyNotFoundException or InvalidOperationException or FormatException)
        {
            return null;
        }
    }
}

/// <summary>活跃度图表的排布：近 30 天柱状图，和一周一列的热力图。规则与 Mac 的 LearnedActivityLayout 相同。</summary>
public static class LearnedActivityLayout
{
    public sealed record Bar(int Day, int Count, bool IsToday);

    /// <param name="Column">第几周，从左到右。</param>
    /// <param name="Row">0 是周一，6 是周日。</param>
    public sealed record WeekCell(int Day, int Column, int Row, int Count, bool Future);

    public sealed record MonthTick(int Column, int Month);

    private static Dictionary<int, int> Counts(IEnumerable<LearnedDay> activity) =>
        activity.GroupBy(d => d.Day).ToDictionary(g => g.Key, g => g.Sum(d => d.Count));

    /// <summary>最近几天（含今天），旧的在前。</summary>
    public static List<Bar> RecentBars(IEnumerable<LearnedDay> activity, DateTime today, int days = 30)
    {
        Dictionary<int, int> counts = Counts(activity);
        return Enumerable.Range(0, days).Select(i =>
        {
            int day = LearnedDate.Number(today.AddDays(i - days + 1));
            return new Bar(day, counts.GetValueOrDefault(day), i == days - 1);
        }).ToList();
    }

    public static (List<WeekCell> Cells, int Weeks, List<MonthTick> Ticks) WeekGrid(
        IEnumerable<LearnedDay> activity, int weeks, DateTime today)
    {
        Dictionary<int, int> counts = Counts(activity);
        weeks = Math.Clamp(weeks, 12, 52);
        DateTime start = today.Date.AddDays(-((int)today.DayOfWeek + 6) % 7 - (weeks - 1) * 7);
        var cells = new List<WeekCell>(weeks * 7);
        var ticks = new List<MonthTick>();
        int lastMonth = -1;
        for (int col = 0; col < weeks; col++)
        {
            DateTime monday = start.AddDays(col * 7);
            // 相邻的月份标签至少隔三列，免得挤在一起
            if (monday.Month != lastMonth && (ticks.Count == 0 || col - ticks[^1].Column >= 3))
            {
                ticks.Add(new MonthTick(col, monday.Month));
                lastMonth = monday.Month;
            }
            for (int row = 0; row < 7; row++)
            {
                DateTime d = monday.AddDays(row);
                int day = LearnedDate.Number(d);
                cells.Add(new WeekCell(day, col, row, counts.GetValueOrDefault(day), d > today.Date));
            }
        }
        return (cells, weeks, ticks);
    }

    /// <summary>四档颜色，按平方根压缩，避免活跃的日子全是同一亮度。0 是没有记录。</summary>
    public static int Tier(int count, int max)
    {
        if (count <= 0 || max <= 0) return 0;
        if (max == 1) return 4;
        return Math.Sqrt((double)Math.Min(count, max) / max) switch
        {
            < 0.35 => 1,
            < 0.62 => 2,
            < 0.84 => 3,
            _ => 4,
        };
    }

    public static double TierOpacity(int tier) => tier switch { 1 => 0.24, 2 => 0.48, 3 => 0.74, 4 => 1, _ => 0 };
}
