using Microsoft.UI.Input;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;
using SuzuSettings.Models;
using SuzuSettings.Services;
using Windows.Foundation;

namespace SuzuSettings.Views;

/// <summary>
/// 每天的学习次数，照 Mac 的 LearnedHeatmap：默认近 30 天柱状图，可切到一周一列的热力图。
/// 悬停在标题旁显示当天次数，点还有词可看的日子触发 <see cref="DayClick"/>。
/// </summary>
public sealed class LearnedActivityChart : UserControl
{
    private const double BarsHeight = 148, BarsTop = 12, BarsAxis = 18;
    private const double WeekLabel = 22, WeekTop = 18, WeekGap = 4, WeekCellSize = 14;

    /// <summary>一天对应的可点区域和图形；悬停时只改图形，不重画整张图。</summary>
    private sealed record Item(int Day, int Count, Rect Hit, Shape Shape, double Opacity);

    private readonly TextBlock _title = new() { FontSize = 12, FontWeight = Microsoft.UI.Text.FontWeights.Medium };
    private readonly TextBlock _hoverDay = new() { FontSize = 12, FontWeight = Microsoft.UI.Text.FontWeights.Medium };
    private readonly TextBlock _hoverCount = new() { FontSize = 12, FontWeight = Microsoft.UI.Text.FontWeights.Medium };
    private readonly TextBlock _hint = new() { FontSize = 12 };
    private readonly StackPanel _legend = new() { Orientation = Orientation.Horizontal, Spacing = 4 };
    private readonly Canvas _canvas = new() { Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent) };
    private readonly RadioButton _barsButton, _weeksButton;
    private readonly List<Item> _items = new();

    private IReadOnlyList<LearnedDay> _activity = Array.Empty<LearnedDay>();
    private Func<int, bool> _canOpen = _ => false;
    private DateTime _now = DateTime.Now;
    private bool _weeks;
    private Item? _hovered;

    public LearnedActivityChart()
    {
        _barsButton = ModeButton("近 30 天柱状图", BarsIcon(), weeks: false);
        _weeksButton = ModeButton("周视图热力图", GridIcon(), weeks: true);
        _barsButton.IsChecked = true;

        var header = new Grid();
        var left = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, VerticalAlignment = VerticalAlignment.Center };
        left.Children.Add(_title);
        left.Children.Add(_hoverDay);
        left.Children.Add(_hoverCount);
        header.Children.Add(left);
        var modes = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 2 };
        modes.Children.Add(_barsButton);
        modes.Children.Add(_weeksButton);
        header.Children.Add(new Border
        {
            Style = (Style)Application.Current.Resources["SegmentTrackStyle"],
            Padding = new Thickness(2),
            HorizontalAlignment = HorizontalAlignment.Right,
            Child = modes,
        });

        var footer = new Grid();
        footer.Children.Add(_hint);
        _legend.HorizontalAlignment = HorizontalAlignment.Right;
        footer.Children.Add(_legend);

        var root = new StackPanel { Spacing = 10 };
        root.Children.Add(header);
        root.Children.Add(_canvas);
        root.Children.Add(footer);
        Content = root;

        AutomationProperties.SetName(this, "每天的学习次数");
        IsTabStop = false;
        _canvas.SizeChanged += (_, e) => { if (e.NewSize.Width != e.PreviousSize.Width) Redraw(); };
        _canvas.PointerMoved += (_, e) => Hover(HitTest(e.GetCurrentPoint(_canvas).Position));
        _canvas.PointerExited += (_, _) => Hover(null);
        _canvas.Tapped += OnTapped;
        ActualThemeChanged += (_, _) => Redraw();
        Loaded += (_, _) => { SyzygyTheme.Changed += Redraw; Redraw(); };
        Unloaded += (_, _) => SyzygyTheme.Changed -= Redraw;
    }

    /// <summary>点了某一天，参数形如 20261224。</summary>
    public event EventHandler<int>? DayClick;

    public void Show(IReadOnlyList<LearnedDay> activity, Func<int, bool> canOpen, DateTime now)
    {
        _canOpen = canOpen;
        // 主页面每次读取都会刷新，数据没变就不重画
        if (ReferenceEquals(_activity, activity) && _now.Date == now.Date && _items.Count > 0) return;
        _activity = activity;
        _now = now;
        Redraw();
    }

    private RadioButton ModeButton(string name, UIElement icon, bool weeks)
    {
        var b = new RadioButton
        {
            Content = icon,
            GroupName = "LearnedChartMode",
            Style = (Style)Application.Current.Resources["SegmentRadioButtonStyle"],
            Padding = new Thickness(7, 5, 7, 5),
        };
        ToolTipService.SetToolTip(b, name);
        AutomationProperties.SetName(b, name);
        b.Checked += (_, _) =>
        {
            if (_weeks == weeks) return;
            _weeks = weeks;
            Redraw();
        };
        return b;
    }

    private static UIElement BarsIcon() => Icon((0, 6, 3, 6), (4.5, 0, 3, 12), (9, 3, 3, 9));

    private static UIElement GridIcon() => Icon(Enumerable.Range(0, 9)
        .Select(i => (i % 3 * 4.5, i / 3 * 4.5, 3.0, 3.0)).ToArray());

    private static Canvas Icon(params (double X, double Y, double W, double H)[] parts)
    {
        var c = new Canvas { Width = 12, Height = 12 };
        foreach (var (x, y, w, h) in parts) Place(c, new Rectangle { Width = w, Height = h, RadiusX = 0.5, RadiusY = 0.5 }, x, y);
        return c;
    }

    private static void Place(Canvas canvas, UIElement e, double x, double y)
    {
        Canvas.SetLeft(e, x);
        Canvas.SetTop(e, y);
        canvas.Children.Add(e);
    }

    // ---------------------------------------------------------------- 绘制

    private Brush Brush(string key) => ThemeBrushes.Get(key, ThemeBrushes.ThemeOf(this));

    private void Redraw()
    {
        _hovered = null;
        _items.Clear();
        _canvas.Children.Clear();
        _title.Text = _weeks ? "学习日历" : "近 30 天学习趋势";
        _title.Foreground = Brush("TextFillColorSecondaryBrush");
        _hoverDay.Foreground = Brush("TextFillColorPrimaryBrush");
        _hint.Foreground = Brush("TextFillColorTertiaryBrush");
        foreach ((RadioButton b, bool on) in new[] { (_barsButton, !_weeks), (_weeksButton, _weeks) })
            foreach (Shape s in ((Canvas)b.Content).Children.OfType<Shape>())
                s.Fill = Brush(on ? "PleromaModeSelectedTextBrush" : "TextFillColorSecondaryBrush");
        DrawLegend();
        ShowHover();

        double width = _canvas.ActualWidth;
        if (width <= 0)
        {
            _canvas.Height = BarsHeight;
            return;
        }
        if (_weeks) DrawWeeks(width);
        else DrawBars(width);
    }

    private TextBlock Label(string text, double size, string brush) =>
        new() { Text = text, FontSize = size, Foreground = Brush(brush), IsHitTestVisible = false };

    private static double WidthOf(TextBlock t)
    {
        t.Measure(new Size(double.PositiveInfinity, double.PositiveInfinity));
        return t.DesiredSize.Width;
    }

    private void DrawBars(double width)
    {
        _canvas.Height = BarsHeight;
        List<LearnedActivityLayout.Bar> bars = LearnedActivityLayout.RecentBars(_activity, _now);
        int peak = Math.Max(1, bars.Max(b => b.Count));
        double plot = BarsHeight - BarsAxis - BarsTop;
        double gap = Math.Clamp(width / 110, 3, 6);
        double barWidth = Math.Max(2, (width - gap * (bars.Count - 1)) / bars.Count);
        Brush line = Brush("TextFillColorPrimaryBrush");

        foreach (double at in new[] { 0, 0.5, 1 })
        {
            double y = BarsTop + plot * at;
            var l = new Line { X1 = 0, X2 = width, Y1 = y, Y2 = y, Stroke = line, StrokeThickness = 0.75, Opacity = at == 1 ? 0.10 : 0.07, IsHitTestVisible = false };
            if (at < 1) l.StrokeDashArray = new DoubleCollection { 4, 5 };
            _canvas.Children.Add(l);
        }
        if (bars.Any(b => b.Count > 0))
        {
            TextBlock t = Label(peak.ToString("N0"), 10, "TextFillColorTertiaryBrush");
            Place(_canvas, t, width - WidthOf(t), -4);
        }

        ElementTheme theme = ThemeBrushes.ThemeOf(this);
        var fill = new LinearGradientBrush { StartPoint = new Point(0, 0), EndPoint = new Point(0, 1) };
        fill.GradientStops.Add(new GradientStop { Color = ((SolidColorBrush)ThemeBrushes.Get("AccentFillColorDefaultBrush", theme)).Color, Offset = 0 });
        fill.GradientStops.Add(new GradientStop { Color = ((SolidColorBrush)ThemeBrushes.Get("AccentFillColorTertiaryBrush", theme)).Color, Offset = 1 });

        for (int i = 0; i < bars.Count; i++)
        {
            LearnedActivityLayout.Bar bar = bars[i];
            double x = i * (barWidth + gap);
            double h = bar.Count > 0 ? Math.Max(6, plot * bar.Count / peak) : 3;
            double radius = bar.Count > 0 ? Math.Min(4, barWidth / 2) : 1.5;
            double opacity = bar.Count == 0 ? 0.07 : bar.IsToday ? 0.96 : 0.78;
            var shape = new Rectangle { Width = barWidth, Height = h, RadiusX = radius, RadiusY = radius, Fill = bar.Count > 0 ? fill : line, Opacity = opacity };
            Place(_canvas, shape, x, BarsTop + plot - h);
            _items.Add(new Item(bar.Day, bar.Count, new Rect(x - gap / 2, 0, barWidth + gap, BarsHeight), shape, opacity));

            if (i != 0 && i != 9 && i != 19 && i != bars.Count - 1) continue;
            TextBlock t = Label(bar.IsToday ? "今天" : $"{bar.Day / 100 % 100}/{bar.Day % 100}", 10,
                bar.IsToday ? "TextFillColorSecondaryBrush" : "TextFillColorTertiaryBrush");
            double w = WidthOf(t);
            Place(_canvas, t, i == 0 ? x : i == bars.Count - 1 ? x + barWidth - w : x + (barWidth - w) / 2, BarsHeight - 13);
        }
    }

    private void DrawWeeks(double width)
    {
        int fit = Math.Clamp((int)((width - WeekLabel + WeekGap) / (WeekCellSize + WeekGap)), 16, 52);
        var (cells, weeks, ticks) = LearnedActivityLayout.WeekGrid(_activity, fit, _now);
        double size = Math.Max(8, (width - WeekLabel - WeekGap * (weeks - 1)) / weeks), step = size + WeekGap;
        _canvas.Height = WeekTop + 7 * size + 6 * WeekGap;
        foreach (LearnedActivityLayout.MonthTick tick in ticks)
            Place(_canvas, Label($"{tick.Month}月", 10, "TextFillColorSecondaryBrush"), WeekLabel + tick.Column * step, 0);
        foreach (var (row, name) in new[] { (0, "一"), (2, "三"), (4, "五"), (6, "日") })
            Place(_canvas, Label(name, 10, "TextFillColorTertiaryBrush"), 0, WeekTop + row * step + size / 2 - 7);

        int peak = cells.Max(c => c.Count), today = LearnedDate.Number(_now);
        Brush accent = Brush("AccentFillColorDefaultBrush"), line = Brush("TextFillColorPrimaryBrush");
        foreach (LearnedActivityLayout.WeekCell c in cells.Where(c => !c.Future))
        {
            double x = WeekLabel + c.Column * step, y = WeekTop + c.Row * step, radius = Math.Min(4, size / 3.5);
            int tier = LearnedActivityLayout.Tier(c.Count, peak);
            double opacity = tier > 0 ? LearnedActivityLayout.TierOpacity(tier) : 0.06;
            var shape = new Rectangle { Width = size, Height = size, RadiusX = radius, RadiusY = radius, Fill = tier > 0 ? accent : line, Opacity = opacity };
            Place(_canvas, shape, x, y);
            if (c.Day == today)
                Place(_canvas, new Rectangle { Width = size, Height = size, RadiusX = radius, RadiusY = radius, Stroke = line, Opacity = 0.42, IsHitTestVisible = false }, x, y);
            _items.Add(new Item(c.Day, c.Count, new Rect(x - WeekGap / 2, y - WeekGap / 2, step, step), shape, opacity));
        }
    }

    private void DrawLegend()
    {
        _legend.Children.Clear();
        _legend.Visibility = UiConverters.ToVisibility(_weeks);
        if (!_weeks) return;
        _legend.Children.Add(Label("少", 12, "TextFillColorTertiaryBrush"));
        for (int tier = 0; tier <= 4; tier++)
        {
            _legend.Children.Add(new Rectangle
            {
                Width = 10, Height = 10, RadiusX = 3, RadiusY = 3, VerticalAlignment = VerticalAlignment.Center,
                Fill = Brush(tier == 0 ? "TextFillColorPrimaryBrush" : "AccentFillColorDefaultBrush"),
                Opacity = tier == 0 ? 0.06 : LearnedActivityLayout.TierOpacity(tier),
            });
        }
        _legend.Children.Add(Label("多", 12, "TextFillColorTertiaryBrush"));
    }

    // ---------------------------------------------------------------- 悬停与点击

    private Item? HitTest(Point p) => _items.FirstOrDefault(i => i.Hit.Contains(p));

    private bool CanOpen(Item? i) => i is { Count: > 0 } && _canOpen(i.Day);

    private void Hover(Item? item)
    {
        if (ReferenceEquals(item, _hovered)) return;
        if (_hovered != null) Outline(_hovered, false);
        _hovered = item;
        if (item != null) Outline(item, true);
        if (!_weeks)
        {
            // 柱状图：悬停的柱子提亮，其余变淡
            foreach (Item i in _items)
                i.Shape.Opacity = item == null || i.Count == 0 ? i.Opacity : ReferenceEquals(i, item) ? 1 : 0.42;
            if (item is { Count: 0 }) item.Shape.Opacity = 0.22;
        }
        ShowHover();
        ProtectedCursor = InputSystemCursor.Create(CanOpen(item) ? InputSystemCursorShape.Hand : InputSystemCursorShape.Arrow);
    }

    private void Outline(Item item, bool on)
    {
        item.Shape.Stroke = on ? Brush("TextFillColorPrimaryBrush") : null;
        item.Shape.StrokeThickness = on ? 1 : 0;
    }

    private void ShowHover()
    {
        Item? i = _hovered;
        _hoverDay.Text = i == null ? "" : "· " + LearnedDate.Title(i.Day, _now);
        _hoverCount.Text = i == null ? "" : i.Count > 0 ? $"学习 {i.Count:N0} 次" : "无记录";
        _hoverCount.Foreground = Brush(i is { Count: > 0 } ? "AccentTextFillColorPrimaryBrush" : "TextFillColorSecondaryBrush");
        _hint.Text = CanOpen(i) ? "点击查看当天学习的词汇"
            : i is { Count: > 0 } ? "这一天只保留了学习次数"
            : "点击某一天，查看当天学习的词汇";
    }

    private void OnTapped(object sender, TappedRoutedEventArgs e)
    {
        if (HitTest(e.GetPosition(_canvas)) is not { } item || !CanOpen(item)) return;
        e.Handled = true;
        DayClick?.Invoke(this, item.Day);
    }
}
