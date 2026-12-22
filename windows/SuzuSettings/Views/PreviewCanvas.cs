using System.ComponentModel;
using System.Runtime.InteropServices.WindowsRuntime;
using System.Text.Json;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Input;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using Microsoft.UI.Xaml.Shapes;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Windows.Foundation;
using Windows.UI;

namespace SuzuSettings.Views;

/// <summary>
/// 绘境画布：中间是与候选窗同一套引擎画出的候选框，点哪个元素就选中哪个，挂件可以直接拖。
/// 同一处再点一次选中下面一层；点空白处选中“候选窗”。场景里的灯光、模型、光环和光晕也能点选和拖动，
/// 灯光没有形状，选中场景或它的部件时在画布上显示标记。
/// </summary>
public sealed class PreviewCanvas : UserControl
{
    private const double Gap = 20;   // 候选框离画布边缘至少这么远

    private readonly Canvas _stage = new() { Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent) };
    private readonly Image _image = new() { Stretch = Stretch.Fill };
    private readonly Microsoft.UI.Xaml.Shapes.Path _dots = new() { IsHitTestVisible = false };
    private readonly Canvas _marks = new() { IsHitTestVisible = false };
    private readonly TextBlock _unavailable = new()
    {
        Text = "暂时无法显示预览",
        HorizontalAlignment = HorizontalAlignment.Center,
        VerticalAlignment = VerticalAlignment.Center,
        Visibility = Visibility.Collapsed,
    };
    private readonly Border _surface = new() { CornerRadius = new CornerRadius(8) };

    private WriteableBitmap? _bitmap;
    private NativePreviewFrame? _frame;
    private CanvasPanel _panel;
    private List<CanvasRegion> _composed = new();   // 引擎给的原样
    private List<CanvasRegion> _regions = new();    // 画布外的灯光标记挪到边上之后的
    private DispatcherQueueTimer? _timer;
    private bool _queued;
    private bool _animated;
    private double _zoom = 1;
    private int _backdrop;

    // 预览图在画布上的位置：左上角，和每像素多少 DIP
    private double _left, _top, _unit = 1;

    private CanvasTarget? _hover;
    private Point _lastClick = new(-100, -100);
    private bool _dragging;
    private Point _grab;         // 按下处相对挂件左上角、部件中心（像素）
    private CanvasPanel _dragPanel;
    private Point _panelAnchor;  // 拖动期间候选框左上角钉在画布的这个位置
    private CanvasRegion _drag;
    private CanvasTarget? _clickTarget;   // 按下后没有拖动，松开时改选这个

    public PreviewCanvas()
    {
        _stage.Children.Add(_dots);
        _stage.Children.Add(_image);
        _stage.Children.Add(_marks);
        var grid = new Grid();
        grid.Children.Add(_stage);
        grid.Children.Add(_unavailable);
        _surface.Child = grid;
        Content = _surface;
        AutomationProperties.SetName(this, "候选框画布");
        IsTabStop = true;
        UseSystemFocusVisuals = true;

        _stage.SizeChanged += (_, e) =>
        {
            _stage.Clip = new RectangleGeometry { Rect = new Rect(0, 0, e.NewSize.Width, e.NewSize.Height) };
            LayDots(e.NewSize);
            Arrange();
        };
        _stage.PointerPressed += Stage_PointerPressed;
        _stage.PointerMoved += Stage_PointerMoved;
        _stage.PointerReleased += Stage_PointerReleased;
        _stage.PointerCaptureLost += (_, _) => EndDrag();
        _stage.PointerExited += (_, _) => SetHover(null);
        ActualThemeChanged += (_, _) => ApplyBackdrop();
        ApplyBackdrop();
    }

    public AppearanceViewModel? ViewModel { get; private set; }

    /// <summary>放大倍数。引擎按这个倍数重新出图，不是拉伸；放不下时缩到刚好放下。</summary>
    public double Zoom
    {
        get => _zoom;
        set
        {
            if (_zoom == value) return;
            _zoom = value;
            QueueRender();
        }
    }

    /// <summary>画布底色：0 跟随系统，1 浅色，2 深色。</summary>
    public int BackdropIndex
    {
        get => _backdrop;
        set
        {
            _backdrop = value;
            ApplyBackdrop();
        }
    }

    public void Attach(AppearanceViewModel? viewModel)
    {
        ViewModel = viewModel;
        if (viewModel != null) viewModel.PropertyChanged += OnViewModelChanged;
        ApplyBackdrop();
        QueueRender();
    }

    public void Detach()
    {
        _timer?.Stop();
        if (ViewModel != null) ViewModel.PropertyChanged -= OnViewModelChanged;
        ViewModel = null;
        NativePreviewRenderer.SetSceneDraft(("", ""));   // 画廊里同一编号的场景要按存档画
        NativePreviewRenderer.Release();
    }

    private void OnViewModelChanged(object? sender, PropertyChangedEventArgs e)
    {
        switch (e.PropertyName)
        {
            case nameof(AppearanceViewModel.SelectedElementIndex) or nameof(AppearanceViewModel.PartColor):
                DrawMarks();
                return;
            // 只影响属性栏和结构列表；部件真的改了会另外通知 SceneDraft
            case nameof(AppearanceViewModel.SelectedElement) or nameof(AppearanceViewModel.Structure) or nameof(AppearanceViewModel.ElementNames)
                or nameof(AppearanceViewModel.SceneExpanded):
            case { } name when name.StartsWith("Part", StringComparison.Ordinal):
                return;
        }
        QueueRender();
    }

    private void ApplyBackdrop()
    {
        var light = new SolidColorBrush(Color.FromArgb(0xFF, 0xE8, 0xE5, 0xDD));
        _surface.Background = _backdrop switch
        {
            1 => light,
            2 => new SolidColorBrush(Color.FromArgb(0xFF, 0x24, 0x24, 0x24)),
            _ => ThemeBrushes.IsDark(this)
                ? (Brush)Application.Current.Resources["LayerOnMicaBaseAltFillColorDefaultBrush"]
                : light,
        };
        bool onLight = _backdrop == 1 || (_backdrop == 0 && !ThemeBrushes.IsDark(this));
        _dots.Fill = new SolidColorBrush(onLight ? Color.FromArgb(0x1C, 0, 0, 0) : Color.FromArgb(0x1C, 0xFF, 0xFF, 0xFF));
        DrawMarks();
    }

    private void LayDots(Size size)
    {
        const double step = 28;
        var dots = new GeometryGroup();
        for (double y = step / 2; y < size.Height; y += step)
        {
            for (double x = step / 2; x < size.Width; x += step)
                dots.Children.Add(new EllipseGeometry { Center = new Point(x, y), RadiusX = 1, RadiusY = 1 });
        }
        _dots.Data = dots;
    }

    // ---------------------------------------------------------------- 出图

    private void QueueRender()
    {
        if (_queued) return;
        _queued = true;
        DispatcherQueue.TryEnqueue(() =>
        {
            _queued = false;
            Render();
        });
    }

    private void Render()
    {
        if (ViewModel is not { } vm) return;
        double scale = Math.Max(0.1, (XamlRoot?.RasterizationScale ?? 1.0) * _zoom);
        uint dpi = (uint)Math.Max(96, Math.Round(96.0 * scale));
        string json = JsonSerializer.Serialize(AppearanceFormat.ToFlat(vm.ToSettings()));
        NativePreviewRenderer.SetSceneDraft(vm.SceneDraft);
        bool ok = NativePreviewRenderer.TryRender(json, vm.UserDir, dpi, vm.SystemIsDark, vm.EffectivePageSize, out var frame) &&
                  frame is not null;
        _stage.Visibility = ok ? Visibility.Visible : Visibility.Collapsed;
        _unavailable.Visibility = ok ? Visibility.Collapsed : Visibility.Visible;
        if (!ok)
        {
            _timer?.Stop();
            return;
        }

        _frame = frame!;
        if (_bitmap is null || _bitmap.PixelWidth != _frame.FullWidth || _bitmap.PixelHeight != _frame.FullHeight)
        {
            _bitmap = new WriteableBitmap(_frame.FullWidth, _frame.FullHeight);
            _image.Source = _bitmap;
        }
        using (Stream stream = _bitmap.PixelBuffer.AsStream())
        {
            stream.Write(_frame.PbgraPixels, 0, _frame.PbgraPixels.Length);
        }
        _bitmap.Invalidate();

        var panel = new CanvasPanel(_frame.PanelX, _frame.PanelY, _frame.PanelWidth, _frame.PanelHeight, dpi / 96.0);
        List<CanvasRegion> regions = CanvasHit.Compose(_frame.Regions, panel, vm.Decor, _frame.Parts);
        // 动画逐帧重画时位置通常不变，不必重排
        if (panel != _panel || !regions.SequenceEqual(_composed) || _image.Width != _frame.FullWidth * _unit)
        {
            _panel = panel;
            _composed = regions;
            Arrange();
        }
        vm.SceneFailed = _frame.SceneFailed;
        _animated = _frame.Animated || (vm.DecorationsEnabled && vm.BackgroundScroll);
        UpdateTimer();
    }

    private void UpdateTimer()
    {
        if (!_animated)
        {
            _timer?.Stop();
            return;
        }
        if (_timer is null)
        {
            _timer = DispatcherQueue.CreateTimer();
            _timer.Interval = TimeSpan.FromMilliseconds(33);
            _timer.Tick += (_, _) => Render();
        }
        if (!_timer.IsRunning) _timer.Start();
    }

    /// <summary>候选框居中；四周的阴影、光环放不下时整体挪一点，再放不下就缩小。</summary>
    private void Arrange()
    {
        double w = _stage.ActualWidth, h = _stage.ActualHeight;
        if (_frame is not { } f || !(w > 0 && h > 0)) return;
        if (_dragging)
        {
            // 拖动时候选框不动，免得图随外扩边距来回跳
            _left = _panelAnchor.X - _panel.X * _unit;
            _top = _panelAnchor.Y - _panel.Y * _unit;
        }
        else
        {
            double native = 1 / (XamlRoot?.RasterizationScale ?? 1.0);
            _unit = Math.Min(native, Math.Min(Math.Max(40, w - Gap * 2) / f.FullWidth, Math.Max(40, h - Gap * 2) / f.FullHeight));
            _left = Place(w, _panel.X + _panel.W / 2, f.FullWidth);
            _top = Place(h, _panel.Y + _panel.H / 2, f.FullHeight);
        }
        _image.Width = f.FullWidth * _unit;
        _image.Height = f.FullHeight * _unit;
        Canvas.SetLeft(_image, _left);
        Canvas.SetTop(_image, _top);
        _regions = _composed.Select(r => r.IsLight ? KeepVisible(r, w, h) : r).ToList();
        DrawMarks();
    }

    /// <summary>灯常常在画布外面，标记停在最近的边上，仍然点得到。</summary>
    private CanvasRegion KeepVisible(CanvasRegion r, double w, double h)
    {
        double Fit(double at, double size, double origin, double room) =>
            (Math.Clamp(origin + at * _unit, 4, Math.Max(4, room - 4 - size * _unit)) - origin) / _unit;
        return r with { X = Fit(r.X, r.W, _left, w), Y = Fit(r.Y, r.H, _top, h) };
    }

    private double Place(double room, double center, double length)
    {
        double at = Math.Clamp(room / 2 - center * _unit, Math.Min(Gap, room - Gap - length * _unit), Math.Max(Gap, room - Gap - length * _unit));
        double px = XamlRoot?.RasterizationScale ?? 1.0;
        return Math.Round(at * px) / px;   // 对齐物理像素，文字才不会发虚
    }

    // ---------------------------------------------------------------- 选中框

    private void DrawMarks()
    {
        _marks.Children.Clear();
        if (ViewModel is not { } vm || _frame is null) return;
        if (LightsVisible)
        {
            foreach (CanvasRegion r in _regions)
            {
                if (r.IsLight) AddLight(r, vm.PartColorOf(r.Part.Id));
            }
        }
        if (_hover is { } hover && hover != vm.Selected) Outline(hover, 1, 0.65);
        Outline(vm.Selected, 2, 1);
    }

    private bool LightsVisible => ViewModel?.SelectedElement is CanvasElement.Scene or CanvasElement.ScenePart;

    /// <summary>灯光标记：灯的颜色的圆点，中间一个灯泡。</summary>
    private void AddLight(CanvasRegion r, string hex)
    {
        double size = r.W * _unit;
        var mark = new Grid { Width = size, Height = size };
        mark.Children.Add(new Ellipse
        {
            Fill = UiConverters.HexBrush(hex),
            Stroke = new SolidColorBrush(Color.FromArgb(0x90, 0, 0, 0)),
            StrokeThickness = 1.5,
        });
        mark.Children.Add(new FontIcon { Glyph = "\uEA80", FontSize = size * 0.55, Foreground = new SolidColorBrush(Color.FromArgb(0xB0, 0, 0, 0)) });
        Canvas.SetLeft(mark, _left + r.X * _unit);
        Canvas.SetTop(mark, _top + r.Y * _unit);
        _marks.Children.Add(mark);
    }

    private void Outline(CanvasTarget target, double thickness, double opacity)
    {
        Brush accent = ThemeBrushes.Get("AccentFillColorDefaultBrush", ThemeBrushes.ThemeOf(this));
        foreach (CanvasRegion r in _regions)
        {
            if (r.Target != target) continue;
            // 底下垫一圈半透明黑，浅色和同色的候选框上也看得清
            AddOutline(r, new SolidColorBrush(Color.FromArgb(0x60, 0, 0, 0)), thickness + 2, 1, opacity);
            AddOutline(r, accent, thickness, 0, opacity);
        }
    }

    private void AddOutline(CanvasRegion r, Brush stroke, double thickness, double grow, double opacity)
    {
        double pad = 2 + thickness - grow;
        // 场景部件是圆或椭圆，光环还带倾斜
        Shape rect = r.Element == CanvasElement.ScenePart
            ? new Ellipse
            {
                RenderTransformOrigin = new Point(0.5, 0.5),
                RenderTransform = new RotateTransform { Angle = r.Part.Tilt * 180 / Math.PI },
            }
            : new Rectangle { RadiusX = 4, RadiusY = 4 };
        rect.Width = r.W * _unit + pad * 2;
        rect.Height = r.H * _unit + pad * 2;
        rect.Stroke = stroke;
        rect.StrokeThickness = thickness;
        rect.Opacity = opacity;
        Canvas.SetLeft(rect, _left + r.X * _unit - pad);
        Canvas.SetTop(rect, _top + r.Y * _unit - pad);
        _marks.Children.Add(rect);
    }

    // ---------------------------------------------------------------- 点选和拖动

    private Point ToPixels(Point p) => new((p.X - _left) / _unit, (p.Y - _top) / _unit);

    private List<CanvasTarget> HitsAt(Point p)
    {
        Point px = ToPixels(p);
        List<CanvasTarget> hits = CanvasHit.At(_regions, px.X, px.Y, 3 / _unit, LightsVisible);
        // 点到部件时，再往下一层是整个场景；候选框以外的投影也算场景
        if (hits.Any(h => h.Element == CanvasElement.ScenePart) || (hits.Count == 0 && ViewModel?.SceneActive == true && Painted(px)))
            hits.Add(new(CanvasElement.Scene));
        if (hits.Count == 0) hits.Add(new(CanvasElement.Overall));
        return hits;
    }

    private bool CanDrag(CanvasTarget t) => t.Element switch
    {
        CanvasElement.Widget => ViewModel?.DecorationEditable == true,
        CanvasElement.ScenePart => ViewModel?.SceneEditable == true,
        _ => false,
    };

    private void BeginDrag(CanvasTarget target, Point p, PointerRoutedEventArgs e)
    {
        _drag = _regions.Last(r => r.Target == target);
        Point px = ToPixels(p);
        // 灯光标记可能被挪到边上，仍按灯的真实位置算，拖起来不会跳
        _grab = target.Element == CanvasElement.Widget
            ? new Point(px.X - _drag.X, px.Y - _drag.Y)
            : new Point(px.X - _drag.Part.X, px.Y - _drag.Part.Y);
        _panelAnchor = new Point(_left + _panel.X * _unit, _top + _panel.Y * _unit);
        _dragPanel = _panel;
        _dragging = _stage.CapturePointer(e.Pointer);
    }

    private bool Painted(Point px)
    {
        if (_frame is not { } f) return false;
        int x = (int)Math.Floor(px.X), y = (int)Math.Floor(px.Y);
        if (x < 0 || y < 0 || x >= f.FullWidth || y >= f.FullHeight) return false;
        return f.PbgraPixels[(y * f.FullWidth + x) * 4 + 3] > 24;
    }

    private void Stage_PointerPressed(object sender, PointerRoutedEventArgs e)
    {
        PointerPoint point = e.GetCurrentPoint(_stage);
        if (ViewModel is not { } vm || _frame is null || !point.Properties.IsLeftButtonPressed) return;
        Point p = point.Position;
        List<CanvasTarget> hits = HitsAt(p);
        bool samePlace = Math.Abs(p.X - _lastClick.X) < 4 && Math.Abs(p.Y - _lastClick.Y) < 4;
        _lastClick = p;
        e.Handled = true;
        Focus(FocusState.Pointer);   // 从名称框里出来，Delete 等快捷键才会作用在选中的部件上

        CanvasTarget next = samePlace ? CanvasHit.Next(hits, vm.Selected) : hits[0];
        _clickTarget = null;
        if (CanDrag(vm.Selected) && hits.Contains(vm.Selected))
        {
            // 已选中的优先拖，即使上面盖着别的；没有拖动就当作点选，松开时再换
            _clickTarget = next;
            BeginDrag(vm.Selected, p, e);
            return;
        }
        vm.Select(next);
        // 垫在后面的光晕比候选框还大，第一下只选中，免得想点空白却拖走了它
        if (!samePlace && CanDrag(next) && !_regions.Any(r => r.Target == next && r.Part.Behind)) BeginDrag(next, p, e);
    }

    private void Stage_PointerMoved(object sender, PointerRoutedEventArgs e)
    {
        Point p = e.GetCurrentPoint(_stage).Position;
        if (!_dragging)
        {
            SetHover(HitsAt(p)[0]);
            return;
        }
        if (Math.Abs(p.X - _lastClick.X) < 4 && Math.Abs(p.Y - _lastClick.Y) < 4) return;   // 手抖不算拖
        _lastClick = new Point(-100, -100);
        _clickTarget = null;
        // 换算成相对候选框左上角的 DIP；底边高出候选框上边为正
        double x = (p.X - _panelAnchor.X) / _unit - _grab.X;
        double y = (p.Y - _panelAnchor.Y) / _unit - _grab.Y;
        double s = _panel.Scale;
        if (_drag.Element == CanvasElement.Widget)
        {
            ViewModel?.MoveWidget(x / s, _drag.W / s, _panel.W / s, -(y + _drag.H) / s);
        }
        else
        {
            CanvasPart part = _drag.Part;
            ViewModel?.MovePart(part.Id, (x - (part.AnchorX - _dragPanel.X)) / s, (y - (part.AnchorY - _dragPanel.Y)) / s, part.AnchorW / s, part.AnchorH / s);
        }
        e.Handled = true;
    }

    private void Stage_PointerReleased(object sender, PointerRoutedEventArgs e)
    {
        if (!_dragging) return;
        CanvasTarget? click = _clickTarget;
        _stage.ReleasePointerCapture(e.Pointer);
        EndDrag();
        if (click is { } target) ViewModel?.Select(target);
        e.Handled = true;
    }

    private void EndDrag()
    {
        if (!_dragging) return;
        _dragging = false;
        _clickTarget = null;
        Arrange();
    }

    private void SetHover(CanvasTarget? target)
    {
        if (target == _hover) return;
        _hover = target;
        ProtectedCursor = InputSystemCursor.Create(target?.Element switch
        {
            CanvasElement.Widget or CanvasElement.ScenePart => InputSystemCursorShape.SizeAll,
            null or CanvasElement.Overall => InputSystemCursorShape.Arrow,
            _ => InputSystemCursorShape.Hand,
        });
        DrawMarks();
    }
}
