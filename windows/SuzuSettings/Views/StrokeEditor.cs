using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Windows.Foundation;
using ShapePath = Microsoft.UI.Xaml.Shapes.Path;

namespace SuzuSettings.Views;

/// <summary>分别设置描边的边和角：开关、一行快捷预设、可视化框图选择器、选中位置的粗细和长度。内容见 <see cref="StrokeModel"/>。</summary>
public sealed class StrokeEditor : UserControl
{
    public static readonly DependencyProperty ModelProperty = DependencyProperty.Register(
        nameof(Model), typeof(StrokeModel), typeof(StrokeEditor), new PropertyMetadata(null, (d, e) => ((StrokeEditor)d).Attach((StrokeModel?)e.OldValue)));

    private readonly ToggleSwitch _segmented = new() { MinWidth = 0, OnContent = "", OffContent = "" };
    private readonly ToggleSwitch _round = new() { MinWidth = 0, OnContent = "", OffContent = "" };
    private readonly Button[] _cells = new Button[StrokeModel.Cells.Count];
    private readonly ShapePath?[] _corners = new ShapePath?[StrokeModel.Cells.Count];
    private readonly Border?[] _edges = new Border?[StrokeModel.Cells.Count];
    private readonly Border _allPill;
    private readonly TextBlock _allText;
    private readonly Border _stage;
    private readonly SliderRow _width = new() { Minimum = 0, Maximum = 8, Step = 0.25, Unit = "px" };
    private readonly SliderRow _span = new() { Title = "长度", Minimum = 0, Maximum = 100, Step = 5, Unit = "%" };
    private readonly StackPanel _details = new() { Spacing = 11 };
    private bool _syncing;

    public StrokeEditor()
    {
        // 一行快捷预设
        var presets = new Grid { ColumnSpacing = 6 };
        (string Label, string Tip, Action<StrokeModel> Run)[] presetDefs =
        {
            ("完整", "四边统一的完整边框", m => m.Whole()),
            ("左侧条", "只留左侧强调条", m => m.LeftBar()),
            ("底边线", "只留底部细线", m => m.BottomLine()),
            ("四角", "只留四个角括弧", m => m.CornersOnly()),
        };
        for (int i = 0; i < presetDefs.Length; i++)
        {
            presets.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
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
            presets.Children.Add(btn);
        }

        // 可视化框图：3x3 拼接，放大每段线段和圆角的点击热区，保留键盘聚焦与读屏
        var boxGrid = new Grid { Width = 196, Height = 96 };
        boxGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(46) });
        boxGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        boxGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(46) });
        boxGrid.RowDefinitions.Add(new RowDefinition { Height = new GridLength(30) });
        boxGrid.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });
        boxGrid.RowDefinitions.Add(new RowDefinition { Height = new GridLength(30) });

        _allText = new TextBlock { Text = "全部", FontSize = 11.5, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
        _allPill = new Border
        {
            Child = _allText,
            CornerRadius = new CornerRadius(5),
            Padding = new Thickness(12, 4, 12, 4),
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
        };

        for (int i = 0; i < _cells.Length; i++)
        {
            int cell = i;
            var button = new Button
            {
                HorizontalAlignment = HorizontalAlignment.Stretch,
                VerticalAlignment = VerticalAlignment.Stretch,
                HorizontalContentAlignment = HorizontalAlignment.Stretch,
                VerticalContentAlignment = VerticalAlignment.Stretch,
                Padding = new Thickness(0),
                MinWidth = 0,
                MinHeight = 0,
                CornerRadius = new CornerRadius(6),
                Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent),
                BorderThickness = new Thickness(1.5),
                BorderBrush = new SolidColorBrush(Microsoft.UI.Colors.Transparent),
                Content = BuildCellVisual(i),
            };
            button.Click += (_, _) =>
            {
                if (Model is { } m) m.Selected = cell;
            };
            Grid.SetRow(button, i / 3);
            Grid.SetColumn(button, i % 3);
            boxGrid.Children.Add(button);
            _cells[i] = button;
        }

        _stage = new Border
        {
            Child = boxGrid,
            CornerRadius = new CornerRadius(10),
            BorderThickness = new Thickness(1),
            Padding = new Thickness(8, 6, 8, 6),
            HorizontalAlignment = HorizontalAlignment.Center,
        };

        _details.Children.Add(_stage);
        _details.Children.Add(_width);
        _details.Children.Add(_span);
        _details.Children.Add(new SettingRow { Title = "圆头端点", Control = _round });

        var all = new StackPanel { Spacing = 11 };
        all.Children.Add(new SettingRow { Title = "独立设置边角", Control = _segmented });
        all.Children.Add(presets);
        all.Children.Add(_details);
        Content = all;

        _segmented.Toggled += (_, _) => Push(m => m.Segmented = _segmented.IsOn);
        _round.Toggled += (_, _) => Push(m => m.Round = _round.IsOn);
        _width.RegisterPropertyChangedCallback(SliderRow.ValueProperty, (_, _) => Push(m => m.Width = _width.Value));
        _span.RegisterPropertyChangedCallback(SliderRow.ValueProperty, (_, _) => Push(m => m.Span = _span.Value));
        Loaded += (_, _) => Sync();
        ActualThemeChanged += (_, _) => Sync();
    }

    private UIElement BuildCellVisual(int cell)
    {
        if (cell == StrokeModel.All) return _allPill;

        var (_, side, corner) = StrokeModel.Cells[cell];
        if (corner >= 0)
        {
            // 四个圆角弧段，贴合框图四周
            var path = new ShapePath
            {
                Width = 26,
                Height = 18,
                Data = BuildCornerGeometry(corner),
                HorizontalAlignment = corner is 0 or 3 ? HorizontalAlignment.Left : HorizontalAlignment.Right,
                VerticalAlignment = corner is 0 or 1 ? VerticalAlignment.Top : VerticalAlignment.Bottom,
                Margin = new Thickness(
                    corner is 0 or 3 ? 6 : 0,
                    corner is 0 or 1 ? 5 : 0,
                    corner is 1 or 2 ? 6 : 0,
                    corner is 2 or 3 ? 5 : 0),
            };
            _corners[cell] = path;
            return path;
        }

        // 四条边线段，热区填满整个格子，线条贴近对应边缘
        bool horizontal = side is 0 or 2;
        var bar = new Border
        {
            HorizontalAlignment = horizontal ? HorizontalAlignment.Center : side == 3 ? HorizontalAlignment.Left : HorizontalAlignment.Right,
            VerticalAlignment = !horizontal ? VerticalAlignment.Center : side == 0 ? VerticalAlignment.Top : VerticalAlignment.Bottom,
            Margin = new Thickness(
                side == 3 ? 6 : 0,
                side == 0 ? 5 : 0,
                side == 1 ? 6 : 0,
                side == 2 ? 5 : 0),
        };
        _edges[cell] = bar;
        return bar;
    }

    private static Geometry BuildCornerGeometry(int corner)
    {
        // 在 26x18 盒子内画带 8px 圆角的拐角：0 左上，1 右上，2 右下，3 左下
        const double w = 24, h = 16, r = 8;
        Point start, mid1, mid2, end;
        SweepDirection sweep;
        switch (corner)
        {
            case 0: // 左上
                start = new Point(1, h); mid1 = new Point(1, 1 + r); mid2 = new Point(1 + r, 1); end = new Point(w, 1);
                sweep = SweepDirection.Clockwise;
                break;
            case 1: // 右上
                start = new Point(2, 1); mid1 = new Point(w + 1 - r, 1); mid2 = new Point(w + 1, 1 + r); end = new Point(w + 1, h);
                sweep = SweepDirection.Clockwise;
                break;
            case 2: // 右下
                start = new Point(w + 1, 2); mid1 = new Point(w + 1, h + 1 - r); mid2 = new Point(w + 1 - r, h + 1); end = new Point(2, h + 1);
                sweep = SweepDirection.Clockwise;
                break;
            default: // 左下
                start = new Point(w, h + 1); mid1 = new Point(1 + r, h + 1); mid2 = new Point(1, h + 1 - r); end = new Point(1, 2);
                sweep = SweepDirection.Clockwise;
                break;
        }
        var fig = new PathFigure { StartPoint = start, IsClosed = false };
        fig.Segments.Add(new LineSegment { Point = mid1 });
        fig.Segments.Add(new ArcSegment { Point = mid2, Size = new Size(r, r), SweepDirection = sweep });
        fig.Segments.Add(new LineSegment { Point = end });
        var geo = new PathGeometry();
        geo.Figures.Add(fig);
        return geo;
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
        Brush divider = ThemeBrushes.Get("StudioDividerBrush", theme);
        Brush stageBg = ThemeBrushes.Get("StudioHeaderBrush", theme);
        Brush subtle = ThemeBrushes.Get("SubtleFillColorSecondaryBrush", theme);
        Brush transparent = new SolidColorBrush(Microsoft.UI.Colors.Transparent);

        _stage.Background = stageBg;
        _stage.BorderBrush = divider;

        for (int i = 0; i < _cells.Length; i++)
        {
            var (name, side, corner) = StrokeModel.Cells[i];
            double w = m.WidthOf(i);
            bool on = w > 0, selected = i == m.Selected;
            double thickness = on ? Math.Clamp(1.8 + w * 0.5, 2.0, 5.5) : 1.5;

            _cells[i].Background = selected ? subtle : transparent;
            _cells[i].BorderBrush = selected ? accent : transparent;

            if (i == StrokeModel.All)
            {
                _allPill.Background = selected ? transparent : stageBg;
                _allPill.BorderThickness = new Thickness(1);
                _allPill.BorderBrush = selected ? transparent : divider;
                _allText.Foreground = selected ? accent : on ? active : ThemeBrushes.Get("TextFillColorSecondaryBrush", theme);
            }
            else if (corner >= 0 && _corners[i] is { } path)
            {
                path.Stroke = selected ? accent : on ? active : divider;
                path.StrokeThickness = thickness;
                path.Opacity = selected || on ? 1 : 0.45;
                PenLineCap cap = m.Round ? PenLineCap.Round : PenLineCap.Flat;
                path.StrokeStartLineCap = cap;
                path.StrokeEndLineCap = cap;
            }
            else if (side >= 0 && _edges[i] is { } bar)
            {
                bool horizontal = side is 0 or 2;
                double ratio = on ? Math.Clamp(m.SpanOf(i), 0.2, 1.0) : 0.72;
                bar.Width = horizontal ? Math.Round(90 * ratio) : thickness;
                bar.Height = horizontal ? thickness : Math.Round(28 * ratio);
                bar.CornerRadius = new CornerRadius(m.Round ? thickness / 2 : 0.5);
                bar.Background = selected ? accent : on ? active : divider;
                bar.Opacity = selected || on ? 1 : 0.45;
            }

            string widthText = on ? $"{SliderValueFormat.FormatNumber(w, 0.25)} px" : "不画";
            string tip = side >= 0 && on ? $"{name} · {widthText} · {Math.Round(m.SpanOf(i) * 100):0}%" : $"{name} · {widthText}";
            ToolTipService.SetToolTip(_cells[i], tip);
            AutomationProperties.SetName(_cells[i], $"{name}，{widthText}{(selected ? "，已选中" : "")}");
        }
        _syncing = false;
    }
}
