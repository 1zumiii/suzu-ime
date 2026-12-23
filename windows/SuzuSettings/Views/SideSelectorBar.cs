using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;
using SuzuSettings.Services;
using Windows.Foundation;
using ShapePath = Microsoft.UI.Xaml.Shapes.Path;

namespace SuzuSettings.Views;

/// <summary>
/// 分边选择条（上/右/下/左 或 左/右）：与 <see cref="StrokeEditor"/> 统一的 Word 风格紧凑图标条，
/// 下面只配一条滑块，避免把四条边的滑块竖着堆一长串。
/// </summary>
public sealed class SideSelectorBar : UserControl
{
    /// <summary>Side：0 上，1 右，2 下，3 左。</summary>
    public sealed record Item(int Side, string Name);

    private readonly List<Item> _items = new();
    private readonly List<Button> _buttons = new();
    private readonly List<Border> _frames = new();
    private readonly List<Shape> _glyphs = new();
    private readonly List<Ellipse> _dots = new();
    private readonly Border _track;
    private readonly Grid _bar = new() { ColumnSpacing = 2 };
    private int _selected;
    private Func<int, bool> _isActive = _ => false;
    private Func<int, string> _valueText = _ => "";

    public SideSelectorBar()
    {
        _track = new Border
        {
            Child = _bar,
            CornerRadius = new CornerRadius(7),
            BorderThickness = new Thickness(1),
            Padding = new Thickness(3),
        };
        Content = _track;
        ActualThemeChanged += (_, _) => RefreshVisuals();
    }

    public int SelectedIndex
    {
        get => _selected;
        set
        {
            if (value < 0 || value >= _items.Count || value == _selected) return;
            _selected = value;
            SelectedChanged?.Invoke(this, _selected);
        }
    }

    public event EventHandler<int>? SelectedChanged;

    public void SetItems(IReadOnlyList<Item> items)
    {
        _items.Clear();
        _items.AddRange(items);
        _buttons.Clear();
        _frames.Clear();
        _glyphs.Clear();
        _dots.Clear();
        _bar.Children.Clear();
        _bar.ColumnDefinitions.Clear();
        _selected = Math.Clamp(_selected, 0, Math.Max(0, _items.Count - 1));
        _isActive = _ => false;
        _valueText = _ => "";

        for (int i = 0; i < _items.Count; i++)
        {
            int idx = i;
            _bar.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            var btn = new Button
            {
                HorizontalAlignment = HorizontalAlignment.Stretch,
                VerticalAlignment = VerticalAlignment.Stretch,
                HorizontalContentAlignment = HorizontalAlignment.Center,
                VerticalContentAlignment = VerticalAlignment.Center,
                Height = 30,
                Padding = new Thickness(0),
                MinWidth = 0,
                MinHeight = 0,
                CornerRadius = new CornerRadius(5),
                BorderThickness = new Thickness(1),
                Content = BuildIcon(_items[i].Side, out Border frame, out Shape glyph, out Ellipse dot),
            };
            btn.Click += (_, _) => SelectedIndex = idx;
            Grid.SetColumn(btn, i);
            _bar.Children.Add(btn);
            _buttons.Add(btn);
            _frames.Add(frame);
            _glyphs.Add(glyph);
            _dots.Add(dot);
        }
        RefreshVisuals();
    }

    /// <summary>同步每条边的状态（是否已单独修改、悬停提示文本）。</summary>
    public void SyncStates(Func<int, bool> isActive, Func<int, string> valueText)
    {
        _isActive = isActive;
        _valueText = valueText;
        RefreshVisuals();
    }

    private void RefreshVisuals()
    {
        ElementTheme theme = ThemeBrushes.ThemeOf(this);
        Brush accent = ThemeBrushes.Get("AccentFillColorDefaultBrush", theme);
        Brush active = ThemeBrushes.Get("TextFillColorPrimaryBrush", theme);
        Brush secondary = ThemeBrushes.Get("TextFillColorSecondaryBrush", theme);
        Brush divider = ThemeBrushes.Get("StudioDividerBrush", theme);
        Brush trackBg = ThemeBrushes.Get("StudioHeaderBrush", theme);
        Brush subtle = ThemeBrushes.Get("SubtleFillColorSecondaryBrush", theme);
        Brush transparent = new SolidColorBrush(Microsoft.UI.Colors.Transparent);

        _track.Background = trackBg;
        _track.BorderBrush = divider;

        for (int i = 0; i < _items.Count; i++)
        {
            bool on = _isActive(i), selected = i == _selected;
            _buttons[i].Background = selected ? subtle : transparent;
            _buttons[i].BorderBrush = selected ? accent : transparent;
            _frames[i].BorderBrush = selected ? accent : secondary;
            _frames[i].Opacity = selected ? 0.35 : 0.3;

            _glyphs[i].Stroke = selected ? accent : on ? active : secondary;
            _glyphs[i].Opacity = selected || on ? 1 : 0.45;

            _dots[i].Fill = accent;
            _dots[i].Visibility = on ? Visibility.Visible : Visibility.Collapsed;

            string text = _valueText(i);
            string tip = text.Length > 0 ? $"{_items[i].Name} · {text}" : _items[i].Name;
            ToolTipService.SetToolTip(_buttons[i], tip);
            AutomationProperties.SetName(_buttons[i], $"{_items[i].Name}，{text}{(selected ? "，已选中" : "")}");
        }
    }

    private static UIElement BuildIcon(int side, out Border frame, out Shape glyph, out Ellipse dot)
    {
        frame = new Border
        {
            Width = 14,
            Height = 14,
            CornerRadius = new CornerRadius(2.5),
            BorderThickness = new Thickness(1),
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
            Opacity = 0.3,
        };

        (Point a, Point b) = side switch
        {
            0 => (new Point(2, 1), new Point(12, 1)),
            1 => (new Point(13, 2), new Point(13, 12)),
            2 => (new Point(2, 13), new Point(12, 13)),
            _ => (new Point(1, 2), new Point(1, 12)),
        };
        var fig = new PathFigure { StartPoint = a, IsClosed = false };
        fig.Segments.Add(new LineSegment { Point = b });
        var geo = new PathGeometry();
        geo.Figures.Add(fig);
        glyph = new ShapePath
        {
            Width = 14,
            Height = 14,
            Data = geo,
            StrokeThickness = 2.2,
            StrokeStartLineCap = PenLineCap.Round,
            StrokeEndLineCap = PenLineCap.Round,
        };

        var iconBox = new Grid { Width = 14, Height = 14, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
        iconBox.Children.Add(frame);
        iconBox.Children.Add(glyph);

        dot = new Ellipse
        {
            Width = 3.5,
            Height = 3.5,
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Bottom,
            Margin = new Thickness(0, 0, 0, 1.5),
            Visibility = Visibility.Collapsed,
        };

        var root = new Grid { HorizontalAlignment = HorizontalAlignment.Stretch, VerticalAlignment = VerticalAlignment.Stretch };
        root.Children.Add(iconBox);
        root.Children.Add(dot);
        return root;
    }
}
