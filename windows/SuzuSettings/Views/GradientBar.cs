using Microsoft.UI.Input;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Models;
using SuzuSettings.Services;
using Windows.Foundation;
using Windows.System;

namespace SuzuSettings.Views;

/// <summary>渐变条带：点空白处加色标，点色标选中，拖动挪位置；下面改选中那个的颜色或移除它。打开时一个都不选。</summary>
public sealed class GradientBar : UserControl
{
    private const double Thumb = 16, Strip = 20, Tall = 30;

    private readonly Border _strip = new() { Height = Strip, CornerRadius = new CornerRadius(5), BorderThickness = new Thickness(1), VerticalAlignment = VerticalAlignment.Center, IsHitTestVisible = false };
    private readonly Canvas _thumbs = new() { IsHitTestVisible = false };
    private readonly Grid _area = new() { Height = Tall, Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent) };
    private readonly ColorSwatchButton _color = new() { Opaque = true };
    private readonly TextBlock _hint = new() { Text = "点选色标后可修改颜色", FontSize = 12.5, Opacity = 0.85, VerticalAlignment = VerticalAlignment.Center, TextWrapping = TextWrapping.Wrap };
    private readonly Button _add = Small("\uE710", "添加色标"), _remove = Small("\uE74D", "移除色标");
    private IReadOnlyList<ColorStop> _stops = Array.Empty<ColorStop>();
    private int _selected = -1;
    private bool _dragging;

    public GradientBar()
    {
        _area.Children.Add(_strip);
        _area.Children.Add(_thumbs);
        _area.SizeChanged += (_, _) => Refresh();
        _area.PointerPressed += OnPressed;
        _area.PointerMoved += OnMoved;
        _area.PointerReleased += (_, e) => _area.ReleasePointerCapture(e.Pointer);
        _area.PointerCaptureLost += (_, _) => _dragging = false;
        ToolTipService.SetToolTip(_area, "点空白处添加色标，拖动可移动");
        _color.ColorPicked += (_, hex) => Push(ColorRamp.Paint(_stops, _selected, hex[..7]), _selected);
        _add.Click += (_, _) =>
        {
            var (next, index) = ColorRamp.Add(_stops);
            Push(next, index);
        };
        _remove.Click += (_, _) => RemoveSelected();

        var row = new Grid { ColumnSpacing = 4 };
        row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        row.Children.Add(_hint);
        row.Children.Add(_color);
        Grid.SetColumn(_add, 1);
        row.Children.Add(_add);
        Grid.SetColumn(_remove, 2);
        row.Children.Add(_remove);
        var all = new StackPanel { Spacing = 6 };
        all.Children.Add(_area);
        all.Children.Add(row);
        Content = all;
        IsTabStop = true;
        UseSystemFocusVisuals = true;
        KeyDown += OnKey;
        ActualThemeChanged += (_, _) => Refresh();
    }

    public string Title
    {
        set
        {
            _color.Title = value;
            AutomationProperties.SetName(this, value);
        }
    }

    public IReadOnlyList<ColorStop> Stops
    {
        get => _stops;
        set
        {
            if (value.SequenceEqual(_stops)) return;
            if (value.Count != _stops.Count) _selected = -1;   // 撤销、换预设等在别处改的
            _stops = value;
            Refresh();
        }
    }

    public event EventHandler<IReadOnlyList<ColorStop>>? Changed;

    private static Button Small(string glyph, string name)
    {
        var b = new Button
        {
            Content = new FontIcon { Glyph = glyph, FontSize = 12 }, Padding = new Thickness(8, 7, 8, 7), MinWidth = 0, MinHeight = 28,
            VerticalAlignment = VerticalAlignment.Center,
        };
        ToolTipService.SetToolTip(b, name);
        AutomationProperties.SetName(b, name);
        return b;
    }

    private void Push(IReadOnlyList<ColorStop> next, int selected)
    {
        if (selected < 0) return;
        _selected = selected;
        _stops = next;
        Refresh();
        Changed?.Invoke(this, next);
    }

    private void RemoveSelected()
    {
        if (_selected >= 0 && _stops.Count > 1) Push(ColorRamp.Remove(_stops, _selected), Math.Max(0, _selected - 1));
    }

    // 两头各让出半个游标，最边上的也点得到
    private double Room => Math.Max(1, _area.ActualWidth - Thumb);
    private double XOf(double at) => Thumb / 2 + at * Room;
    private double AtOf(double x) => Math.Clamp((x - Thumb / 2) / Room, 0, 1);

    private void OnPressed(object sender, PointerRoutedEventArgs e)
    {
        PointerPoint p = e.GetCurrentPoint(_area);
        if (!p.Properties.IsLeftButtonPressed || _stops.Count == 0) return;
        e.Handled = true;
        Focus(FocusState.Pointer);
        int near = Enumerable.Range(0, _stops.Count).MinBy(i => Math.Abs(XOf(_stops[i].At) - p.Position.X));
        if (Math.Abs(XOf(_stops[near].At) - p.Position.X) > Thumb / 2 + 2 && _stops.Count < ColorRamp.Most)
        {
            var (next, index) = ColorRamp.Add(_stops, AtOf(p.Position.X));
            Push(next, index);
        }
        else
        {
            _selected = near;
            Refresh();
            if (Math.Abs(XOf(_stops[near].At) - p.Position.X) > Thumb / 2 + 2) return;   // 满了，只选中最近的
        }
        _dragging = _area.CapturePointer(e.Pointer);
    }

    private void OnMoved(object sender, PointerRoutedEventArgs e)
    {
        if (!_dragging || _selected < 0 || _stops.Count < 2) return;   // 只有一个颜色时位置没有意义
        e.Handled = true;
        IReadOnlyList<ColorStop> next = ColorRamp.Move(_stops, _selected, AtOf(e.GetCurrentPoint(_area).Position.X));
        if (!next.SequenceEqual(_stops)) Push(next, _selected);
    }

    private void OnKey(object sender, KeyRoutedEventArgs e)
    {
        if (e.OriginalSource != this || _stops.Count == 0) return;
        switch (e.Key)
        {
            case VirtualKey.Left or VirtualKey.Right when _selected < 0:
                _selected = e.Key == VirtualKey.Left ? _stops.Count - 1 : 0;
                Refresh();
                break;
            case VirtualKey.Delete or VirtualKey.Back:
                RemoveSelected();
                break;
            case VirtualKey.Left or VirtualKey.Right when _stops.Count > 1:
                Push(ColorRamp.Move(_stops, _selected, _stops[_selected].At + (e.Key == VirtualKey.Left ? -0.01 : 0.01)), _selected);
                break;
            default:
                return;
        }
        e.Handled = true;
    }

    private void Refresh()
    {
        if (_stops.Count == 0) return;
        ElementTheme theme = ThemeBrushes.ThemeOf(this);
        double wide = Math.Max(1, _area.ActualWidth);
        var fill = new LinearGradientBrush { StartPoint = new Point(0, 0), EndPoint = new Point(1, 0) };
        foreach (ColorStop s in _stops) fill.GradientStops.Add(new GradientStop { Color = UiConverters.HexColor(s.Hex), Offset = XOf(s.At) / wide });
        _strip.Background = fill;
        _strip.BorderBrush = ThemeBrushes.Get("StudioDividerBrush", theme);

        _thumbs.Children.Clear();
        for (int i = 0; i < _stops.Count; i++)
        {
            bool on = i == _selected;
            var thumb = new Border
            {
                Width = Thumb, Height = Tall - 2, CornerRadius = new CornerRadius(5), Background = UiConverters.HexBrush(_stops[i].Hex),
                BorderThickness = new Thickness(on ? 2.5 : 1.5),
                BorderBrush = ThemeBrushes.Get(on ? "AccentFillColorDefaultBrush" : "TextFillColorSecondaryBrush", theme),
            };
            Canvas.SetLeft(thumb, XOf(_stops[i].At) - Thumb / 2);
            Canvas.SetTop(thumb, 1);
            Canvas.SetZIndex(thumb, on ? 1 : 0);
            _thumbs.Children.Add(thumb);
        }
        bool picked = _selected >= 0;
        _color.Visibility = picked ? Visibility.Visible : Visibility.Collapsed;
        _hint.Visibility = picked ? Visibility.Collapsed : Visibility.Visible;
        _hint.Foreground = ThemeBrushes.Get("TextFillColorSecondaryBrush", theme);
        if (picked) _color.Hex = _stops[_selected].Hex;
        _add.IsEnabled = _stops.Count < ColorRamp.Most;
        _remove.IsEnabled = picked && _stops.Count > 1;
    }
}
