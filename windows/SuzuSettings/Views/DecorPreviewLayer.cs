using System.Diagnostics;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Input;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using Microsoft.UI.Xaml.Shapes;
using SuzuSettings.Models;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Views;

/// <summary>
/// 设置页预览里的个性装饰，坐标原点是候选框左上角。分两层：
/// <see cref="Overlay"/> 为 false 时是背景图片和蒙版（放在候选框里面、文字下面，裁在框内）；
/// 为 true 时是边缘装饰和挂件（放在候选框上面，可以画到框外）。排布照候选框（见 <see cref="DecorGeometry"/>）。
/// 框的大小由 <see cref="BoxWidth"/>、<see cref="BoxHeight"/> 给出，页面在候选框 SizeChanged 时更新。
/// </summary>
public sealed class DecorPreviewLayer : Canvas
{
    public static readonly DependencyProperty DecorProperty = DependencyProperty.Register(
        nameof(Decor), typeof(DecorPreview), typeof(DecorPreviewLayer),
        new PropertyMetadata(DecorPreview.None, (d, _) => ((DecorPreviewLayer)d).Rebuild()));

    public static readonly DependencyProperty OverlayProperty = DependencyProperty.Register(
        nameof(Overlay), typeof(bool), typeof(DecorPreviewLayer), new PropertyMetadata(false, (d, _) => ((DecorPreviewLayer)d).Rebuild()));

    private double _boxW, _boxH;
    private Image? _widget;
    private Windows.Foundation.Point _dragStart;
    private double _dragLeft, _dragTop;
    private bool _dragging;

    // 预览动效：APNG 逐帧播放 + 背景自动滚动。共用单调时钟，候选框尺寸微调重建时无缝衔接、不跳帧不回零。
    private static readonly long s_clockEpoch = Stopwatch.GetTimestamp();
    private CancellationTokenSource? _animCts;
    private readonly List<DispatcherQueueTimer> _apngTimers = [];
    private DispatcherQueueTimer? _scrollTimer;
    private TranslateTransform? _scrollTransform;
    private double _scrollTileW;
    private double _scrollSpeed;
    private Rectangle? _maskRect;
    private string _builtKey = "";

    private static double NowSeconds() => (double)(Stopwatch.GetTimestamp() - s_clockEpoch) / Stopwatch.Frequency;

    public DecorPreviewLayer()
    {
        IsHitTestVisible = false;
        Unloaded += (_, _) => StopAnimations();
    }

    public DecorPreview Decor
    {
        get => (DecorPreview)GetValue(DecorProperty);
        set => SetValue(DecorProperty, value);
    }

    public bool Overlay
    {
        get => (bool)GetValue(OverlayProperty);
        set => SetValue(OverlayProperty, value);
    }

    /// <summary>拖动挂件松手：挂件左边位置、挂件宽、框宽、底边高出框上边的距离。由页面转给视图模型。</summary>
    public event Action<double, double, double, double>? WidgetMoved;

    /// <summary>候选框的大小变了（页面在候选框 SizeChanged 里调用）。</summary>
    public void SetBox(double width, double height)
    {
        if (Math.Abs(width - _boxW) < 0.5 && Math.Abs(height - _boxH) < 0.5) return;
        _boxW = width;
        _boxH = height;
        Rebuild();
    }

    private void Rebuild()
    {
        DecorPreview d = Decor ?? DecorPreview.None;
        if (!d.Enabled || !(_boxW > 0 && _boxH > 0))
        {
            StopAnimations();
            Children.Clear();
            _widget = null;
            _maskRect = null;
            _dragging = false;
            Clip = null;
            IsHitTestVisible = false;
            _builtKey = "";
            return;
        }

        // 只在影响本层的图片/几何参数真正变化时重建，避免拖动蒙版滑块或修改无关项时反复清空导致闪烁。
        string key = BuildLayerKey(d);
        if (key == _builtKey && _builtKey.Length > 0)
        {
            if (!Overlay)
            {
                _scrollSpeed = d.BackgroundScrollSpeed;
                UpdateMask(d);
            }
            return;
        }

        StopAnimations();
        Children.Clear();
        _widget = null;
        _maskRect = null;
        _dragging = false;
        Clip = null;
        IsHitTestVisible = false;
        _builtKey = key;
        _animCts = new CancellationTokenSource();
        if (Overlay)
        {
            BuildFrame(d);
            BuildWidget(d);
        }
        else
        {
            BuildBackground(d);
        }
    }

    private string BuildLayerKey(DecorPreview d)
    {
        if (!Overlay)
        {
            return $"bg|{_boxW:F1}|{_boxH:F1}|{d.BackgroundPath}|{d.BackgroundSize?.Width}x{d.BackgroundSize?.Height}|{d.BackgroundFit}|{d.BackgroundAlign:F3}|{d.BackgroundRepeat}|{d.BackgroundScroll}|{d.BackgroundPixelated}";
        }
        string pieces = string.Join(";", d.Pieces.Select(p => $"{p.Piece}:{p.ImagePath}:{p.Width:F1}x{p.Height:F1}:{p.OffsetX:F1},{p.OffsetY:F1}:{p.Stretch}:{p.Pixelated}"));
        return $"ov|{_boxW:F1}|{_boxH:F1}|{d.FramePath}|{d.FrameSize?.Width}x{d.FrameSize?.Height}|{d.FrameScale:F3}|{d.SliceTop},{d.SliceRight},{d.SliceBottom},{d.SliceLeft}|{d.FrameStretch}|{d.FramePixelated}|{pieces}|{d.WidgetPath}|{d.WidgetWidth:F1}x{d.WidgetHeight:F1}|{d.WidgetAnchor:F3}|{d.WidgetX:F1},{d.WidgetY:F1}|{d.WidgetPixelated}|{d.WidgetFlipped}";
    }

    private void UpdateMask(DecorPreview d)
    {
        if (d.MaskOpacity > 0)
        {
            if (_maskRect == null)
            {
                _maskRect = new Rectangle { Width = _boxW, Height = _boxH, IsHitTestVisible = false };
                Children.Add(_maskRect);
            }
            _maskRect.Width = _boxW;
            _maskRect.Height = _boxH;
            _maskRect.Fill = UiConverters.HexBrushWithOpacity(d.MaskColor, d.MaskOpacity);
            _maskRect.Visibility = Visibility.Visible;
        }
        else if (_maskRect != null)
        {
            _maskRect.Visibility = Visibility.Collapsed;
        }
    }

    private void StopAnimations()
    {
        _animCts?.Cancel();
        _animCts?.Dispose();
        _animCts = null;
        foreach (DispatcherQueueTimer t in _apngTimers) t.Stop();
        _apngTimers.Clear();
        _scrollTimer?.Stop();
        _scrollTimer = null;
        _scrollTransform = null;
    }

    // ---------------------------------------------------------------- 背景

    private void BuildBackground(DecorPreview d)
    {
        // 裁在候选框里。圆角由外面候选框的 Border 裁掉。
        Clip = new RectangleGeometry { Rect = new Windows.Foundation.Rect(0, 0, _boxW, _boxH) };
        if (d.HasBackground && d.BackgroundSize is { } size)
        {
            bool scroll = d.BackgroundFit == "height" && d.BackgroundScroll;
            IReadOnlyList<DecorRect> tiles = DecorGeometry.BackgroundTiles(_boxW, _boxH, size.Width, size.Height,
                d.BackgroundFit, d.BackgroundAlign, d.BackgroundRepeat, scroll, d.BackgroundPixelated);
            var bgImages = new List<Image>(tiles.Count);
            if (scroll && tiles.Count > 0 && tiles[0].W > 0)
            {
                var track = new Canvas { IsHitTestVisible = false };
                var transform = new TranslateTransform();
                track.RenderTransform = transform;
                foreach (DecorRect r in tiles)
                {
                    Image img = MakeImage(d.BackgroundPath);
                    img.Width = r.W;
                    img.Height = r.H;
                    SetLeft(img, r.X);
                    SetTop(img, r.Y);
                    track.Children.Add(img);
                    bgImages.Add(img);
                }
                Children.Add(track);
                StartBackgroundScroll(transform, tiles[0].W, d.BackgroundScrollSpeed);
            }
            else
            {
                foreach (DecorRect r in tiles)
                {
                    Image img = MakeImage(d.BackgroundPath);
                    Place(img, r);
                    bgImages.Add(img);
                }
            }
            AttachApng(d.BackgroundPath, bgImages);
        }
        UpdateMask(d);
    }

    private void StartBackgroundScroll(TranslateTransform transform, double tileW, double speed)
    {
        if (!(tileW > 0) || !(speed > 0)) return;
        _scrollTransform = transform;
        _scrollTileW = tileW;
        _scrollSpeed = speed;
        _scrollTransform.X = -((NowSeconds() * _scrollSpeed) % _scrollTileW);
        DispatcherQueueTimer timer = DispatcherQueue.CreateTimer();
        timer.Interval = TimeSpan.FromMilliseconds(16);
        timer.Tick += (_, _) =>
        {
            if (_scrollTransform == null || !(_scrollTileW > 0)) return;
            _scrollTransform.X = -((NowSeconds() * _scrollSpeed) % _scrollTileW);
        };
        timer.Start();
        _scrollTimer = timer;
    }

    private void AttachApng(string path, IReadOnlyList<Image> targets)
    {
        if (targets.Count == 0 || !ApngFrames.IsApngFile(path)) return;
        CancellationTokenSource? cts = _animCts;
        if (cts == null) return;
        if (ApngFrames.TryGetCached(path) is { } cached)
        {
            StartApngPlayback(cached, targets, cts.Token);
            return;
        }
        _ = StartApngAsync(path, targets, cts.Token);
    }

    private async Task StartApngAsync(string path, IReadOnlyList<Image> targets, CancellationToken ct)
    {
        ApngFrames? apng;
        try
        {
            apng = await ApngFrames.LoadAsync(path, ct);
        }
        catch (OperationCanceledException)
        {
            return;
        }
        if (ct.IsCancellationRequested || apng == null || apng.Frames.Count < 2) return;
        StartApngPlayback(apng, targets, ct);
    }

    private void StartApngPlayback(ApngFrames apng, IReadOnlyList<Image> targets, CancellationToken ct)
    {
        ImageSource first = apng.FrameAt(NowSeconds(), out TimeSpan next);
        foreach (Image img in targets) img.Source = first;

        DispatcherQueueTimer timer = DispatcherQueue.CreateTimer();
        timer.IsRepeating = false;
        timer.Interval = next;
        timer.Tick += (_, _) =>
        {
            if (ct.IsCancellationRequested) return;
            ImageSource frame = apng.FrameAt(NowSeconds(), out TimeSpan delay);
            foreach (Image img in targets) img.Source = frame;
            timer.Interval = delay;
            timer.Start();
        };
        _apngTimers.Add(timer);
        timer.Start();
    }

    // ---------------------------------------------------------------- 边缘装饰

    private void BuildFrame(DecorPreview d)
    {
        if (d.HasWholeFrame && d.FrameSize is { } size)
        {
            // 整张图：按切线切出八块，每块缩放 FrameScale，偏移为 0
            var parts = new List<(string Piece, DecorRect Src)>();
            foreach (var (piece, _) in AppearanceSchema.Pieces)
            {
                DecorRect src = DecorGeometry.SliceRect(piece, size.Width, size.Height,
                    (int)d.SliceTop, (int)d.SliceRight, (int)d.SliceBottom, (int)d.SliceLeft);
                if (!src.IsEmpty) parts.Add((piece, src));
            }
            // 先画四边，再画四角盖住接缝
            foreach (bool corners in new[] { false, true })
            {
                foreach (var (piece, src) in parts.Where(p => DecorGeometry.IsCorner(p.Piece) == corners))
                {
                    DecorRect dst = DecorGeometry.PieceRect(piece, src.W * d.FrameScale, src.H * d.FrameScale, _boxW, _boxH, 0, 0);
                    AddPiece(piece, d.FramePath, size.Width, size.Height, src, dst,
                        src.W * d.FrameScale, src.H * d.FrameScale, d.FrameStretch, d.FramePixelated);
                }
            }
            return;
        }
        foreach (bool corners in new[] { false, true })
        {
            foreach (FramePiecePreview p in d.Pieces.Where(p => DecorGeometry.IsCorner(p.Piece) == corners))
            {
                DecorRect dst = DecorGeometry.PieceRect(p.Piece, p.Width, p.Height, _boxW, _boxH, p.OffsetX, p.OffsetY);
                // 分块的每张图整张用，源区域就是整张
                AddPiece(p.Piece, p.ImagePath, p.Width, p.Height, new DecorRect(0, 0, p.Width, p.Height), dst,
                    p.Width, p.Height, p.Stretch, p.Pixelated);
            }
        }
    }

    /// <summary>
    /// 画一块装饰。四角整块画；四边沿边方向按 FrameRuns 平铺或拉伸，裁在这一块的范围里。
    /// imgW、imgH 是源图大小，src 是要用的源区域（与 imgW、imgH 同一单位），pieceW、pieceH 是这一块缩放后的大小。
    /// </summary>
    private void AddPiece(string piece, string path, double imgW, double imgH, DecorRect src, DecorRect dst,
        double pieceW, double pieceH, bool stretch, bool pixelated)
    {
        if (dst.IsEmpty || src.IsEmpty) return;
        if (DecorGeometry.IsCorner(piece))
        {
            Place(Crop(path, imgW, imgH, src, dst.W, dst.H), dst);
            return;
        }
        bool horizontal = DecorGeometry.IsHorizontalEdge(piece);
        double along = horizontal ? dst.W : dst.H;
        double length = horizontal ? pieceW : pieceH;
        var edge = new Canvas
        {
            Width = dst.W,
            Height = dst.H,
            Clip = new RectangleGeometry { Rect = new Windows.Foundation.Rect(0, 0, dst.W, dst.H) },
        };
        foreach (var (start, len) in DecorGeometry.FrameRuns(along, length, stretch, pixelated))
        {
            FrameworkElement run = horizontal ? Crop(path, imgW, imgH, src, len, dst.H) : Crop(path, imgW, imgH, src, dst.W, len);
            SetLeft(run, horizontal ? start : 0);
            SetTop(run, horizontal ? 0 : start);
            edge.Children.Add(run);
        }
        Place(edge, dst);
    }

    /// <summary>把源图的 src 区域画成 w×h：整张图放大后平移，再裁到 w×h。</summary>
    private static FrameworkElement Crop(string path, double imgW, double imgH, DecorRect src, double w, double h)
    {
        double kx = w / src.W, ky = h / src.H;
        Image image = MakeImage(path);
        image.Stretch = Stretch.Fill;
        image.Width = imgW * kx;
        image.Height = imgH * ky;
        SetLeft(image, -src.X * kx);
        SetTop(image, -src.Y * ky);
        var box = new Canvas
        {
            Width = w,
            Height = h,
            Clip = new RectangleGeometry { Rect = new Windows.Foundation.Rect(0, 0, w, h) },
        };
        box.Children.Add(image);
        return box;
    }

    // ---------------------------------------------------------------- 挂件

    private void BuildWidget(DecorPreview d)
    {
        if (!d.HasWidget) return;
        double w = d.WidgetWidth, h = d.WidgetHeight;
        DecorRect r = DecorGeometry.WidgetRect(_boxW, w, h, d.WidgetAnchor, d.WidgetX, d.WidgetY);
        Image image = MakeImage(d.WidgetPath);
        image.Stretch = Stretch.Fill;
        if (d.WidgetFlipped)
        {
            image.RenderTransformOrigin = new Windows.Foundation.Point(0.5, 0.5);
            image.RenderTransform = new ScaleTransform { ScaleX = -1 };
        }
        // 只有挂件能拖，其余装饰不挡住预览
        image.IsHitTestVisible = true;
        ToolTipService.SetToolTip(image, "拖动挂件调整位置");
        image.PointerPressed += Widget_PointerPressed;
        image.PointerMoved += Widget_PointerMoved;
        image.PointerReleased += Widget_PointerReleased;
        image.PointerCaptureLost += (_, _) => _dragging = false;
        image.PointerEntered += (_, _) => SetCursor(InputSystemCursorShape.SizeAll);
        image.PointerExited += (_, _) => SetCursor(InputSystemCursorShape.Arrow);
        Place(image, r);
        _widget = image;
        IsHitTestVisible = true;
        AttachApng(d.WidgetPath, [image]);
    }

    private void Widget_PointerPressed(object sender, PointerRoutedEventArgs e)
    {
        if (_widget == null) return;
        _dragging = _widget.CapturePointer(e.Pointer);
        _dragStart = e.GetCurrentPoint(this).Position;
        _dragLeft = GetLeft(_widget);
        _dragTop = GetTop(_widget);
        e.Handled = true;
    }

    private void Widget_PointerMoved(object sender, PointerRoutedEventArgs e)
    {
        if (!_dragging || _widget == null) return;
        Windows.Foundation.Point p = e.GetCurrentPoint(this).Position;
        SetLeft(_widget, _dragLeft + p.X - _dragStart.X);
        SetTop(_widget, _dragTop + p.Y - _dragStart.Y);
        e.Handled = true;
    }

    private void Widget_PointerReleased(object sender, PointerRoutedEventArgs e)
    {
        if (!_dragging || _widget == null) return;
        _dragging = false;
        _widget.ReleasePointerCapture(e.Pointer);
        double left = GetLeft(_widget);
        double bottom = GetTop(_widget) + _widget.Height;
        e.Handled = true;
        // 底边高出候选框上边的距离（向上为正），与外观文件的 widget_y 相同
        WidgetMoved?.Invoke(left, _widget.Width, _boxW, -bottom);
    }

    private void SetCursor(InputSystemCursorShape shape)
    {
        // ProtectedCursor 是 UIElement 的受保护属性，只能在子类里设
        ProtectedCursor = InputSystemCursor.Create(shape);
    }

    // ---------------------------------------------------------------- 公用

    private void Place(FrameworkElement element, DecorRect r)
    {
        element.Width = r.W;
        element.Height = r.H;
        SetLeft(element, r.X);
        SetTop(element, r.Y);
        Children.Add(element);
    }

    // 按路径和修改时间缓存 BitmapImage，平铺多段或反复重建时不再每段都 File.Exists + new BitmapImage（C9）
    private static readonly Dictionary<string, (DateTime MtimeUtc, BitmapImage? Image)> s_bitmapCache = new(StringComparer.OrdinalIgnoreCase);
    private const int MaxBitmapCacheEntries = 32;

    private static BitmapImage? GetCachedBitmap(string path)
    {
        if (string.IsNullOrEmpty(path)) return null;
        DateTime mtime;
        try
        {
            if (!File.Exists(path))
            {
                s_bitmapCache.Remove(path);
                return null;
            }
            mtime = File.GetLastWriteTimeUtc(path);
        }
        catch (IOException)
        {
            return null;
        }
        if (s_bitmapCache.TryGetValue(path, out var entry) && entry.MtimeUtc == mtime)
        {
            return entry.Image;
        }
        if (s_bitmapCache.Count >= MaxBitmapCacheEntries)
        {
            s_bitmapCache.Clear();
        }
        var bmp = new BitmapImage(new Uri(path));
        s_bitmapCache[path] = (mtime, bmp);
        return bmp;
    }

    private static Image MakeImage(string path)
    {
        var image = new Image { Stretch = Stretch.Fill, IsHitTestVisible = false };
        if (path.Length > 0)
        {
            if (ApngFrames.TryGetCached(path) is { } cached)
            {
                image.Source = cached.FrameAt(NowSeconds(), out _);
            }
            else if (GetCachedBitmap(path) is { } bmp)
            {
                image.Source = bmp;
            }
        }
        return image;
    }
}
