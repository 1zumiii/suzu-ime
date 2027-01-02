using Microsoft.UI.Input;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;

namespace SuzuSettings.Views;

/// <summary>
/// 两块之间的分隔线：看上去只有 1 像素，左右各多留 4 像素接鼠标。拖动或按方向键改大小，双击复位。
/// 只报告移动了多少，由页面改行高或列宽。
/// </summary>
public sealed class PaneSplitter : UserControl
{
    private const double Reach = 4;

    private readonly Border _line = new();
    private bool _sideBySide, _dragging, _hovered, _moved;
    private double _from;

    public PaneSplitter()
    {
        IsTabStop = true;
        UseSystemFocusVisuals = true;
        Canvas.SetZIndex(this, 1);   // 盖在两边的面板上，多留的部分才接得到鼠标
        var area = new Grid { Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent) };
        area.Children.Add(_line);
        Content = area;
        Turn();
        ApplyBrush();
        ActualThemeChanged += (_, _) => ApplyBrush();
        PointerEntered += (_, _) => { _hovered = true; ApplyBrush(); };
        PointerExited += (_, _) => { _hovered = false; ApplyBrush(); };
        PointerPressed += (_, e) =>
        {
            _from = Along(e);
            _moved = false;
            _dragging = CapturePointer(e.Pointer);
            if (_dragging) Started?.Invoke();
            ApplyBrush();
            e.Handled = true;
        };
        PointerMoved += (_, e) =>
        {
            if (!_dragging) return;
            double by = Along(e) - _from;
            if (by == 0 && !_moved) return;
            _moved = true;
            Moved?.Invoke(by);
        };
        PointerReleased += (_, e) => ReleasePointerCapture(e.Pointer);
        PointerCaptureLost += (_, _) =>
        {
            if (_dragging && _moved) Ended?.Invoke();
            _dragging = false;
            ApplyBrush();
        };
        DoubleTapped += (_, _) => ResetRequested?.Invoke();
        KeyDown += (_, e) =>
        {
            var (back, forward) = _sideBySide
                ? (Windows.System.VirtualKey.Left, Windows.System.VirtualKey.Right)
                : (Windows.System.VirtualKey.Up, Windows.System.VirtualKey.Down);
            if (e.Key != back && e.Key != forward) return;
            Started?.Invoke();
            Moved?.Invoke(e.Key == back ? -16 : 16);
            Ended?.Invoke();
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
        Width = _sideBySide ? Reach * 2 + 1 : double.NaN;
        Height = _sideBySide ? double.NaN : Reach * 2 + 1;
        Margin = _sideBySide ? new Thickness(-Reach, 0, -Reach, 0) : new Thickness(0, -Reach, 0, -Reach);
        _line.Width = _sideBySide ? 1 : double.NaN;
        _line.Height = _sideBySide ? double.NaN : 1;
        ProtectedCursor = InputSystemCursor.Create(_sideBySide ? InputSystemCursorShape.SizeWestEast : InputSystemCursorShape.SizeNorthSouth);
    }

    private double Along(PointerRoutedEventArgs e)
    {
        var p = e.GetCurrentPoint(null).Position;
        return _sideBySide ? p.X : p.Y;
    }

    public event Action? Started;

    /// <summary>从开始拖到现在一共移动了多少，往下、往右为正，单位 DIP。</summary>
    public event Action<double>? Moved;
    public event Action? Ended;
    public event Action? ResetRequested;

    private void ApplyBrush() => _line.Background = Services.ThemeBrushes.Get(
        _hovered || _dragging ? "StudioAccentBrush" : "StudioDividerBrush", Services.ThemeBrushes.ThemeOf(this));
}
