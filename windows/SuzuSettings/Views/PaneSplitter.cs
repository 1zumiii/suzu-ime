using Microsoft.UI.Input;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;

namespace SuzuSettings.Views;

/// <summary>两块之间的分隔条：拖动或按方向键改大小，双击复位。只报告移动了多少，由页面改行高或列宽。</summary>
public sealed class PaneSplitter : UserControl
{
    private readonly Border _grip = new()
    {
        CornerRadius = new CornerRadius(2),
        Opacity = 0.35,
        HorizontalAlignment = HorizontalAlignment.Center,
        VerticalAlignment = VerticalAlignment.Center,
    };
    private bool _sideBySide;
    private bool _dragging;
    private double _last;

    public PaneSplitter()
    {
        IsTabStop = true;
        var area = new Grid { Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent) };
        area.Children.Add(_grip);
        Content = area;
        Turn();
        ApplyBrush();
        ActualThemeChanged += (_, _) => ApplyBrush();
        PointerEntered += (_, _) => _grip.Opacity = 0.8;
        PointerExited += (_, _) => { if (!_dragging) _grip.Opacity = 0.35; };
        PointerPressed += (_, e) =>
        {
            _last = Along(e);
            _dragging = CapturePointer(e.Pointer);
            e.Handled = true;
        };
        PointerMoved += (_, e) =>
        {
            if (!_dragging) return;
            double at = Along(e);
            Moved?.Invoke(at - _last);
            _last = at;
        };
        PointerReleased += (_, e) => ReleasePointerCapture(e.Pointer);
        PointerCaptureLost += (_, _) =>
        {
            _dragging = false;
            _grip.Opacity = 0.35;
        };
        DoubleTapped += (_, _) => ResetRequested?.Invoke();
        KeyDown += (_, e) =>
        {
            var (back, forward) = _sideBySide
                ? (Windows.System.VirtualKey.Left, Windows.System.VirtualKey.Right)
                : (Windows.System.VirtualKey.Up, Windows.System.VirtualKey.Down);
            if (e.Key != back && e.Key != forward) return;
            Moved?.Invoke(e.Key == back ? -16 : 16);
            e.Handled = true;
        };
    }

    /// <summary>隔开的是左右两块，左右拖；默认是上下两块。</summary>
    public bool SideBySide
    {
        get => _sideBySide;
        set
        {
            _sideBySide = value;
            Turn();
        }
    }

    private void Turn()
    {
        Width = _sideBySide ? 12 : double.NaN;
        Height = _sideBySide ? double.NaN : 12;
        _grip.Width = _sideBySide ? 4 : 36;
        _grip.Height = _sideBySide ? 36 : 4;
        ProtectedCursor = InputSystemCursor.Create(_sideBySide ? InputSystemCursorShape.SizeWestEast : InputSystemCursorShape.SizeNorthSouth);
    }

    private double Along(PointerRoutedEventArgs e)
    {
        var p = e.GetCurrentPoint(null).Position;
        return _sideBySide ? p.X : p.Y;
    }

    /// <summary>往下、往右为正，单位 DIP。</summary>
    public event Action<double>? Moved;
    public event Action? ResetRequested;

    private void ApplyBrush() =>
        _grip.Background = Services.ThemeBrushes.Get("TextFillColorSecondaryBrush", Services.ThemeBrushes.ThemeOf(this));
}
