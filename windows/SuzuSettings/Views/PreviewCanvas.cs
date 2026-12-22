using System.ComponentModel;
using System.Numerics;
using System.Runtime.InteropServices.WindowsRuntime;
using System.Text.Json;
using Microsoft.UI.Composition;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Input;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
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
    private readonly Canvas _overlay = new();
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

    // 跟随选中元素的浮动快捷工具栏（画在画布内，不用独立弹窗）
    private readonly Border _floatingBar = new()
    {
        CornerRadius = new CornerRadius(8),
        BorderThickness = new Thickness(1),
        Padding = new Thickness(8, 3, 4, 3),
        Visibility = Visibility.Collapsed,
        Translation = new Vector3(0, 0, 24),
        Shadow = new ThemeShadow(),
    };
    private readonly TextBlock _floatLabel = new()
    {
        FontSize = 11.5,
        FontWeight = Microsoft.UI.Text.FontWeights.SemiBold,
        VerticalAlignment = VerticalAlignment.Center,
        MaxWidth = 96,
        TextTrimming = TextTrimming.CharacterEllipsis,
    };
    private readonly Border _floatSep = new()
    {
        Width = 1,
        Height = 14,
        Margin = new Thickness(4, 0, 2, 0),
        VerticalAlignment = VerticalAlignment.Center,
    };
    private readonly Border _floatColorDot = new()
    {
        Width = 14,
        Height = 14,
        CornerRadius = new CornerRadius(7),
        BorderThickness = new Thickness(1),
    };
    private readonly ColorPicker _floatPicker = new()
    {
        IsAlphaEnabled = true,
        IsAlphaTextInputVisible = true,
        IsMoreButtonVisible = false,
        IsColorSliderVisible = true,
        IsHexInputVisible = true,
    };
    private readonly Button _floatColorBtn = new()
    {
        Padding = new Thickness(6, 5, 6, 5),
        MinWidth = 0,
        MinHeight = 0,
        Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent),
        BorderThickness = new Thickness(0),
    };
    private readonly DropDownButton _floatMatBtn = new()
    {
        Padding = new Thickness(7, 3, 6, 3),
        MinHeight = 0,
        FontSize = 11.5,
        Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent),
        BorderThickness = new Thickness(0),
    };
    private readonly MenuFlyout _floatMatFlyout = new();
    private readonly FontIcon _floatEyeIcon = new() { Glyph = "\uE7B3", FontSize = 13 };
    private readonly Button _floatEyeBtn = new()
    {
        Padding = new Thickness(6, 5, 6, 5),
        MinWidth = 0,
        MinHeight = 0,
        Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent),
        BorderThickness = new Thickness(0),
    };
    private readonly Button _floatDupBtn = new()
    {
        Content = new FontIcon { Glyph = "\uE8C8", FontSize = 13 },
        Padding = new Thickness(6, 5, 6, 5),
        MinWidth = 0,
        MinHeight = 0,
        Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent),
        BorderThickness = new Thickness(0),
    };
    private readonly Button _floatDelBtn = new()
    {
        Content = new FontIcon { Glyph = "\uE74D", FontSize = 13 },
        Padding = new Thickness(6, 5, 6, 5),
        MinWidth = 0,
        MinHeight = 0,
        Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent),
        BorderThickness = new Thickness(0),
    };
    private bool _floatSyncingColor;
    private string? _floatColorKey;
    private bool _loadingPulseActive;

    private WriteableBitmap? _bitmap;
    private NativePreviewFrame? _frame;
    private CanvasPanel _panel;
    private List<CanvasRegion> _composed = new();   // 引擎给的原样
    private List<CanvasRegion> _regions = new();    // 画布外的灯光标记挪到边上之后的
    private DispatcherQueueTimer? _timer;
    private bool _queued;
    private bool _rendering, _again;   // 后台正在画一张；画的时候又变了，画完再画最新的
    private int _generation;           // 换了外观或离开页面后，迟到的图不再显示
    private byte[]? _spare;            // 上上张图的像素，留给下一张用
    private bool _animated;
    private readonly CanvasView _view = new();
    private readonly TranslateTransform _dotsShift = new();
    private double _shownZoom;
    private int _backdrop;

    // 预览图在画布上的位置：左上角，和每像素多少 DIP
    private double _left, _top, _unit = 1;

    private CanvasTarget? _hover;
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
        BuildFloatingBar();
        _overlay.Children.Add(_floatingBar);

        var grid = new Grid();
        grid.Children.Add(_stage);
        grid.Children.Add(_loading);
        grid.Children.Add(_unavailable);
        grid.Children.Add(_overlay);
        _surface.Child = grid;
        Content = _surface;
        AutomationProperties.SetName(this, "候选框画布");
        IsTabStop = true;
        UseSystemFocusVisuals = true;

        _stage.SizeChanged += (_, e) =>
        {
            var clip = new RectangleGeometry { Rect = new Rect(0, 0, e.NewSize.Width, e.NewSize.Height) };
            _stage.Clip = clip;
            _overlay.Clip = new RectangleGeometry { Rect = new Rect(0, 0, e.NewSize.Width, e.NewSize.Height) };
            LayDots(e.NewSize);
            Arrange();
        };
        _stage.PointerPressed += Stage_PointerPressed;
        _stage.PointerMoved += Stage_PointerMoved;
        _stage.PointerReleased += Stage_PointerReleased;
        _stage.PointerWheelChanged += Stage_PointerWheelChanged;
        _stage.PointerCaptureLost += (_, _) => EndDrag();
        _stage.PointerExited += (_, _) => SetHover(null);
        ActualThemeChanged += (_, _) => ApplyBackdrop();
        ApplyBackdrop();
    }

    public AppearanceViewModel? ViewModel { get; private set; }

    /// <summary>缩放倍数变了，工具栏上的数字跟着更新。</summary>
    public event Action<double>? ZoomChanged;

    /// <summary>缩到刚好放下整个画面。</summary>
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

    private void BuildFloatingBar()
    {
        var colorFlyout = new Flyout { Content = _floatPicker, Placement = FlyoutPlacementMode.Bottom };
        colorFlyout.Opening += (_, _) =>
        {
            _floatSyncingColor = true;
            _floatPicker.Color = UiConverters.HexColor(CurrentFloatColorHex());
            _floatSyncingColor = false;
        };
        _floatPicker.ColorChanged += (_, e) =>
        {
            if (_floatSyncingColor || ViewModel is not { } vm) return;
            string hex = UiConverters.ColorToHex(e.NewColor);
            if (vm.SelectedElement == CanvasElement.ScenePart) vm.SetPartColor(hex);
            else if (_floatColorKey is { } key) vm.SetColor(key, hex);
            _floatColorDot.Background = UiConverters.HexBrush(hex);
        };
        _floatColorBtn.Content = _floatColorDot;
        _floatColorBtn.Flyout = colorFlyout;
        AutomationProperties.SetName(_floatColorBtn, "快捷换色");
        ToolTipService.SetToolTip(_floatColorBtn, "快捷换色");

        _floatMatBtn.Flyout = _floatMatFlyout;
        AutomationProperties.SetName(_floatMatBtn, "快捷换材质");
        ToolTipService.SetToolTip(_floatMatBtn, "快捷换材质");

        _floatEyeBtn.Content = _floatEyeIcon;
        _floatEyeBtn.Click += (_, _) =>
        {
            if (ViewModel is { SelectedElement: CanvasElement.ScenePart } vm)
            {
                vm.PartShown = !vm.PartShown;
                UpdateFloatingBar();
            }
        };
        AutomationProperties.SetName(_floatEyeBtn, "显示或隐藏部件");
        ToolTipService.SetToolTip(_floatEyeBtn, "显示/隐藏");

        _floatDupBtn.Click += (_, _) => ViewModel?.DuplicatePart();
        AutomationProperties.SetName(_floatDupBtn, "复制部件");
        ToolTipService.SetToolTip(_floatDupBtn, "复制（Ctrl+D）");

        _floatDelBtn.Click += (_, _) => ViewModel?.DeletePart();
        AutomationProperties.SetName(_floatDelBtn, "删除部件");
        ToolTipService.SetToolTip(_floatDelBtn, "删除（Delete）");

        var bar = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 2, VerticalAlignment = VerticalAlignment.Center };
        bar.Children.Add(_floatLabel);
        bar.Children.Add(_floatSep);
        bar.Children.Add(_floatColorBtn);
        bar.Children.Add(_floatMatBtn);
        bar.Children.Add(_floatEyeBtn);
        bar.Children.Add(_floatDupBtn);
        bar.Children.Add(_floatDelBtn);
        _floatingBar.Child = bar;
    }

    public void Attach(AppearanceViewModel? viewModel)
    {
        ViewModel = viewModel;
        if (viewModel != null) viewModel.PropertyChanged += OnViewModelChanged;
        Forget();
        _image.Opacity = 0;
        SetLoadingVisible(true);
        ApplyBackdrop();
        QueueRender(initial: true);
    }

    public void Detach()
    {
        _timer?.Stop();
        SetLoadingVisible(false);
        _floatingBar.Visibility = Visibility.Collapsed;
        if (ViewModel != null) ViewModel.PropertyChanged -= OnViewModelChanged;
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
                or nameof(AppearanceViewModel.MaterialIndex):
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
        _floatingBar.Background = ThemeBrushes.Get("StudioHudBrush", theme);
        _floatingBar.BorderBrush = ThemeBrushes.Get("StudioHudStrokeBrush", theme);
        _floatSep.Background = ThemeBrushes.Get("StudioDividerBrush", theme);
        _floatColorDot.BorderBrush = ThemeBrushes.Get("StudioHudStrokeBrush", theme);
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

    private void Render()
    {
        if (ViewModel is not { } vm) return;
        if (_rendering)
        {
            _again = true;
            return;
        }
        double scale = Math.Max(0.1, (XamlRoot?.RasterizationScale ?? 1.0) * _view.RenderScale);
        uint dpi = (uint)Math.Max(96, Math.Round(96.0 * scale));
        string json = JsonSerializer.Serialize(AppearanceFormat.ToFlat(vm.ToSettings()));
        var request = new NativePreviewRequest(json, vm.UserDir, dpi, vm.SystemIsDark, vm.EffectivePageSize, vm.SceneDraft);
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
            _floatingBar.Visibility = Visibility.Collapsed;
            _timer?.Stop();
            return;
        }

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

        var panel = new CanvasPanel(_frame.PanelX, _frame.PanelY, _frame.PanelWidth, _frame.PanelHeight, _frame.Dpi / 96.0);
        List<CanvasRegion> regions = CanvasHit.Compose(_frame.Regions, panel, vm.Decor,
            _frame.Parts.Select(p => p with { Sparse = vm.IsSparsePart(p.Id) }).ToList());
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
            _timer.Tick += (_, _) => { if (!_rendering) Render(); };
        }
        if (!_timer.IsRunning) _timer.Start();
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
            (_left, _top, _unit) = _view.Place(w, h, f.FullWidth, f.FullHeight, _panel, XamlRoot?.RasterizationScale ?? 1.0);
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
        if (_shownZoom != _view.Zoom) ZoomChanged?.Invoke(_shownZoom = _view.Zoom);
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
        if (_hover is { } hover && hover != vm.Selected) Outline(hover, 1, 0.65);
        Outline(vm.Selected, 2, 1);
        UpdateFloatingBar();
    }

    private string CurrentFloatColorHex()
    {
        if (ViewModel is not { } vm) return "#FFFFFF";
        return vm.SelectedElement switch
        {
            CanvasElement.ScenePart => vm.PartColor,
            CanvasElement.Panel => vm.DisplayColors.PanelBackground,
            CanvasElement.Highlight => vm.DisplayColors.HighlightBackground,
            CanvasElement.Text => vm.DisplayColors.Text,
            CanvasElement.HighlightText => vm.DisplayColors.HighlightText,
            CanvasElement.Label => vm.DisplayColors.Label,
            CanvasElement.Comment => vm.DisplayColors.Comment,
            CanvasElement.AiBadge => vm.AiBadgeDisplayColor,
            CanvasElement.Pager => vm.PagerDisplayColor,
            _ => "#FFFFFF",
        };
    }

    /// <summary>在画布内为当前选中元素显示跟随浮动快捷栏（换色、换材质、显隐、复制、删除）。</summary>
    private void UpdateFloatingBar()
    {
        if (_frame is null || ViewModel is not { } vm || _dragging || _panning || !vm.CanChangeTheme ||
            vm.SelectedElement is CanvasElement.Overall or CanvasElement.Scene or CanvasElement.Decor)
        {
            _floatingBar.Visibility = Visibility.Collapsed;
            return;
        }

        double minX = double.PositiveInfinity, minY = double.PositiveInfinity;
        double maxX = double.NegativeInfinity, maxY = double.NegativeInfinity;
        foreach (CanvasRegion r in _regions)
        {
            if (r.Target != vm.Selected) continue;
            minX = Math.Min(minX, _left + r.X * _unit);
            minY = Math.Min(minY, _top + r.Y * _unit);
            maxX = Math.Max(maxX, _left + (r.X + r.W) * _unit);
            maxY = Math.Max(maxY, _top + (r.Y + r.H) * _unit);
        }
        if (double.IsInfinity(minX))
        {
            _floatingBar.Visibility = Visibility.Collapsed;
            return;
        }

        _floatColorKey = vm.SelectedElement switch
        {
            CanvasElement.Panel => "panel_bg",
            CanvasElement.Highlight => "highlight_bg",
            CanvasElement.Text => "text",
            CanvasElement.HighlightText => "highlight_text",
            CanvasElement.Label => "label",
            CanvasElement.Comment => "comment",
            CanvasElement.AiBadge => "color_ai_badge",
            CanvasElement.Pager => "color_pager",
            _ => null,
        };

        bool isPart = vm.SelectedElement == CanvasElement.ScenePart && vm.SceneEditable;
        bool showColor = (isPart && vm.PartKind is ScenePartKind.Light or ScenePartKind.Ring or ScenePartKind.Halo)
            || (_floatColorKey != null && (vm.SelectedElement != CanvasElement.AiBadge || vm.ShowAiBadge));
        bool showMat = vm.SelectedElement is CanvasElement.Panel or CanvasElement.Highlight && vm.MaterialShown && vm.MaterialEditable;

        if (!showColor && !showMat && !isPart)
        {
            _floatingBar.Visibility = Visibility.Collapsed;
            return;
        }

        int idx = vm.SelectedElementIndex;
        _floatLabel.Text = isPart
            ? (string.IsNullOrWhiteSpace(vm.PartName) ? "场景部件" : vm.PartName)
            : (idx >= 0 && idx < vm.ElementNames.Count ? vm.ElementNames[idx] : "");

        _floatColorBtn.Visibility = showColor ? Visibility.Visible : Visibility.Collapsed;
        if (showColor) _floatColorDot.Background = UiConverters.HexBrush(CurrentFloatColorHex());

        _floatMatBtn.Visibility = showMat ? Visibility.Visible : Visibility.Collapsed;
        if (showMat)
        {
            int mi = vm.MaterialIndex;
            _floatMatBtn.Content = mi >= 0 && mi < vm.MaterialChoices.Count ? vm.MaterialChoices[mi] : "材质";
            _floatMatFlyout.Items.Clear();
            // 最后一项是“自定义”，只用于显示，不放进快捷菜单
            for (int i = 0; i < vm.MaterialChoices.Count - 1; i++)
            {
                int presetIdx = i;
                var item = new MenuFlyoutItem { Text = vm.MaterialChoices[i] };
                item.Click += (_, _) =>
                {
                    if (ViewModel is { } cur && cur.MaterialIndex != presetIdx) cur.MaterialIndex = presetIdx;
                };
                _floatMatFlyout.Items.Add(item);
            }
        }

        _floatEyeBtn.Visibility = isPart ? Visibility.Visible : Visibility.Collapsed;
        _floatDupBtn.Visibility = isPart ? Visibility.Visible : Visibility.Collapsed;
        _floatDelBtn.Visibility = isPart ? Visibility.Visible : Visibility.Collapsed;
        if (isPart) _floatEyeIcon.Glyph = vm.PartShown ? "\uE7B3" : "\uED1A";

        _floatingBar.Visibility = Visibility.Visible;
        _floatingBar.Measure(new Size(double.PositiveInfinity, double.PositiveInfinity));
        double bw = Math.Max(80, _floatingBar.DesiredSize.Width);
        double bh = Math.Max(30, _floatingBar.DesiredSize.Height);
        double stageW = _stage.ActualWidth, stageH = _stage.ActualHeight;
        if (!(stageW > 0 && stageH > 0)) return;

        double top = minY - bh - 12;
        if (top < 50) top = maxY + 12;
        top = Math.Clamp(top, 50, Math.Max(50, stageH - bh - 30));
        double left = Math.Clamp((minX + maxX - bw) / 2, 10, Math.Max(10, stageW - bw - 10));
        Canvas.SetLeft(_floatingBar, left);
        Canvas.SetTop(_floatingBar, top);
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
            if (r.Part.Id.Kind == ScenePartKind.Ring)
            {
                RingMark(r, accent, opacity, handles: thickness > 1);
                continue;
            }
            // 底下垫一圈半透明黑，浅色和同色的候选框上也看得清
            AddOutline(r, new SolidColorBrush(Color.FromArgb(0x60, 0, 0, 0)), thickness + 2, 1, opacity);
            AddOutline(r, accent, thickness, 0, opacity);
        }
    }

    /// <summary>光环本身就是一条细线，实线框会把它盖住，看不出颜色和粗细的变化：只画稀疏的虚线和四个端点。</summary>
    private void RingMark(CanvasRegion r, Brush accent, double opacity, bool handles)
    {
        double w = r.W * _unit, h = r.H * _unit, cx = _left + (r.X + r.W / 2) * _unit, cy = _top + (r.Y + r.H / 2) * _unit;
        var path = new Ellipse
        {
            Width = w,
            Height = h,
            Stroke = accent,
            StrokeThickness = 1,
            StrokeDashArray = new DoubleCollection { 2, 6 },
            Opacity = opacity,
            RenderTransformOrigin = new Point(0.5, 0.5),
            RenderTransform = new RotateTransform { Angle = r.Part.Tilt * 180 / Math.PI },
        };
        Canvas.SetLeft(path, cx - w / 2);
        Canvas.SetTop(path, cy - h / 2);
        _marks.Children.Add(path);
        if (!handles) return;
        double c = Math.Cos(r.Part.Tilt), s = Math.Sin(r.Part.Tilt);
        foreach (var (x, y) in new[] { (w / 2, 0.0), (-w / 2, 0.0), (0.0, h / 2), (0.0, -h / 2) })
        {
            var dot = new Rectangle { Width = 8, Height = 8, RadiusX = 2, RadiusY = 2, Fill = accent, Stroke = new SolidColorBrush(Microsoft.UI.Colors.White), StrokeThickness = 1 };
            Canvas.SetLeft(dot, cx + x * c - y * s - 4);
            Canvas.SetTop(dot, cy + x * s + y * c - 4);
            _marks.Children.Add(dot);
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
        if (_dragging) _floatingBar.Visibility = Visibility.Collapsed;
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
        vm.Select(next);
        // 垫在后面的光晕比候选框还大，第一下只选中，免得想点空白却拖走了它
        if (!samePlace && CanDrag(next) && !_regions.Any(r => r.Target == next && r.Part.Behind)) BeginDrag(next, p, e);
        else BeginPan(p, e);   // 拖不动的地方，拖动就是平移画布
    }

    private void BeginPan(Point p, PointerRoutedEventArgs e)
    {
        _panFrom = _lastClick = p;
        _panning = _stage.CapturePointer(e.Pointer);
        if (_panning) _floatingBar.Visibility = Visibility.Collapsed;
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
        bool wasPanning = _panning;
        if (_panning)
        {
            _panning = false;
            _stage.ReleasePointerCapture(e.Pointer);
        }
        if (!_dragging)
        {
            if (wasPanning) UpdateFloatingBar();
            return;
        }
        CanvasTarget? click = _clickTarget;
        _stage.ReleasePointerCapture(e.Pointer);
        EndDrag();
        if (click is { } target) ViewModel?.Select(target);
        e.Handled = true;
    }

    private void EndDrag()
    {
        bool wasActive = _panning || _dragging;
        _panning = false;
        if (!_dragging)
        {
            if (wasActive) UpdateFloatingBar();
            return;
        }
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
