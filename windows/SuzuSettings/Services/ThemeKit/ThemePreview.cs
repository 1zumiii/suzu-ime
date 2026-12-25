using System.Diagnostics;
using SuzuSettings.Models;

namespace SuzuSettings.Services.ThemeKit;

/// <summary>把工作间里的主题画成图，与 Mac 的 ThemePreview.swift 对应。</summary>
public sealed class ThemePreview
{
    public static readonly string[] Views = { "sheet", "still", "switch", "idle", "detail" };
    public static readonly string[] Words = { "方寸", "绘境", "长一点的候选", "字" };
    public static readonly (byte, byte, byte) Dark = (23, 26, 33), Light = (245, 245, 247);

    /// <summary>主题已经动了一会儿的时刻。</summary>
    private const double Begin = 8;

    private readonly ThemeDraft _draft;
    private readonly AppearanceSettings _look;

    public ThemePreview(ThemeDraft draft)
    {
        _draft = draft;
        // 用户自己的习惯不影响主题的样子，固定成一套
        _look = draft.Settings with { Layout = "horizontal", ShowComment = true, Extras = draft.Settings.Extras.With("show_model_badge", true).With("show_preedit", true) };
    }

    private ThemeFrame Draw(IReadOnlyList<string> words, int selected, double time, bool restart = true, string pinyin = "", double scale = 2, AppearanceSettings? look = null) =>
        ThemeEngine.Draw(look ?? _look, _draft.Scene, _draft.Folder, (uint)(96 * scale), words, selected, pinyin, time, restart);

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
        var light = new Area(Math.Max(-f.X, -S(48)), Math.Max(-f.Y, -S(40)), Math.Min(f.Width - f.X, f.PanelWidth + S(48)), Math.Min(f.Height - f.Y, f.PanelHeight + S(40)));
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
    public (PixelBoard Image, IReadOnlyList<string> Notes) Picture(string view, IReadOnlyList<string>? words = null, (byte, byte, byte)? background = null)
    {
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
            int[] marks = { 0, 60, 120, 240, 480, 1000 };
            Area area = Extent(Draw(list, 0, Begin), 2);
            var shots = new List<Tile>();
            var watch = new Stopwatch();
            for (int ms = 0; ms <= marks[^1]; ms += 20, ++count)
            {
                watch.Start();
                ThemeFrame f = Draw(list, to, Begin + 0.02 + ms / 1000.0, restart: false);
                watch.Stop();
                if (marks.Contains(ms)) shots.Add(new(Cut(f, area, main), ms == 0 ? $"从第 1 个换到第 {to + 1} 个：刚换" : $"换选后 {ms} 毫秒"));
            }
            rows.AddRange(shots.Chunk(2));
            double cost = watch.Elapsed.TotalMilliseconds / count;
            notes.Add($"一帧平均 {cost:0.0} 毫秒" + (cost > SlowFrame ? "，偏慢，减少会动的发光模型或缩小光晕" : ""));
        }
        if (view is "sheet" or "idle")
        {
            ThemeFrame first = Draw(list, 0, Begin);
            if (first.Animated)
            {
                double[] times = { 0, 0.7, 1.5, 3 };
                rows.AddRange(times.Select(t => One(t == 0 ? first : Draw(list, 0, Begin + t, restart: false), t == 0 ? "不操作时的动画：开始" : $"不操作时的动画：{t:0.0} 秒"))
                    .ToList().Chunk(2));
            }
            else notes.Add("不操作时没有动画");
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
        if (rows.Count == 0) throw new ThemeFailure("只有一个候选，没有换选可看");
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

    /// <summary>
    /// 文字看不看得清、上下多出多少。只看画出来的像素，发光和渐变都算得准。
    /// 笔画在哪里：文字换成黑、白各画一次，两张差得多的地方就是。
    /// </summary>
    private void Measure(ThemeFrame f, IReadOnlyList<string> words, List<string> notes)
    {
        ThemeFrame Inked(string hex) => Draw(words, 0, Begin, look: _look with
        {
            Theme = "custom",
            Colors = _look.Colors with { Text = hex, HighlightText = hex },
            Extras = _look.Extras.With("scene_custom_colors", true),
        });
        byte[] black = Inked("#000000").Pixels, white = Inked("#FFFFFF").Pixels;
        bool Solid(int x, int y) => (y * f.Width + x) * 4 + 1 is var at && at < black.Length && white[at] - black[at] > 230;
        foreach (var (name, color) in new[] { ("深色", Dark), ("浅色", Light) })
        {
            var full = new PixelBoard(f.Width, f.Height, color);
            full.Blend(f.Pixels, f.Width, f.Height, 0, 0);
            double Contrast(int kind) => f.Regions.Where(r => r.Kind == kind).Select(r =>
            {
                // 和紧挨着笔画的地方比，字后面的发光也算进去
                double text = 0, near = 0;
                int n = 0, m = 0;
                for (int y = Math.Max(3, (int)r.Y); y < Math.Min(f.Height - 3, (int)(r.Y + r.H)); ++y)
                {
                    for (int x = Math.Max(3, (int)r.X); x < Math.Min(f.Width - 3, (int)(r.X + r.W)); ++x)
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
                return n == 0 || m == 0 ? 21 : (Math.Max(text / n, near / m) + 0.05) / (Math.Min(text / n, near / m) + 0.05);
            }).DefaultIfEmpty(21).Min();
            double picked = Contrast(ThemeRegion.SelectedText), others = Contrast(ThemeRegion.Text), worst = Math.Min(picked, others);
            notes.Add($"{name}窗口上的文字对比度：选中 {picked:0.0}，没选中最低 {others:0.0}" + (worst < 3 ? "。低于 3，看不清" : worst < 4.5 ? "。低于 4.5，偏淡" : ""));
        }
        int up = f.Reach[1], down = f.Reach[3];
        notes.Add($"候选框 {f.PanelWidth / 2} × {f.PanelHeight / 2} dp" + (up + down > 0 ? $"，装置在上面多出 {up / 2} dp，下面多出 {down / 2} dp" : ""));
        if (up + down > f.PanelHeight) notes.Add("上下多出的部分比候选框还高，会占用正在打的字旁边的位置");
        if (f.Clipped) notes.Add("光晕太大，外圈被裁掉了");
    }

    // ---------------------------------------------------------------- 动图

    /// <summary>候选轮流选中，每个停 0.8 秒，每秒 50 帧。</summary>
    public void Animate(string file, bool gif, IReadOnlyList<string> words, (byte, byte, byte)? background = null)
    {
        const int fps = 50, hold = fps * 4 / 5;
        int n = hold * words.Count;
        Area? area = null;
        using (var output = File.Create(file + ".tmp"))
        {
            using IAnimationWriter writer = gif ? new GifWriter(output) : new PngWriter(output, n);
            for (int k = 0; k < 2 * n; ++k)   // 先空转一圈，第一帧接得上最后一帧
            {
                ThemeFrame f = Draw(words, k % n / hold, Begin + (double)k / fps, restart: k == 0);
                if (k < n) area = area?.Union(Extent(f, 2)) ?? Extent(f, 2);
                else writer.Add(Cut(f, area!.Value, background ?? Dark));
            }
        }
        File.Move(file + ".tmp", file, overwrite: true);
    }
}
