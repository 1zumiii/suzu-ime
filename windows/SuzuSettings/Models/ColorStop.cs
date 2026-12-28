namespace SuzuSettings.Models;

/// <summary>渐变上的一个色标：位置 0 到 1，颜色 #RRGGBB。</summary>
public readonly record struct ColorStop(double At, string Hex);

/// <summary>渐变条带上的操作。色标由小到大排，1 到 4 个，每次返回新的一组。</summary>
public static class ColorRamp
{
    public const int Most = 4;
    private const double Gap = 0.01;

    /// <summary>颜色去掉透明度；个数不对或有认不出的颜色时为 null。</summary>
    public static IReadOnlyList<ColorStop>? Clean(IReadOnlyList<ColorStop> stops)
    {
        List<ColorStop> next = stops.Where(s => AppearanceHex.Normalize(s.Hex) is { Length: >= 7 }).Select(s => s with { Hex = AppearanceHex.Normalize(s.Hex)![..7] }).ToList();
        return next.Count == stops.Count && next.Count is > 0 and <= Most ? next : null;
    }

    /// <summary>外观文件里的写法：#FF0000@0,#0000FF@1。</summary>
    public static string Write(IReadOnlyList<ColorStop> stops) => string.Join(",", stops.Select(s => FormattableString.Invariant($"{s.Hex}@{Math.Round(s.At, 3)}")));

    /// <summary>读外观文件里的色标（已整理过），没有时为空。</summary>
    public static IReadOnlyList<ColorStop> Read(string text) => text.Split(',', StringSplitOptions.RemoveEmptyEntries)
        .Select(s => new ColorStop(double.Parse(s[8..], System.Globalization.CultureInfo.InvariantCulture), s[..7])).ToList();

    /// <summary>这个位置现在的颜色。</summary>
    public static string ColorAt(IReadOnlyList<ColorStop> stops, double at)
    {
        int next = 0;
        while (next < stops.Count && stops[next].At <= at) next++;
        if (next == 0) return stops[0].Hex;
        if (next == stops.Count) return stops[^1].Hex;
        ColorStop a = stops[next - 1], b = stops[next];
        double t = (at - a.At) / (b.At - a.At);
        AppearanceHex.TryParse(a.Hex, out uint x);
        AppearanceHex.TryParse(b.Hex, out uint y);
        uint Mix(int shift) => (uint)Math.Round(((x >> shift) & 255) * (1 - t) + ((y >> shift) & 255) * t) << shift;
        return $"#{Mix(16) | Mix(8) | Mix(0):X6}";
    }

    /// <summary>加一个，颜色取条带上那里现在的颜色，加完样子不变。满了时返回原来的。</summary>
    public static (IReadOnlyList<ColorStop> Stops, int Index) Add(IReadOnlyList<ColorStop> stops, double at)
    {
        if (stops.Count >= Most) return (stops, -1);
        at = Math.Round(Math.Clamp(at, 0, 1), 2);
        int index = stops.Count(s => s.At <= at);
        List<ColorStop> next = stops.ToList();
        next.Insert(index, new(at, ColorAt(stops, at)));
        return (next, index);
    }

    /// <summary>加在最宽的一段中间；只有一个颜色时加在另一头。</summary>
    public static (IReadOnlyList<ColorStop> Stops, int Index) Add(IReadOnlyList<ColorStop> stops)
    {
        if (stops.Count == 1) return Add(stops, stops[0].At < 0.5 ? 1 : 0);
        int widest = Enumerable.Range(0, stops.Count - 1).MaxBy(i => stops[i + 1].At - stops[i].At);
        return Add(stops, (stops[widest].At + stops[widest + 1].At) / 2);
    }

    /// <summary>哪个都能删，至少留一个。</summary>
    public static IReadOnlyList<ColorStop> Remove(IReadOnlyList<ColorStop> stops, int index) =>
        stops.Count < 2 ? stops : stops.Where((_, i) => i != index).ToList();

    /// <summary>挪动，不越过左右两边的。</summary>
    public static IReadOnlyList<ColorStop> Move(IReadOnlyList<ColorStop> stops, int index, double at)
    {
        double low = index > 0 ? stops[index - 1].At + Gap : 0, high = index < stops.Count - 1 ? stops[index + 1].At - Gap : 1;
        List<ColorStop> next = stops.ToList();
        if (low <= high) next[index] = next[index] with { At = Math.Round(Math.Clamp(at, low, high), 2) };
        return next;
    }

    public static IReadOnlyList<ColorStop> Paint(IReadOnlyList<ColorStop> stops, int index, string hex)
    {
        List<ColorStop> next = stops.ToList();
        next[index] = next[index] with { Hex = hex };
        return next;
    }
}
