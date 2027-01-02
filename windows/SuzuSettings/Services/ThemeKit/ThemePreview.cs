using System.Diagnostics;
using System.Text.Json;
using SuzuSettings.Models;

namespace SuzuSettings.Services.ThemeKit;

/// <summary>把工作间里的主题画成图，与 Mac 的 ThemePreview.swift 对应。</summary>
public sealed class ThemePreview
{
    public static readonly string[] Views = { "sheet", "still", "switch", "idle", "states", "detail", "event" };
    internal static readonly Dictionary<string, (int Code, string Title)> Events = new()
    {
        ["appear"] = (0, "弹出"), ["select"] = (1, "换选"), ["page"] = (2, "翻页"), ["type"] = (3, "打字")
    };
    public static readonly string[] Words = { "方寸", "绘境", "长一点的候选", "字" };
    /// <summary>动图里用的候选。和画廊封面图统一。</summary>
    public static readonly string[] ShowWords = { "方寸", "绘境", "灯光", "材质", "动画" };
    public static readonly (byte, byte, byte) Dark = (23, 26, 33), Light = (245, 245, 247);

    /// <summary>主题已经动了一会儿的时刻。</summary>
    private const double Begin = 8;

    private readonly ThemeDraft _draft;
    private readonly AppearanceSettings _look;

    /// <summary>量对比度用：玻璃不折弯文字，画出来的字才和笔画的位置对得上。没有折弯时就是原来的场景。</summary>
    private readonly SceneDocument _straight;
    private readonly bool _bends;

    /// <summary>有随换选转动的模型。</summary>
    private readonly bool _turns;

    /// <summary>有状态机的部件和各状态的名字。</summary>
    private readonly IReadOnlyList<(ScenePartId Part, string Name, IReadOnlyList<string> States)> _machines;

    public ThemePreview(ThemeDraft draft)
    {
        _draft = draft;
        // 用户自己的习惯不影响主题的样子，固定成一套
        _look = draft.Settings with { Layout = "horizontal", ShowComment = true, Extras = draft.Settings.Extras.With("show_model_badge", true).With("show_preedit", true) };
        _straight = draft.Scene;
        _turns = draft.Scene.Parts.Any(p => p.Kind == ScenePartKind.Model && draft.Scene.Number(p, "react", 0) != 0);
        // 这里的候选框总是横排，只在竖排时显示的部件画不出来
        _machines = draft.Scene.Parts.Where(p => SceneDocument.TextOf(draft.Scene.Prop(p, "when")) != "vertical")
            .Select(p => (p, draft.Scene.NameOf(p), (IReadOnlyList<string>)((draft.Scene.Prop(p, "states") as System.Text.Json.Nodes.JsonArray)?.Select(s => SceneDocument.TextOf(s?["name"]) ?? "").ToList() ?? new List<string>())))
            .Where(m => m.Item3.Count > 0).ToList();
        string[] bent = SceneDocument.AllSlots.Where(s => draft.Scene.GlassNumber(s, "bend") > 0).ToArray();
        _bends = bent.Length > 0;
        if (!_bends) return;
        _straight = SceneDocument.Parse(draft.Scene.Id, draft.Scene.Text)!;
        foreach (string s in bent) _straight.SetGlassNumber(s, "bend", 0);
    }

    private ThemeFrame Draw(IReadOnlyList<string> words, int selected, double time, bool restart = true, string pinyin = "", double scale = 2, AppearanceSettings? look = null, SceneDocument? scene = null) =>
        ThemeEngine.Draw(look ?? _look, scene ?? _draft.Scene, _draft.Folder, (uint)(96 * scale), words, selected, pinyin, time, restart);

    // ---------------------------------------------------------------- 拼图

    /// <summary>候选框左上角为原点的一块范围。</summary>
    private readonly record struct Area(int Left, int Top, int Right, int Bottom)
    {
        public int Width => Right - Left;
        public int Height => Bottom - Top;
        public Area Union(Area o) => new(Math.Min(Left, o.Left), Math.Min(Top, o.Top), Math.Max(Right, o.Right), Math.Max(Bottom, o.Bottom));
    }

    /// <summary>画了东西的范围，太远的光晕不算。</summary>
    private static Area Extent(ThemeFrame f, double scale)
    {
        int S(int v) => (int)(v * scale);
        var near = new Area(-S(20), -S(12), f.PanelWidth + S(20), f.PanelHeight + S(12));
        var solid = new Area(-f.Reach[0], -f.Reach[1], f.PanelWidth + f.Reach[2], f.PanelHeight + f.Reach[3]);
        var light = new Area(Math.Max(-f.X, -S(72)), Math.Max(-f.Y, -S(48)), Math.Min(f.Width - f.X, f.PanelWidth + S(72)), Math.Min(f.Height - f.Y, f.PanelHeight + S(48)));
        return near.Union(solid).Union(light);
    }

    private static PixelBoard Cut(ThemeFrame f, Area area, (byte, byte, byte) color)
    {
        var board = new PixelBoard(area.Width, area.Height, color);
        board.Blend(f.Pixels, f.Width, f.Height, -area.Left - f.X, -area.Top - f.Y);
        return board;
    }

    private sealed record Tile(PixelBoard Board, string Title);

    /// <summary>画好的拼图，以及量出来的尺寸、对比度和耗时。</summary>
    public (PixelBoard Image, IReadOnlyList<string> Notes) Picture(string view, IReadOnlyList<string>? words = null, (byte, byte, byte)? background = null, int[]? times = null, string? cue = null)
    {
        if ((view == "event") != (cue != null)) throw new ThemeFailure("view 为 event 时必须指定 event，其他模式不接受 event");
        static IEnumerable<int> Ticks(int[] marks) =>
            Enumerable.Range(0, marks[^1] / 20 + 1).Select(i => i * 20).Union(marks).Order();
        IReadOnlyList<string> list = words ?? Words;
        var main = background ?? Dark;
        var rows = new List<Tile[]>();
        var notes = new List<string>();
        Tile One(ThemeFrame f, string title, (byte, byte, byte)? color = null, double scale = 2) => new(Cut(f, Extent(f, scale), color ?? main), title);
        if (view is "sheet" or "still")
        {
            ThemeFrame f = Draw(list, 0, Begin);
            rows.Add(new[] { One(f, "静止，深色窗口上"), One(f, "静止，浅色窗口上", Light) });
            if (background != null) rows[^1][0] = rows[^1][0] with { Title = "静止，指定的窗口颜色上" };
            Measure(f, list, notes);
        }
        if (view is "sheet" or "switch" && list.Count > 1)
        {
            int to = Math.Min(2, list.Count - 1), count = 0;
            int[] marks = times ?? new[] { 0, 60, 120, 240, 480, 1000 };
            Area area = Extent(Draw(list, 0, Begin), 2);
            var shots = new List<Tile>();
            var watch = new Stopwatch();
            foreach (int ms in Ticks(marks))
            {
                count++;
                watch.Start();
                ThemeFrame f = Draw(list, to, Begin + 0.02 + ms / 1000.0, restart: false);
                watch.Stop();
                if (marks.Contains(ms)) shots.Add(new(Cut(f, area, main), ms == 0 ? $"从第 1 个换到第 {to + 1} 个：刚换" : $"换选后 {ms} 毫秒"));
            }
            rows.AddRange(shots.Chunk(2));
            if (_turns && times == null) rows.AddRange(Rests(list, main));
            double cost = watch.Elapsed.TotalMilliseconds / count;
            notes.Add($"一帧平均 {cost:0.0} 毫秒" + (cost > SlowFrame ? "，偏慢，减少会动的发光模型或缩小光晕" : ""));
        }
        if (cue != null)
        {
            if (!Events.TryGetValue(cue, out var trigger)) throw new ThemeFailure("没有这种事件");
            int[] marks = times ?? new[] { 0, 60, 120, 240, 480, 1000 };
            var shots = new List<Tile>();
            Draw(list, 0, Begin);
            ThemeEngine.Play(trigger.Code);
            foreach (int ms in Ticks(marks))
            {
                ThemeFrame frame = Draw(list, 0, Begin + 0.02 + ms / 1000.0, restart: false);
                if (marks.Contains(ms)) shots.Add(One(frame, $"{trigger.Title}后 {ms} 毫秒"));
            }
            rows.AddRange(shots.Chunk(2));
        }
        if (view is "sheet" or "idle")
        {
            ThemeFrame first = Draw(list, 0, Begin);
            if (first.Animated)
            {
                int[] marks = times ?? new[] { 0, 700, 1500, 3000 };
                var shots = new List<Tile>();
                foreach (int ms in times == null ? marks : Ticks(marks))
                {
                    ThemeFrame frame = ms == 0 ? first : Draw(list, 0, Begin + ms / 1000.0, restart: false);
                    if (marks.Contains(ms)) shots.Add(One(frame, $"待机 {ms} 毫秒"));
                }
                rows.AddRange(shots.Chunk(2));
            }
            else notes.Add("不操作时没有动画");
        }
        if (view == "states")
        {
            if (_machines.Count == 0) notes.Add("没有部件写了 states");
            foreach (var (part, name, states) in _machines)
            {
                try
                {
                    rows.AddRange(states.Select((state, i) =>
                    {
                        ThemeEngine.Hold(part, i);
                        return One(Draw(list, 0, Begin), $"{name}：{state}");
                    }).ToList().Chunk(2));
                }
                finally
                {
                    ThemeEngine.Hold(part, -1);
                }
            }
        }
        if (view == "sheet")
        {
            rows.Add(new[] { One(Draw(new[] { "一", "二" }, 1, Begin), "只有两个单字"), One(Draw(new[] { "这是一个相当长的候选句子", "短" }, 0, Begin), "长候选") });
            rows.Add(new[] { One(Draw(new[] { "是", "时间", "事", "实现", "十", "使", "世界", "试试", "式" }, 3, Begin, pinyin: "shi"), "九个候选，带拼音行") });
        }
        if (view is "sheet" or "detail")
        {
            ThemeFrame f = Draw(list, 0, Begin, scale: 5);
            Area all = Extent(f, 5);
            rows.Add(new[] { new Tile(Cut(f, all with { Right = Math.Min(all.Right, all.Left + 300 * 5) }, main), "放大 2.5 倍看细节") });
        }
        if (rows.Count == 0) throw new ThemeFailure(view == "states" ? "没有部件写了 states" : view == "idle" ? "不操作时没有动画" : "只有一个候选，没有换选可看");
        return (Arrange(rows).Fit(2000), notes);   // 模型看图有大小上限
    }

    /// <summary>候选窗每秒最多画 60 帧，一帧用掉一半以上的时间就可能掉帧。</summary>
    private const double SlowFrame = 8;

    private static PixelBoard Arrange(List<Tile[]> rows)
    {
        const int gap = 24, title = 40;
        var board = new PixelBoard(rows.Max(r => r.Sum(t => t.Board.Width + gap)) + gap, rows.Sum(r => title + r.Max(t => t.Board.Height) + gap) + gap, (61, 61, 61));
        int y = gap;
        foreach (Tile[] row in rows)
        {
            int x = gap;
            foreach (Tile t in row)
            {
                board.Write(t.Title, x, y, 24);
                board.Blend(t.Board, x, y + title);
                x += t.Board.Width + gap;
            }
            y += title + row.Max(t => t.Board.Height) + gap;
        }
        return board;
    }

    // ---------------------------------------------------------------- 量一量

    /// <summary>接着换选几次，每次等模型停稳再画。转的角度不合适时，停下来是歪的。</summary>
    private IEnumerable<Tile[]> Rests(IReadOnlyList<string> words, (byte, byte, byte) color)
    {
        Area area = Extent(Draw(words, 0, Begin), 2);
        var shots = new List<Tile>();
        for (int n = 1; n <= 4; ++n)
        {
            ThemeFrame last = Draw(words, n % words.Count, Begin + n, restart: false);
            for (int k = 1; k <= 9; ++k) last = Draw(words, n % words.Count, Begin + n + k / 10.0, restart: false);
            shots.Add(new(Cut(last, area, color), $"连续换选 {n} 次后停稳"));
        }
        return shots.Chunk(2);
    }

    /// <summary>分开量的几种，低于 Faint 时偏淡，低于 Lost 时看不清。序号和标记本来就该比文字淡，只在快和底板分不开时提醒。</summary>
    private static readonly (int[] Kinds, string Name, double Faint, double Lost)[] Measured =
    {
        (new[] { ThemeRegion.Text, ThemeRegion.SelectedText }, "文字", 4.5, 3), (new[] { ThemeRegion.Label }, "序号", 2, 2), (new[] { ThemeRegion.Marker }, "AI 标记", 2, 2),
    };

    /// <summary>
    /// 文字、序号和 AI 标记各自看不看得清、上下多出多少。只看画出来的像素，发光和渐变都算得准。
    /// 笔画在哪里：这几种换成黑、白各画一次，两张差得多的地方就是。
    /// </summary>
    private void Measure(ThemeFrame f, IReadOnlyList<string> words, List<string> notes)
    {
        AppearanceSettings Inked(string hex) => _look with
        {
            Theme = "custom",
            Colors = _look.Colors with { Text = hex, HighlightText = hex, Label = hex, Comment = hex },
            Extras = _look.Extras.With("scene_custom_colors", true).With("color_marker", hex).With("color_highlight_marker", hex).With("color_highlight_label", hex),
        };
        // 标记在第 2 个候选上，要选中它才量得到选中时的样子
        var shots = (words.Count > 1 ? new[] { 0, 1 } : new[] { 0 }).Select(i => (Frame: Draw(words, i, Begin, scene: _straight),
            Black: Draw(words, i, Begin, look: Inked("#000000"), scene: _straight).Pixels, White: Draw(words, i, Begin, look: Inked("#FFFFFF"), scene: _straight).Pixels)).ToList();
        foreach (var (name, color) in new[] { ("深色", Dark), ("浅色", Light) })
        {
            var parts = new List<string>();
            var faint = new List<string>();
            foreach (bool selected in new[] { true, false })
            {
                var found = new List<string>();
                foreach (var (kinds, kind, least, lost) in Measured)
                {
                    List<double> values = shots.SelectMany(s =>
                    {
                        var full = new PixelBoard(s.Frame.Width, s.Frame.Height, color);
                        full.Blend(s.Frame.Pixels, s.Frame.Width, s.Frame.Height, 0, 0);
                        return s.Frame.Regions.Where(r => kinds.Contains(r.Kind) && Selected(r, s.Frame) == selected).Select(r => Contrast(r, s.Frame, s.Black, s.White, full));
                    }).OfType<double>().ToList();
                    if (values.Count == 0) continue;
                    double v = values.Min();
                    found.Add($"{kind} {v:0.0}");
                    if (v < least) faint.Add((selected ? "选中的" : "没选中的") + kind + (v < lost ? "看不清" : "偏淡"));
                }
                if (found.Count > 0) parts.Add((selected ? "选中 " : "没选中 ") + string.Join("、", found));
            }
            notes.Add($"{name}窗口上的对比度：" + string.Join("；", parts) + (faint.Count == 0 ? "" : "。" + string.Join("，", faint)));
        }
        if (_bends) notes.Add("玻璃折弯了靠边的文字，对比度按不折弯时量。认不认得清要看图，不清楚就调低 bend");
        int up = f.Reach[1], down = f.Reach[3];
        notes.Add($"候选框 {f.PanelWidth / 2} × {f.PanelHeight / 2} dp" + (up + down > 0 ? $"，装置在上面多出 {up / 2} dp，下面多出 {down / 2} dp" : ""));
        if (up + down > f.PanelHeight) notes.Add("上下多出的部分比候选框还高，会占用正在打的字旁边的位置");
        if (f.Clipped) notes.Add("光晕太大，外圈被裁掉了");
    }

    /// <summary>属于选中的候选。序号和标记没有写明是谁的，跟着挨得最近的那段文字。</summary>
    private static bool Selected(ThemeRegion r, ThemeFrame f)
    {
        if (r.Kind is ThemeRegion.Text or ThemeRegion.SelectedText) return r.Kind == ThemeRegion.SelectedText;
        double Gap(ThemeRegion t)
        {
            double x = Math.Max(0, Math.Max(t.X - (r.X + r.W), r.X - (t.X + t.W))), y = Math.Max(0, Math.Max(t.Y - (r.Y + r.H), r.Y - (t.Y + t.H)));
            return x * x + y * y;
        }
        return f.Regions.Where(t => t.Kind is ThemeRegion.Text or ThemeRegion.SelectedText).MinBy(Gap).Kind == ThemeRegion.SelectedText;
    }

    /// <summary>一段文字和紧挨着笔画的地方差多少，字后面的发光也算进去。画不出笔画时为 null。</summary>
    private static double? Contrast(ThemeRegion r, ThemeFrame f, byte[] black, byte[] white, PixelBoard full)
    {
        int left = Math.Max(3, (int)r.X), right = Math.Min(f.Width - 3, (int)(r.X + r.W)), top = Math.Max(3, (int)r.Y), bottom = Math.Min(f.Height - 3, (int)(r.Y + r.H));
        int Ink(int x, int y) => (y * f.Width + x) * 4 + 1 is var at && at < black.Length && at < white.Length ? white[at] - black[at] : 0;
        // 笔画按这一段里最实的地方算：半透明的颜色和很细的标记没有完全不透明的像素
        int most = 0;
        for (int y = top; y < bottom; ++y) for (int x = left; x < right; ++x) most = Math.Max(most, Ink(x, y));
        if (most <= 25) return null;
        bool Solid(int x, int y) => Ink(x, y) * 10 > most * 9;
        double text = 0, near = 0;
        int n = 0, m = 0;
        for (int y = top; y < bottom; ++y)
        {
            for (int x = left; x < right; ++x)
            {
                if (!Solid(x, y)) continue;
                text += full.Luminance(x, y);
                ++n;
                foreach (var (dx, dy) in new[] { (-3, 0), (3, 0), (0, -3), (0, 3) })
                {
                    if (Solid(x + dx, y + dy)) continue;
                    near += full.Luminance(x + dx, y + dy);
                    ++m;
                }
            }
        }
        return n == 0 || m == 0 ? null : (Math.Max(text / n, near / m) + 0.05) / (Math.Min(text / n, near / m) + 0.05);
    }

    // ---------------------------------------------------------------- 动图

    private const int Fps = 50;

    /// <summary>每个候选停几帧、一共轮几遍。平时停 0.8 秒、轮一遍；场景里有来回动的东西时录满它的一个来回，首尾接得上。</summary>
    public static (int Hold, int Rounds) Pace(string scene, int words)
    {
        double period = 0;
        void Look(JsonElement e)
        {
            if (e.ValueKind == JsonValueKind.Array) foreach (JsonElement x in e.EnumerateArray()) Look(x);
            if (e.ValueKind != JsonValueKind.Object) return;
            foreach (JsonProperty p in e.EnumerateObject())
            {
                if (p.NameEquals("period") && p.Value.ValueKind == JsonValueKind.Number) period = Math.Max(period, p.Value.GetDouble());
                else Look(p.Value);
            }
        }
        using (JsonDocument json = JsonDocument.Parse(scene)) Look(json.RootElement);
        const int hold = Fps * 4 / 5;
        if (period is <= 0 or > 12) return (hold, 1);
        double round = hold * words, whole = period * Fps;
        int rounds = Math.Max(1, (int)Math.Round(whole / round));
        while (whole / (words * rounds) < Fps * 0.4) whole += period * Fps;   // 来回得很快时多录几个，免得换选太急
        return ((int)Math.Round(whole / (words * rounds)), rounds);
    }

    /// <summary>候选轮流选中，每秒 50 帧，快慢见 <see cref="Pace"/>。扩展名 .png 写 APNG，.mp4 写视频，其余写 GIF。</summary>
    public void Animate(string file, IReadOnlyList<string> words, (byte, byte, byte)? background = null)
    {
        var (hold, rounds) = Pace(_draft.Scene.Text, words.Count);
        int n = hold * words.Count * rounds;
        Area? area = null;
        string kind = Path.GetExtension(file).ToLowerInvariant();
        using (Stream? output = kind == ".mp4" ? null : File.Create(file + ".tmp"))
        {
            using IAnimationWriter writer = output == null ? (IAnimationWriter)new Mp4Writer(file + ".tmp") : kind == ".png" ? (IAnimationWriter)new PngWriter(output, n) : new GifWriter(output);
            for (int k = 0; k < 2 * n; ++k)   // 先空转一圈，第一帧接得上最后一帧
            {
                ThemeFrame f = Draw(words, k % n / hold % words.Count, Begin + (double)k / Fps, restart: k == 0);
                if (k < n) area = area?.Union(Extent(f, 2)) ?? Extent(f, 2);
                else writer.Add(Cut(f, area!.Value, background ?? Dark));
            }
        }
        File.Move(file + ".tmp", file, overwrite: true);
    }
}
