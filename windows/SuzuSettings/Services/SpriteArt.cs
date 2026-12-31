using System.Runtime.InteropServices;
using System.Text.Json.Nodes;

namespace SuzuSettings.Services;

/// <summary>图片不能用作贴图，原因给用户看。</summary>
public sealed class SpriteFailure(string message) : Exception(message);

/// <summary>图片或动图换成场景里的贴图：一格一个字，最多 48 种颜色、16 帧、128×64 格。与 Mac 的 SpriteArt.swift 相同。</summary>
public sealed class SpriteArt
{
    public const int MaxWidth = 128, MaxHeight = 64, MaxFrames = 16, MaxColors = 48, MaxTotal = 64;
    private const string Letters = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";

    private readonly List<(char Letter, string Hex)> _palette;

    /// <summary>每帧一行一个字符串，空的格子是点。</summary>
    public IReadOnlyList<string[]> Frames { get; }

    /// <summary>每秒几帧，静止的图为 0。</summary>
    public double Fps { get; }

    public IReadOnlyList<string> Colors => _palette.Select(p => p.Hex).ToList();

    private SpriteArt(List<(char, string)> palette, IReadOnlyList<string[]> frames, double fps) => (_palette, Frames, Fps) = (palette, frames, fps);

    // ---------------------------------------------------------------- 读图片

    [StructLayout(LayoutKind.Sequential)]
    private struct Pixels
    {
        public uint StructSize;
        public int Width, Height, Frames, Animated;
        public double Seconds;
        public IntPtr Rgba;
    }

    [DllImport("SuzuControl.dll", CallingConvention = CallingConvention.Cdecl)]
    private static extern int suzu_win_control_read_sprite([MarshalAs(UnmanagedType.LPUTF8Str)] string path, int maxWidth, int maxHeight, int maxFrames, ref Pixels result);
    [DllImport("SuzuControl.dll", CallingConvention = CallingConvention.Cdecl)]
    private static extern void suzu_win_control_free_bytes(IntPtr bytes);

    /// <summary>太大时缩小，帧太多时隔几帧取一帧，整段的长短不变。</summary>
    public static SpriteArt Read(string path)
    {
        var raw = new Pixels { StructSize = (uint)Marshal.SizeOf<Pixels>() };
        if (suzu_win_control_read_sprite(path, MaxWidth, MaxHeight, MaxFrames, ref raw) != 0) throw new SpriteFailure("无法读取图片。");
        try
        {
            var bytes = new byte[raw.Width * raw.Height * 4 * raw.Frames];
            Marshal.Copy(raw.Rgba, bytes, 0, bytes.Length);
            return From(bytes, raw.Width, raw.Height, raw.Frames, raw.Animated != 0 ? Math.Clamp(raw.Frames / Math.Max(raw.Seconds, 0.1), 0.5, 30) : 0);
        }
        finally
        {
            suzu_win_control_free_bytes(raw.Rgba);
        }
    }

    /// <summary>rgba 不预乘，各帧接在一起。半透明以下的算空。</summary>
    public static SpriteArt From(byte[] rgba, int width, int height, int frames, double fps)
    {
        int each = width * height;
        int? Cell(int i) => rgba[i * 4 + 3] < 128 ? null : rgba[i * 4] << 16 | rgba[i * 4 + 1] << 8 | rgba[i * 4 + 2];
        int?[] cells = Enumerable.Range(0, each * frames).Select(Cell).ToArray();
        List<int> colors = Pick(cells.OfType<int>());
        if (colors.Count == 0) throw new SpriteFailure("图片是全透明的。");
        var nearest = new Dictionary<int, char>();
        char Letter(int c)
        {
            if (!nearest.TryGetValue(c, out char l)) nearest[c] = l = Letters[Enumerable.Range(0, colors.Count).MinBy(i => Distance(colors[i], c))];
            return l;
        }
        return new(colors.Select((c, i) => (Letters[i], $"#{c:X6}")).ToList(),
            Enumerable.Range(0, frames).Select(f => Enumerable.Range(0, height)
                .Select(y => string.Concat(Enumerable.Range(0, width).Select(x => cells[f * each + y * width + x] is { } c ? Letter(c) : '.'))).ToArray()).ToList(), fps);
    }

    private static int Distance(int a, int b)
    {
        int r = (a >> 16) - (b >> 16), g = (a >> 8 & 255) - (b >> 8 & 255), l = (a & 255) - (b & 255);
        return 2 * r * r + 4 * g * g + 3 * l * l;
    }

    /// <summary>颜色够少时原样保留，太多时反复把差别最大的一组对半分开，取每组的平均。</summary>
    private static List<int> Pick(IEnumerable<int> all)
    {
        List<(int Color, int Count)> own = all.GroupBy(c => c).Select(g => (g.Key, g.Count())).OrderByDescending(g => g.Item2).ThenBy(g => g.Key).ToList();
        if (own.Count <= MaxColors) return own.Select(c => c.Color).ToList();
        static int Channel(int c, int shift) => c >> shift & 255;
        static (int By, int Shift) Spread(List<(int Color, int Count)> g) =>
            new[] { 16, 8, 0 }.Select(s => (g.Max(c => Channel(c.Color, s)) - g.Min(c => Channel(c.Color, s)), s)).MaxBy(s => s.Item1);
        var groups = new List<List<(int Color, int Count)>> { own };
        while (groups.Count < MaxColors)
        {
            int widest = Enumerable.Range(0, groups.Count).MaxBy(i => Spread(groups[i]).By);
            var (by, shift) = Spread(groups[widest]);
            if (by == 0) break;
            List<(int Color, int Count)> sorted = groups[widest].OrderBy(c => Channel(c.Color, shift)).ToList();
            groups[widest] = sorted.Take(sorted.Count / 2).ToList();
            groups.Add(sorted.Skip(sorted.Count / 2).ToList());
        }
        return groups.Select(g =>
        {
            long n = g.Sum(c => (long)c.Count);
            int Mean(int s) => (int)(g.Sum(c => (long)Channel(c.Color, s) * c.Count) / n);
            return Mean(16) << 16 | Mean(8) << 8 | Mean(0);
        }).ToList();
    }

    // ---------------------------------------------------------------- 写进场景

    private JsonObject PaletteNode() => new(_palette.Select(p => new KeyValuePair<string, JsonNode?>(p.Letter.ToString(), p.Hex)));
    private static JsonArray Rows(string[] frame) => new(frame.Select(r => (JsonNode)r).ToArray());
    private JsonArray FramesNode() => new(Frames.Select(f => (JsonNode)Rows(f)).ToArray());
    private static JsonArray Range(int from, int to) => new(Enumerable.Range(from, to - from).Select(i => (JsonNode)(double)i).ToArray());

    /// <summary>整个换掉一个贴图的画面。</summary>
    public void Replace(SceneDocument scene, ScenePartId part)
    {
        bool many = Frames.Count > 1;
        scene.SetProp(part, new[] { "palette" }, PaletteNode());
        scene.SetProp(part, new[] { many ? "rows" : "frames" }, null);
        scene.SetProp(part, new[] { many ? "frames" : "rows" }, many ? FramesNode() : Rows(Frames[0]));
        scene.SetProp(part, new[] { "fps" }, many ? Fps : null);
    }

    /// <summary>接在已有的帧后面，给第 state 个状态用。没有这个状态时返回 false。</summary>
    public bool Give(SceneDocument scene, ScenePartId part, int state)
    {
        if (scene.Prop(part, "states")?.DeepClone() is not JsonArray list || state < 0 || state >= list.Count || scene.Prop(part, "palette") is not JsonObject colors) return false;
        List<string[]> own = OwnFrames(scene, part);
        SpriteArt all = JoinedTo(own, colors);
        // 没写用哪几帧的原来是全部，先写明，免得把新的也算进去
        foreach (JsonObject s in list.OfType<JsonObject>()) s["frames"] ??= Range(0, own.Count);
        var given = (JsonObject)list[state]!;
        given["frames"] = Range(own.Count, all.Frames.Count);
        if (all.Fps > 0) given["fps"] = all.Fps;
        else given.Remove("fps");
        scene.SetProp(part, new[] { "states" }, null);
        scene.SetProp(part, new[] { "palette" }, all.PaletteNode());
        scene.SetProp(part, new[] { "rows" }, null);
        scene.SetProp(part, new[] { "frames" }, all.FramesNode());
        scene.SetProp(part, new[] { "states" }, list);
        return true;
    }

    private static List<string[]> OwnFrames(SceneDocument scene, ScenePartId part)
    {
        static string[] Lines(JsonNode? f) => (f as JsonArray)?.Select(r => SceneDocument.TextOf(r) ?? "").ToArray() ?? Array.Empty<string>();
        if (scene.Prop(part, "frames") is JsonArray frames) return frames.Select(Lines).ToList();
        return scene.Prop(part, "rows") is { } rows ? new() { Lines(rows) } : new();
    }

    /// <summary>颜色并成一套，大小不同时四周补空，原来的画面不挪位置。</summary>
    private SpriteArt JoinedTo(List<string[]> own, JsonObject colors)
    {
        if (own.Count + Frames.Count > MaxTotal) throw new SpriteFailure($"一个贴图最多 {MaxTotal} 帧。");
        List<(char Letter, string Hex)> merged = colors.Where(c => c.Key.Length == 1).Select(c => (c.Key[0], SceneDocument.TextOf(c.Value) ?? "")).ToList();
        var free = new Queue<char>(Letters.Where(l => merged.All(m => m.Letter != l)));
        var letters = new Dictionary<char, char>();
        foreach (var (letter, hex) in _palette)
        {
            int same = merged.FindIndex(m => m.Hex.Equals(hex, StringComparison.OrdinalIgnoreCase));
            if (same < 0)
            {
                if (merged.Count >= MaxColors || free.Count == 0) throw new SpriteFailure($"合并后的颜色数超过上限（{MaxColors} 种）。");
                same = merged.Count;
                merged.Add((free.Dequeue(), hex));
            }
            letters[letter] = merged[same].Letter;
        }
        List<string[]> added = Frames.Select(f => f.Select(r => string.Concat(r.Select(c => letters.GetValueOrDefault(c, '.')))).ToArray()).ToList();
        static (int W, int H) Size(List<string[]> all) => (all.SelectMany(f => f).Select(r => r.Length).DefaultIfEmpty().Max(), all.Select(f => f.Length).DefaultIfEmpty().Max());
        var (ow, oh) = Size(own);
        var (nw, nh) = Size(added);
        // 两边各补一样多，原来的中心才不动
        int w = ow + (Math.Max(0, nw - ow) + 1) / 2 * 2, h = oh + (Math.Max(0, nh - oh) + 1) / 2 * 2;
        if (w > MaxWidth || h > MaxHeight) throw new SpriteFailure("图片尺寸过大，无法与现有帧合并。");
        string[] Pad(string[] f)
        {
            int left = (w - f.Select(r => r.Length).DefaultIfEmpty().Max()) / 2, top = (h - f.Length) / 2;
            return Enumerable.Range(0, h).Select(y => (new string('.', left) + (y >= top && y < top + f.Length ? f[y - top] : "")).PadRight(w, '.')).ToArray();
        }
        return new(merged, own.Concat(added).Select(Pad).ToList(), Fps);
    }
}
