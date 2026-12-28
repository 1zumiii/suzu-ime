using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Windows.Foundation;
using ShapePath = Microsoft.UI.Xaml.Shapes.Path;

namespace SuzuSettings.Views;

/// <summary>分别设置描边的边和角：开关、一行快捷预设、Word 风格紧凑图标工具条、选中位置的粗细和长度。内容见 <see cref="StrokeModel"/>。</summary>
public sealed class StrokeEditor : UserControl
{
    public static readonly DependencyProperty ModelProperty = DependencyProperty.Register(
        nameof(Model), typeof(StrokeModel), typeof(StrokeEditor), new PropertyMetadata(null, (d, e) => ((StrokeEditor)d).Attach((StrokeModel?)e.OldValue)));

    /// <summary>图标条的顺序：全部 | 上 右 下 左 | 左上 右上 右下 左下。值对应 <see cref="StrokeModel.Cells"/> 下标。</summary>
    private static readonly int[] BarOrder = { 4, 1, 5, 7, 3, 0, 2, 8, 6 };

    private readonly ToggleSwitch _segmented = new() { MinWidth = 0, OnContent = "", OffContent = "" };
    private readonly ToggleSwitch _round = new() { MinWidth = 0, OnContent = "", OffContent = "" };
    private readonly Button[] _cells = new Button[StrokeModel.Cells.Count];
    private readonly Shape[] _glyphs = new Shape[StrokeModel.Cells.Count];
    private readonly Border[] _frames = new Border[StrokeModel.Cells.Count];
    private readonly Ellipse[] _dots = new Ellipse[StrokeModel.Cells.Count];
    private readonly Border _barTrack;
    private readonly SliderRow _width = new() { Minimum = 0, Maximum = 8, Step = 0.25, Unit = "px" };
    private readonly SliderRow _span = new() { Title = "长度", Minimum = 0, Maximum = 100, Step = 5, Unit = "%" };
    private readonly StackPanel _details = new() { Spacing = 11 };
    private bool _syncing;

    /// <summary>presets 为真时只有一行快捷样式，否则是各边各角的细调。</summary>
    public StrokeEditor(bool presets)
    {
        // 一行快捷预设
        var shortcuts = new Grid { ColumnSpacing = 6 };
        (string Label, string Tip, Action<StrokeModel> Run)[] presetDefs =
        {
            ("完整", "四边统一的完整边框", m => m.Whole()),
            ("左侧条", "只留左侧强调条", m => m.LeftBar()),
            ("底边线", "只留底部细线", m => m.BottomLine()),
            ("四角", "只留四个角括弧", m => m.CornersOnly()),
        };
        for (int i = 0; i < presetDefs.Length; i++)
        {
            shortcuts.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            var (label, tip, run) = presetDefs[i];
            var btn = new Button
            {
                Content = label,
                HorizontalAlignment = HorizontalAlignment.Stretch,
                Padding = new Thickness(4, 4, 4, 4),
                MinWidth = 0,
                FontSize = 11.5,
            };
            ToolTipService.SetToolTip(btn, tip);
            AutomationProperties.SetName(btn, tip);
            btn.Click += (_, _) =>
            {
                if (Model is { } m) run(m);
            };
            Grid.SetColumn(btn, i);
            shortcuts.Children.Add(btn);
        }

        // Word 风格紧凑单行边框图标条：全部 | 上 右 下 左 | 四角
        var bar = new Grid { ColumnSpacing = 2 };
        int col = 0;
        for (int idx = 0; idx < BarOrder.Length; idx++)
        {
            if (idx is 1 or 5)
            {
                bar.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
                var sep = new Border { Width = 1, Height = 16, Margin = new Thickness(2, 0, 2, 0), VerticalAlignment = VerticalAlignment.Center, Opacity = 0.6 };
                Grid.SetColumn(sep, col++);
                bar.Children.Add(sep);
            }

            int cell = BarOrder[idx];
            bar.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            var button = new Button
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
                Content = BuildIcon(cell),
            };
            button.Click += (_, _) =>
            {
                if (Model is { } m) m.Selected = cell;
            };
            Grid.SetColumn(button, col++);
            bar.Children.Add(button);
            _cells[cell] = button;
        }

        _barTrack = new Border
        {
            Child = bar,
            CornerRadius = new CornerRadius(7),
            BorderThickness = new Thickness(1),
            Padding = new Thickness(3),
        };

        _details.Children.Add(_barTrack);
        _details.Children.Add(_width);
        _details.Children.Add(_span);
        _details.Children.Add(new SettingRow { Title = "圆头端点", Control = _round });

        var all = new StackPanel { Spacing = 11 };
        if (presets) all.Children.Add(shortcuts);
        else
        {
            all.Children.Add(new SettingRow { Title = "独立设置边角", Control = _segmented });
            all.Children.Add(_details);
        }
        Content = all;

        _segmented.Toggled += (_, _) => Push(m => m.Segmented = _segmented.IsOn);
        _round.Toggled += (_, _) => Push(m => m.Round = _round.IsOn);
        _width.RegisterPropertyChangedCallback(SliderRow.ValueProperty, (_, _) => Push(m => m.Width = _width.Value));
        _span.RegisterPropertyChangedCallback(SliderRow.ValueProperty, (_, _) => Push(m => m.Span = _span.Value));
        Loaded += (_, _) => Sync();
        ActualThemeChanged += (_, _) => Sync();
    }

    private UIElement BuildIcon(int cell)
    {
        // 14x14 极简边框图标：底层浅色参考框 + 对应边/角高亮线条 + 底部状态小圆点
        var frame = new Border
        {
            Width = 14,
            Height = 14,
            CornerRadius = new CornerRadius(2.5),
            BorderThickness = new Thickness(1),
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
            Opacity = 0.35,
        };
        _frames[cell] = frame;

        Shape glyph = BuildGlyph(cell);
        _glyphs[cell] = glyph;

        var iconBox = new Grid { Width = 14, Height = 14, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
        iconBox.Children.Add(frame);
        iconBox.Children.Add(glyph);

        var dot = new Ellipse
        {
            Width = 3.5,
            Height = 3.5,
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Bottom,
            Margin = new Thickness(0, 0, 0, 1.5),
        };
        _dots[cell] = dot;

        var root = new Grid { HorizontalAlignment = HorizontalAlignment.Stretch, VerticalAlignment = VerticalAlignment.Stretch };
        root.Children.Add(iconBox);
        root.Children.Add(dot);
        return root;
    }

    private static Shape BuildGlyph(int cell)
    {
        if (cell == StrokeModel.All)
        {
            return new Rectangle
            {
                Width = 14,
                Height = 14,
                RadiusX = 2.5,
                RadiusY = 2.5,
                StrokeThickness = 2,
            };
        }

        var (_, side, corner) = StrokeModel.Cells[cell];
        var geo = new PathGeometry();
        var fig = new PathFigure { IsClosed = false };
        if (side >= 0)
        {
            // 四条边：0 上，1 右，2 下，3 左
            (Point a, Point b) = side switch
            {
                0 => (new Point(2, 1), new Point(12, 1)),
                1 => (new Point(13, 2), new Point(13, 12)),
                2 => (new Point(2, 13), new Point(12, 13)),
                _ => (new Point(1, 2), new Point(1, 12)),
            };
            fig.StartPoint = a;
            fig.Segments.Add(new LineSegment { Point = b });
        }
        else
        {
            // 四个角：0 左上，1 右上，2 右下，3 左下
            (Point a, Point m, Point b) = corner switch
            {
                0 => (new Point(1, 7), new Point(1, 1), new Point(7, 1)),
                1 => (new Point(7, 1), new Point(13, 1), new Point(13, 7)),
                2 => (new Point(13, 7), new Point(13, 13), new Point(7, 13)),
                _ => (new Point(7, 13), new Point(1, 13), new Point(1, 7)),
            };
            fig.StartPoint = a;
            fig.Segments.Add(new LineSegment { Point = m });
            fig.Segments.Add(new LineSegment { Point = b });
        }
        geo.Figures.Add(fig);
        return new ShapePath
        {
            Width = 14,
            Height = 14,
            Data = geo,
            StrokeThickness = 2.2,
            StrokeStartLineCap = PenLineCap.Round,
            StrokeEndLineCap = PenLineCap.Round,
            StrokeLineJoin = PenLineJoin.Round,
        };
    }

    public StrokeModel? Model
    {
        get => (StrokeModel?)GetValue(ModelProperty);
        set => SetValue(ModelProperty, value);
    }

    private void Attach(StrokeModel? old)
    {
        if (old != null) old.PropertyChanged -= OnModelChanged;
        if (Model != null) Model.PropertyChanged += OnModelChanged;
        Sync();
    }

    private void OnModelChanged(object? sender, PropertyChangedEventArgs e) => Sync();

    private void Push(Action<StrokeModel> change)
    {
        if (!_syncing && Model is { } m) change(m);
    }

    private void Sync()
    {
        if (Model is not { } m) return;
        _syncing = true;
        _segmented.IsOn = m.Segmented;
        _details.Visibility = m.Segmented ? Visibility.Visible : Visibility.Collapsed;
        _round.IsOn = m.Round;
        _width.Title = m.SelectedName + "粗细";
        _width.Value = m.Width;
        _span.Visibility = m.HasSpan ? Visibility.Visible : Visibility.Collapsed;
        _span.Value = m.Span;

        ElementTheme theme = ThemeBrushes.ThemeOf(this);
        Brush accent = ThemeBrushes.Get("AccentFillColorDefaultBrush", theme);
        Brush active = ThemeBrushes.Get("TextFillColorPrimaryBrush", theme);
        Brush secondary = ThemeBrushes.Get("TextFillColorSecondaryBrush", theme);
        Brush divider = ThemeBrushes.Get("StudioDividerBrush", theme);
        Brush trackBg = ThemeBrushes.Get("StudioHeaderBrush", theme);
        Brush subtle = ThemeBrushes.Get("SubtleFillColorSecondaryBrush", theme);
        Brush transparent = new SolidColorBrush(Microsoft.UI.Colors.Transparent);

        _barTrack.Background = trackBg;
        _barTrack.BorderBrush = divider;
        if (_barTrack.Child is Grid bar)
        {
            foreach (UIElement child in bar.Children)
            {
                if (child is Border sep) sep.Background = divider;
            }
        }

        for (int i = 0; i < _cells.Length; i++)
        {
            var (name, side, _) = StrokeModel.Cells[i];
            double w = m.WidthOf(i);
            bool on = w > 0, selected = i == m.Selected;

            _cells[i].Background = selected ? subtle : transparent;
            _cells[i].BorderBrush = selected ? accent : transparent;
            _frames[i].BorderBrush = selected ? accent : secondary;
            _frames[i].Opacity = i == StrokeModel.All ? 0 : selected ? 0.35 : 0.3;

            _glyphs[i].Stroke = selected ? accent : on ? active : secondary;
            _glyphs[i].Opacity = selected || on ? 1 : 0.45;

            _dots[i].Fill = accent;
            _dots[i].Visibility = i != StrokeModel.All && on ? Visibility.Visible : Visibility.Collapsed;

            string widthText = on ? $"{SliderValueFormat.FormatNumber(w, 0.25)} px" : "不画";
            string tip = side >= 0 && on ? $"{name} · {widthText} · {Math.Round(m.SpanOf(i) * 100):0}%" : $"{name} · {widthText}";
            ToolTipService.SetToolTip(_cells[i], tip);
            AutomationProperties.SetName(_cells[i], $"{name}，{widthText}{(selected ? "，已选中" : "")}");
        }
        _syncing = false;
    }
}
