using Microsoft.UI.Input;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Models;
using Windows.Foundation;

namespace SuzuSettings.Views;

/// <summary>让弹出框能按住标题栏拖开。拖过以后，这次运行里再打开还在那里。</summary>
public sealed class FlyoutDrag
{
    private static Point? s_place;   // 所有取色器共用，窗口坐标

    private readonly FrameworkElement _head;
    private readonly TranslateTransform _move = new();
    private FlyoutPresenter? _box;
    private Point _grab, _from;
    private bool _dragging;

    public FlyoutDrag(Flyout flyout, FrameworkElement head)
    {
        _head = head;
        flyout.AreOpenCloseAnimationsEnabled = false;   // 动画没走完时量到的位置不准
        flyout.Opened += (_, _) =>
        {
            _box = BoxOf(head);
            if (_box == null) return;
            (_move.X, _move.Y) = (0, 0);
            _box.RenderTransform = _move;
            if (s_place is { } p) MoveTo(p);
        };
        flyout.Closed += (_, _) => _dragging = false;
        head.ManipulationMode = ManipulationModes.None;
        head.PointerPressed += (_, e) =>
        {
            PointerPoint at = e.GetCurrentPoint(null);
            if (_box == null || !at.Properties.IsLeftButtonPressed || !head.CapturePointer(e.Pointer)) return;
            (_dragging, _grab, _from) = (true, at.Position, Place());
            e.Handled = true;
        };
        head.PointerMoved += (_, e) =>
        {
            if (!_dragging) return;
            Point at = e.GetCurrentPoint(null).Position;
            MoveTo(new(_from.X + at.X - _grab.X, _from.Y + at.Y - _grab.Y));
            s_place = Place();
            e.Handled = true;
        };
        head.PointerReleased += (_, e) => head.ReleasePointerCapture(e.Pointer);
        head.PointerCaptureLost += (_, _) => _dragging = false;
    }

    private Point Place() => _box!.TransformToVisual(null).TransformPoint(default);

    private void MoveTo(Point to)
    {
        Point now = Place();
        Point next = PopupPlace.Keep(to, new(_box!.ActualWidth, _box.ActualHeight), _head.XamlRoot.Size);
        _move.X += next.X - now.X;
        _move.Y += next.Y - now.Y;
    }

    private static FlyoutPresenter? BoxOf(DependencyObject? e)
    {
        while (e != null && e is not FlyoutPresenter) e = VisualTreeHelper.GetParent(e);
        return e as FlyoutPresenter;
    }
}
