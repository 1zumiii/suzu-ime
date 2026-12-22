using Microsoft.UI.Input;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;

namespace SuzuSettings.Views;

/// <summary>上下两块之间的分隔条：拖动或按上下键改高度，双击复位。只报告移动了多少，由页面改行高。</summary>
public sealed class RowSplitter : UserControl
{
    private readonly Border _grip = new()
    {
        Width = 36,
        Height = 4,
        CornerRadius = new CornerRadius(2),
        Opacity = 0.35,
        HorizontalAlignment = HorizontalAlignment.Center,
        VerticalAlignment = VerticalAlignment.Center,
    };
    private bool _dragging;
    private double _last;

    public RowSplitter()
    {
        Height = 12;
        IsTabStop = true;
        AutomationProperties.SetName(this, "调整画布高度");
        ProtectedCursor = InputSystemCursor.Create(InputSystemCursorShape.SizeNorthSouth);
        var area = new Grid { Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent) };
        area.Children.Add(_grip);
        Content = area;
        ApplyBrush();
        ActualThemeChanged += (_, _) => ApplyBrush();
        PointerEntered += (_, _) => _grip.Opacity = 0.8;
        PointerExited += (_, _) => { if (!_dragging) _grip.Opacity = 0.35; };
        PointerPressed += (_, e) =>
        {
            _last = e.GetCurrentPoint(null).Position.Y;
            _dragging = CapturePointer(e.Pointer);
            e.Handled = true;
        };
        PointerMoved += (_, e) =>
        {
            if (!_dragging) return;
            double y = e.GetCurrentPoint(null).Position.Y;
            Moved?.Invoke(y - _last);
            _last = y;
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
            if (e.Key is not (Windows.System.VirtualKey.Up or Windows.System.VirtualKey.Down)) return;
            Moved?.Invoke(e.Key == Windows.System.VirtualKey.Up ? -16 : 16);
            e.Handled = true;
        };
    }

    /// <summary>往下为正，单位 DIP。</summary>
    public event Action<double>? Moved;
    public event Action? ResetRequested;

    private void ApplyBrush() =>
        _grip.Background = Services.ThemeBrushes.Get("TextFillColorSecondaryBrush", Services.ThemeBrushes.ThemeOf(this));
}
