using System.ComponentModel;
using System.Runtime.InteropServices.WindowsRuntime;
using System.Text.Json;
using Microsoft.UI.Composition;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Input;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Hosting;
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
/// 滚轮缩放；拖动空白处（或按住中键）平移，触控板双指滑动平移、捏合缩放。
/// </summary>
public sealed class PreviewCanvas : UserControl
{
    private const double DotStep = 28;
    private const ulong AgainMicroseconds = 1_500_000;   // 隔这么久以内在同一处再点，才算往下选一层

    private readonly Canvas _stage = new() { Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent) };
    private readonly Image _image = new()
    {
        Stretch = Stretch.Fill,
        Opacity = 0,
        OpacityTransition = new ScalarTransition { Duration = TimeSpan.FromMilliseconds(200) },
    };
    private readonly Microsoft.UI.Xaml.Shapes.Path _dots = new() { IsHitTestVisible = false };
    private readonly Canvas _marks = new() { IsHitTestVisible = false };
    private readonly StackPanel _loading = new()
    {
        HorizontalAlignment = HorizontalAlignment.Center,
        VerticalAlignment = VerticalAlignment.Center,
        Spacing = 12,
        IsHitTestVisible = false,
        OpacityTransition = new ScalarTransition { Duration = TimeSpan.FromMilliseconds(180) },
    };
    private readonly Border _loadingSkeleton = new()
    {
        Width = 264,
        Height = 46,
        CornerRadius = new CornerRadius(12),
        BorderThickness = new Thickness(1),
        Padding = new Thickness(12, 0, 12, 0),
    };
    private readonly ProgressRing _loadingRing = new() { Width = 14, Height = 14, IsActive = true };
    private readonly TextBlock _loadingText = new() { Text = "正在渲染实时预览…", FontSize = 12, VerticalAlignment = VerticalAlignment.Center };
    private readonly TextBlock _unavailable = new()
    {
        Text = "暂时无法显示预览",
        HorizontalAlignment = HorizontalAlignment.Center,
        VerticalAlignment = VerticalAlignment.Center,
        Visibility = Visibility.Collapsed,
    };
    private readonly Border _surface = new() { CornerRadius = new CornerRadius(10) };

    private bool _loadingPulseActive;

    private WriteableBitmap? _bitmap;
    private NativePreviewFrame? _frame;
    private CanvasPanel _panel;
    private List<CanvasRegion> _composed = new();   // 引擎给的原样
    private List<CanvasRegion> _regions = new();    // 画布外的灯光标记挪到边上之后的
    private bool _queued;
    private bool _rendering, _again;   // 后台正在画一张；画的时候又变了，画完再画最新的
    private int _generation;           // 换了外观或离开页面后，迟到的图不再显示
    private byte[]? _spare;            // 上上张图的像素，留给下一张用
    private bool _animating;
    private double _nextFrame;   // 下一张最早什么时候画，毫秒
    private readonly CanvasView _view = new();
    private readonly TranslateTransform _dotsShift = new();
    private string _shownZoom = "";
    private int _backdrop;

    // 预览图在画布上的位置：左上角，和每像素多少 DIP
    private double _left, _top, _unit = 1;

    private (CanvasTarget Target, bool? State)? _hover;
    private Point _lastClick = new(-100, -100);
    private bool _dragging;      // 正在拖部件或挂件
    private bool _panning;       // 按住了，移动就平移画布
    private Point _panFrom;
    private ulong _lastClickTime;
    private Point _grab;         // 按下处相对挂件左上角、部件中心（像素）
    private CanvasPanel _dragPanel;
    private Point _panelAnchor;  // 拖动期间候选框左上角钉在画布的这个位置
    private CanvasRegion _drag;
    private CanvasTarget? _clickTarget;   // 按下后没有拖动，松开时改选这个

    public PreviewCanvas()
    {
        _dots.RenderTransform = _dotsShift;
        _stage.Children.Add(_dots);
        _stage.Children.Add(_image);
        _stage.Children.Add(_marks);

        BuildLoadingState();

        var grid = new Grid();
        grid.Children.Add(_stage);
        grid.Children.Add(_loading);
        grid.Children.Add(_unavailable);
        _surface.Child = grid;
        Content = _surface;
        AutomationProperties.SetName(this, "候选框画布");
        IsTabStop = true;
        UseSystemFocusVisuals = true;

        _stage.SizeChanged += (_, e) =>
        {
            var clip = new RectangleGeometry { Rect = new Rect(0, 0, e.NewSize.Width, e.NewSize.Height) };
            _stage.Clip = clip;
            LayDots(e.NewSize);
            Arrange();
        };
        _stage.PointerPressed += Stage_PointerPressed;
        _stage.RightTapped += Stage_RightTapped;
        _stage.PointerMoved += Stage_PointerMoved;
        _stage.PointerReleased += Stage_PointerReleased;
        _stage.PointerWheelChanged += Stage_PointerWheelChanged;
        _stage.PointerCaptureLost += (_, _) => EndDrag();
        _stage.PointerExited += (_, _) => SetHover(null);
        ActualThemeChanged += (_, _) => ApplyBackdrop();
        ApplyBackdrop();
    }

    public AppearanceViewModel? ViewModel { get; private set; }

    /// <summary>缩放倍数变了，工具栏上的文字跟着更新。</summary>
    public event Action<string>? ZoomChanged;

    /// <summary>候选框居中，按画布大小缩放。</summary>
    public void FitView()
    {
        _view.Fit();
        ViewChanged();
    }

    public void SetZoom(double zoom)
    {
        _view.SetZoom(zoom);
        ViewChanged();
    }

    private void ViewChanged()
    {
        Arrange();       // 先用手头的图拉伸，跟得上手
        QueueRender();   // 再按新的大小重新出图
    }

    private int _highlighted;

    /// <summary>选中示例里的下一个候选，把切换动画播一遍。</summary>
    public void NextCandidate()
    {
        _highlighted = (_highlighted + 1) % Math.Max(1, ViewModel?.EffectivePageSize ?? 1);
        QueueRender();
    }

    private int _play = -1;   // 下一张图当作发生了这件事

    private void PlayAction(int action)
    {
        _play = action;
        QueueRender();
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

    private void BuildLoadingState()
    {
        var pills = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            Spacing = 10,
            VerticalAlignment = VerticalAlignment.Center,
            HorizontalAlignment = HorizontalAlignment.Center,
        };
        double[] widths = { 62, 42, 46, 38 };
        for (int i = 0; i < widths.Length; i++)
        {
            pills.Children.Add(new Border
            {
                Width = widths[i],
                Height = i == 0 ? 24 : 18,
                CornerRadius = new CornerRadius(i == 0 ? 6 : 4),
                Opacity = i == 0 ? 0.55 : 0.25,
                Background = new SolidColorBrush(Color.FromArgb(0xFF, 0x9B, 0x85, 0xE8)),
            });
        }
        _loadingSkeleton.Child = pills;

        var caption = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            Spacing = 8,
            HorizontalAlignment = HorizontalAlignment.Center,
        };
        caption.Children.Add(_loadingRing);
        caption.Children.Add(_loadingText);

        _loading.Children.Add(_loadingSkeleton);
        _loading.Children.Add(caption);
    }

    private void SetLoadingVisible(bool visible)
    {
        if (visible)
        {
            _loading.Visibility = Visibility.Visible;
            _loading.Opacity = 1;
            _loadingRing.IsActive = true;
            if (!_loadingPulseActive)
            {
                _loadingPulseActive = true;
                try
                {
                    Visual v = ElementCompositionPreview.GetElementVisual(_loadingSkeleton);
                    ScalarKeyFrameAnimation pulse = v.Compositor.CreateScalarKeyFrameAnimation();
                    pulse.InsertKeyFrame(0f, 0.38f);
                    pulse.InsertKeyFrame(0.5f, 0.85f);
                    pulse.InsertKeyFrame(1f, 0.38f);
                    pulse.Duration = TimeSpan.FromSeconds(1.3);
                    pulse.IterationBehavior = AnimationIterationBehavior.Forever;
                    v.StartAnimation("Opacity", pulse);
                }
                catch { }
            }
        }
        else
        {
            _loading.Opacity = 0;
            _loadingRing.IsActive = false;
            if (_loadingPulseActive)
            {
                _loadingPulseActive = false;
                try { ElementCompositionPreview.GetElementVisual(_loadingSkeleton).StopAnimation("Opacity"); } catch { }
            }
            _loading.Visibility = Visibility.Collapsed;
        }
    }

    public void Attach(AppearanceViewModel? viewModel)
    {
        ViewModel = viewModel;
        if (viewModel != null)
        {
            viewModel.PropertyChanged += OnViewModelChanged;
            viewModel.ActionPlayed += PlayAction;
        }
        Forget();
        _image.Opacity = 0;
        SetLoadingVisible(true);
        ApplyBackdrop();
        QueueRender(initial: true);
    }

    public void Detach()
    {
        Animate(false);
        SetLoadingVisible(false);
        if (ViewModel != null)
        {
            ViewModel.PropertyChanged -= OnViewModelChanged;
            ViewModel.ActionPlayed -= PlayAction;
        }
        ViewModel = null;
        Forget();
        NativePreviewRenderer.SetSceneDraft(("", ""));   // 画廊里同一编号的场景要按存档画
        NativePreviewRenderer.Release();
    }

    private void Forget()
    {
        _generation++;
        _rendering = _again = false;
        _frame = null;
        _spare = null;
    }

    private void OnViewModelChanged(object? sender, PropertyChangedEventArgs e)
    {
        switch (e.PropertyName)
        {
            case nameof(AppearanceViewModel.SelectedElementIndex) or nameof(AppearanceViewModel.PartColor)
                or nameof(AppearanceViewModel.PartShown) or nameof(AppearanceViewModel.PartName)
                or nameof(AppearanceViewModel.MaterialIndex) or nameof(AppearanceViewModel.NodeState):
                DrawMarks();
                return;
            case nameof(AppearanceViewModel.SelectedElement) when EditsComment != _withComment:
                break;   // 示例要加上或去掉文字注释
            // 只影响属性栏和结构列表；部件真的改了会另外通知 SceneDraft
            case nameof(AppearanceViewModel.SelectedElement) or nameof(AppearanceViewModel.Structure) or nameof(AppearanceViewModel.ElementNames)
                or nameof(AppearanceViewModel.StructureGroups) or nameof(AppearanceViewModel.GroupItems) or nameof(AppearanceViewModel.GroupIsEmpty) or nameof(AppearanceViewModel.CanReorderItems)
                or nameof(AppearanceViewModel.SelectedGroupIndex) or nameof(AppearanceViewModel.SelectedChildIndex)
                or nameof(AppearanceViewModel.ItemActive) or nameof(AppearanceViewModel.PagerDisabled) or nameof(AppearanceViewModel.Border) or nameof(AppearanceViewModel.ElementFields)
                or nameof(AppearanceViewModel.ShownPagerGap):
            case { } name when name.StartsWith("Part", StringComparison.Ordinal):
                return;
        }
        QueueRender();
    }

    private void ApplyBackdrop()
    {
        ElementTheme theme = ThemeBrushes.ThemeOf(this);
        var light = new SolidColorBrush(Color.FromArgb(0xFF, 0xE8, 0xE5, 0xDD));
        _surface.Background = _backdrop switch
        {
            1 => light,
            2 => new SolidColorBrush(Color.FromArgb(0xFF, 0x1A, 0x1A, 0x22)),
            _ => ThemeBrushes.IsDark(this)
                ? ThemeBrushes.Get("StudioCanvasCardBrush", theme)
                : light,
        };
        bool onLight = _backdrop == 1 || (_backdrop == 0 && !ThemeBrushes.IsDark(this));
        _dots.Fill = new SolidColorBrush(onLight ? Color.FromArgb(0x1C, 0, 0, 0) : Color.FromArgb(0x1E, 0xFF, 0xFF, 0xFF));
        _loadingSkeleton.Background = ThemeBrushes.Get("StudioBadgeBrush", theme);
        _loadingSkeleton.BorderBrush = ThemeBrushes.Get("StudioDividerBrush", theme);
        _loadingText.Foreground = ThemeBrushes.Get("TextFillColorSecondaryBrush", theme);
        DrawMarks();
    }

    private void LayDots(Size size)
    {
        var dots = new GeometryGroup();
        for (double y = DotStep / 2; y < size.Height + DotStep * 2; y += DotStep)
        {
            for (double x = DotStep / 2; x < size.Width + DotStep * 2; x += DotStep)
                dots.Children.Add(new EllipseGeometry { Center = new Point(x, y), RadiusX = 1, RadiusY = 1 });
        }
        _dots.Data = dots;
    }

    // ---------------------------------------------------------------- 出图

    private void QueueRender(bool initial = false)
    {
        if (_queued) return;
        _queued = true;
        DispatcherQueue.TryEnqueue(initial ? DispatcherQueuePriority.Low : DispatcherQueuePriority.Normal, () =>
        {
            _queued = false;
            Render();
        });
    }

    private uint _askedDpi;

    private bool _withComment;
    private bool EditsComment => ViewModel?.SelectedElement == CanvasElement.Comment;

    private uint WantedDpi => (uint)Math.Max(96, Math.Round(96.0 * (XamlRoot?.RasterizationScale ?? 1.0) * _view.RenderScale));

    private void Render()
    {
        if (ViewModel is not { } vm) return;
        if (_rendering)
        {
            _again = true;
            return;
        }
        uint dpi = _askedDpi = WantedDpi;
        string json = JsonSerializer.Serialize(AppearanceFormat.ToFlat(vm.ToSettings()));
        var request = new NativePreviewRequest(json, vm.UserDir, dpi, vm.SystemIsDark, vm.EffectivePageSize, vm.SceneDraft, _highlighted, _play, vm.StateHold, _withComment = EditsComment);
        _play = -1;
        byte[]? spare = _spare;
        _spare = null;
        _rendering = true;
        int generation = _generation;
        DispatcherQueue ui = DispatcherQueue;
        NativePreviewRenderer.Queue(request, spare, frame => ui.TryEnqueue(() =>
        {
            if (generation != _generation) return;
            _rendering = false;
            Show(frame);
            if (!_again) return;
            _again = false;
            Render();
        }));
    }

    private void Show(NativePreviewFrame? frame)
    {
        if (ViewModel is not { } vm) return;
        bool ok = frame is not null;
        SetLoadingVisible(false);
        _stage.Visibility = ok ? Visibility.Visible : Visibility.Collapsed;
        _unavailable.Visibility = ok ? Visibility.Collapsed : Visibility.Visible;
        if (!ok)
        {
            Animate(false);
            return;
        }

        vm.ShownPagerGap = frame!.PagerGap;
        bool firstFrame = _frame is null;
        _spare = _frame?.PbgraPixels;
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
        if (firstFrame) _image.Opacity = 1;

        var panel = new CanvasPanel(_frame.PanelX, _frame.PanelY, _frame.PanelWidth, _frame.PanelHeight, _frame.Dpi / 96.0, _frame.Reach);
        // 场景里没有卡片时，点候选的空白处仍然算点到背景；场景不画背景图片
        List<CanvasRegion> native = _frame.Regions.Where(r => r.Element != CanvasElement.Card || vm.HasItemBoard).Concat(vm.FrameBars(panel)).ToList();
        List<CanvasRegion> regions = CanvasHit.Compose(native, panel, vm.SceneActive && !vm.SceneFailed ? vm.Decor with { BackgroundPath = "" } : vm.Decor,
            _frame.Parts.Select(p => p with { Sparse = vm.IsSparsePart(p.Id) }).ToList());
        // 动画逐帧重画时位置通常不变，不必重排
        if (panel != _panel || !regions.SequenceEqual(_composed) || _image.Width != _frame.FullWidth * _unit)
        {
            _panel = panel;
            _composed = regions;
            Arrange();
        }
        vm.SceneFailed = _frame.SceneFailed;
        Animate(_frame.Animated || (vm.DecorationsEnabled && vm.BackgroundScroll));
    }

    /// <summary>会动的外观每秒画 60 张，与屏幕刷新同步。</summary>
    private void Animate(bool on)
    {
        if (on == _animating) return;
        _animating = on;
        if (on) CompositionTarget.Rendering += OnScreenFrame;
        else CompositionTarget.Rendering -= OnScreenFrame;
    }

    private void OnScreenFrame(object? sender, object e)
    {
        double now = ((RenderingEventArgs)e).RenderingTime.TotalMilliseconds;
        if (_rendering || now < _nextFrame - 4) return;   // 高刷新率的屏幕不必每次都画
        _nextFrame = Math.Max(_nextFrame + 1000.0 / 60, now);
        Render();
    }

    private void Arrange()
    {
        double w = _stage.ActualWidth, h = _stage.ActualHeight;
        if (_frame is not { } f || !(w > 0 && h > 0)) return;
        if (_dragging)
        {
            // 拖动部件时候选框不动，免得图随外扩边距来回跳
            _left = _panelAnchor.X - _panel.X * _unit;
            _top = _panelAnchor.Y - _panel.Y * _unit;
        }
        else
        {
            (_left, _top, _unit) = _view.Place(w, h, _panel, XamlRoot?.RasterizationScale ?? 1.0);
            if (WantedDpi != _askedDpi) QueueRender();   // 适合窗口时倍数跟着画布变，按新的倍数出图才清楚
        }
        _image.Width = f.FullWidth * _unit;
        _image.Height = f.FullHeight * _unit;
        Canvas.SetLeft(_image, _left);
        Canvas.SetTop(_image, _top);
        // 点阵跟着平移，看得出画布在动
        _dotsShift.X = (_view.OffsetX % DotStep) - DotStep;
        _dotsShift.Y = (_view.OffsetY % DotStep) - DotStep;
        _regions = _composed.Select(r => r.IsLight ? KeepVisible(r, w, h) : r).ToList();
        DrawMarks();
        if (_shownZoom != _view.Label) ZoomChanged?.Invoke(_shownZoom = _view.Label);
    }

    /// <summary>灯光标记的大小不随缩放变。灯常常在画布外面，标记停在最近的边上，仍然点得到。</summary>
    private CanvasRegion KeepVisible(CanvasRegion r, double w, double h)
    {
        double size = CanvasHit.LightRadius * 2 / _unit;
        r = r with { X = r.Part.X - size / 2, Y = r.Part.Y - size / 2, W = size, H = size };
        double Fit(double at, double size, double origin, double room) =>
            (Math.Clamp(origin + at * _unit, 4, Math.Max(4, room - 4 - size * _unit)) - origin) / _unit;
        return r with { X = Fit(r.X, r.W, _left, w), Y = Fit(r.Y, r.H, _top, h) };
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
        bool? now = vm.NodeState;
        if (_hover is { } hover && (hover.Target != vm.Selected || (hover.State != null && hover.State != now))) Outline(hover.Target, hover.State, selected: false);
        Outline(vm.Selected, now, selected: true);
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

    /// <summary>只框正在调的那种状态。</summary>
    private void Outline(CanvasTarget target, bool? state, bool selected)
    {
        Brush accent = ThemeBrushes.Get("AccentFillColorDefaultBrush", ThemeBrushes.ThemeOf(this));
        double opacity = selected ? 0.88 : 0.52;
        foreach (CanvasRegion r in _regions)
        {
            if (r.Target == target && (r.State == null || state == null || r.State == state)) AddCornerBrackets(r, accent, selected ? 1.5 : 1.15, opacity);
        }
    }

    /// <summary>外扩四角 L 形取景框，不遮挡元素自己的边缘、投影和光环的细线。</summary>
    private void AddCornerBrackets(CanvasRegion r, Brush stroke, double thickness, double opacity)
    {
        double pad = r.Element switch
        {
            CanvasElement.Panel or CanvasElement.Background => 7,
            CanvasElement.Highlight or CanvasElement.Card => 4,
            _ => 3,   // 文字之间挨得近
        };
        double w = r.W * _unit + pad * 2, h = r.H * _unit + pad * 2;
        double shortSide = Math.Min(w, h);
        double arm = Math.Min(Math.Clamp(shortSide * 0.22, 6, 11), shortSide * 0.35);   // 很小的元素也留出缺口
        var geo = new PathGeometry();
        void Corner(Point a, Point m, Point b)
        {
            var fig = new PathFigure { StartPoint = a, IsClosed = false };
            fig.Segments.Add(new LineSegment { Point = m });
            fig.Segments.Add(new LineSegment { Point = b });
            geo.Figures.Add(fig);
        }
        Corner(new Point(0, arm), new Point(0, 0), new Point(arm, 0));
        Corner(new Point(w - arm, 0), new Point(w, 0), new Point(w, arm));
        Corner(new Point(w, h - arm), new Point(w, h), new Point(w - arm, h));
        Corner(new Point(arm, h), new Point(0, h), new Point(0, h - arm));

        var path = new Microsoft.UI.Xaml.Shapes.Path
        {
            Width = w,
            Height = h,
            Data = geo,
            Stroke = stroke,
            StrokeThickness = thickness,
            StrokeStartLineCap = PenLineCap.Round,
            StrokeEndLineCap = PenLineCap.Round,
            StrokeLineJoin = PenLineJoin.Round,
            Opacity = opacity,
            // 光环的四角跟着它倾斜
            RenderTransformOrigin = new Point(0.5, 0.5),
            RenderTransform = new RotateTransform { Angle = r.Part.Tilt * 180 / Math.PI },
        };
        Canvas.SetLeft(path, _left + r.X * _unit - pad);
        Canvas.SetTop(path, _top + r.Y * _unit - pad);
        _marks.Children.Add(path);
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

    private bool? StateAt(Point p, CanvasTarget target)
    {
        Point px = ToPixels(p);
        return CanvasHit.State(_regions, px.X, px.Y, target, 3 / _unit);
    }

    private bool CanDrag(CanvasTarget t) => t.Element switch
    {
        CanvasElement.Widget => ViewModel?.DecorationEditable == true,
        CanvasElement.ScenePart => ViewModel?.SceneEditable == true,
        _ => AppearanceViewModel.CanOffset(t.Element) && ViewModel?.CanChangeTheme == true,
    };

    private void BeginDrag(CanvasTarget target, Point p, PointerRoutedEventArgs e)
    {
        _drag = _regions.Last(r => r.Target == target);
        Point px = ToPixels(p);
        // 灯光标记可能被挪到边上，仍按灯的真实位置算，拖起来不会跳
        _grab = target.Element == CanvasElement.ScenePart
            ? new Point(px.X - _drag.Part.X, px.Y - _drag.Part.Y)
            : new Point(px.X - _drag.X, px.Y - _drag.Y);
        // 文字按拖动的距离移动：每个候选都有一份，按下的是哪一份都一样
        if (AppearanceViewModel.CanOffset(target.Element))
        {
            double s = _panel.Scale;
            _grab = new Point(px.X - _panel.X - ViewModel!.Offset.X * s, px.Y - _panel.Y + ViewModel.Offset.Y * s);
        }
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
        if (ViewModel is not { } vm || _frame is null || _dragging || _panning) return;
        if (point.Properties.IsMiddleButtonPressed)
        {
            BeginPan(point.Position, e);
            e.Handled = true;
            return;
        }
        if (!point.Properties.IsLeftButtonPressed) return;
        Point p = point.Position;
        List<CanvasTarget> hits = HitsAt(p);
        bool samePlace = Math.Abs(p.X - _lastClick.X) < 4 && Math.Abs(p.Y - _lastClick.Y) < 4 &&
                         point.Timestamp - _lastClickTime < AgainMicroseconds;
        _lastClickTime = point.Timestamp;
        _lastClick = p;
        e.Handled = true;
        Focus(FocusState.Pointer);   // 从名称框里出来，Delete 等快捷键才会作用在选中的部件上

        CanvasTarget next = CanvasHit.Pick(hits, vm.Selected, samePlace);
        _clickTarget = null;
        if (CanDrag(vm.Selected) && hits.Contains(vm.Selected))
        {
            // 已选中的优先拖，即使上面盖着别的；没有拖动就当作点选，松开时再换
            _clickTarget = next;
            BeginDrag(vm.Selected, p, e);
            return;
        }
        vm.Select(next, StateAt(p, next));
        // 垫在后面的光晕比候选框还大，文字占满了候选框：第一下只选中，免得想平移画布却拖走了它
        if (!samePlace && CanDrag(next) && !AppearanceViewModel.CanOffset(next.Element) && !_regions.Any(r => r.Target == next && r.Part.Behind && r.Part.Id.Kind == ScenePartKind.Halo)) BeginDrag(next, p, e);
        else BeginPan(p, e);   // 拖不动的地方，拖动就是平移画布
    }

    /// <summary>右键先选中点到的元素，再弹出它的菜单；点在已选中的元素上就不换。</summary>
    private void Stage_RightTapped(object sender, RightTappedRoutedEventArgs e)
    {
        if (ViewModel is not { } vm || _frame is null || _dragging || _panning) return;
        Point p = e.GetPosition(_stage);
        List<CanvasTarget> hits = HitsAt(p);
        CanvasTarget target = hits.Contains(vm.Selected) ? vm.Selected : CanvasHit.Pick(hits, vm.Selected, false);
        vm.Select(target, StateAt(p, target));
        e.Handled = true;
        Focus(FocusState.Pointer);
        LayerMenu.Create(vm, vm.Selected)?.ShowAt(_stage, p);
    }

    private void BeginPan(Point p, PointerRoutedEventArgs e)
    {
        _panFrom = _lastClick = p;
        _panning = _stage.CapturePointer(e.Pointer);
    }

    private void Stage_PointerWheelChanged(object sender, PointerRoutedEventArgs e)
    {
        PointerPoint point = e.GetCurrentPoint(_stage);
        if (_frame is null || _dragging || _panning) return;
        int delta = point.Properties.MouseWheelDelta;
        bool ctrl = e.KeyModifiers.HasFlag(Windows.System.VirtualKeyModifiers.Control);
        if (point.PointerDeviceType == PointerDeviceType.Touchpad && !ctrl)
        {
            if (point.Properties.IsHorizontalMouseWheel) _view.PanBy(-delta / 2.0, 0);
            else _view.PanBy(0, delta / 2.0);
        }
        else
        {
            _view.ZoomBy(Math.Pow(1.15, delta / 120.0), point.Position.X - _stage.ActualWidth / 2, point.Position.Y - _stage.ActualHeight / 2);
        }
        _lastClick = new Point(-100, -100);
        ViewChanged();
        e.Handled = true;
    }

    private void Stage_PointerMoved(object sender, PointerRoutedEventArgs e)
    {
        Point p = e.GetCurrentPoint(_stage).Position;
        if (_panning)
        {
            if (Math.Abs(p.X - _lastClick.X) < 4 && Math.Abs(p.Y - _lastClick.Y) < 4) return;
            _lastClick = new Point(-100, -100);
            _view.PanBy(p.X - _panFrom.X, p.Y - _panFrom.Y);
            _panFrom = p;
            Arrange();
            e.Handled = true;
            return;
        }
        if (!_dragging)
        {
            CanvasTarget over = HitsAt(p)[0];
            SetHover((over, StateAt(p, over)));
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
        else if (AppearanceViewModel.CanOffset(_drag.Element))
        {
            ViewModel?.MoveOffset(x / s, -y / s);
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
        if (_panning)
        {
            _panning = false;
            _stage.ReleasePointerCapture(e.Pointer);
        }
        if (!_dragging)
        {
            return;
        }
        CanvasTarget? click = _clickTarget;
        _stage.ReleasePointerCapture(e.Pointer);
        EndDrag();
        if (click is { } target) ViewModel?.Select(target, StateAt(_lastClick, target));
        e.Handled = true;
    }

    private void EndDrag()
    {
        _panning = false;
        if (!_dragging)
        {
            return;
        }
        _dragging = false;
        _clickTarget = null;
        Arrange();
    }

    private void SetHover((CanvasTarget Target, bool? State)? over)
    {
        if (over == _hover) return;
        _hover = over;
        ProtectedCursor = InputSystemCursor.Create(over?.Target.Element switch
        {
            CanvasElement.Widget or CanvasElement.ScenePart => InputSystemCursorShape.SizeAll,
            null or CanvasElement.Overall => InputSystemCursorShape.Arrow,
            _ => InputSystemCursorShape.Hand,
        });
        DrawMarks();
    }
}
