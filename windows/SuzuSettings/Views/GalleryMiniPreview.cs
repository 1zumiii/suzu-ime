using System.Runtime.InteropServices.WindowsRuntime;
using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using SuzuSettings.Models;
using SuzuSettings.Services;
using Windows.Foundation;
using Windows.Storage.Streams;
using Windows.UI;

namespace SuzuSettings.Views;

/// <summary>
/// 画廊卡片内的迷你候选框缩略预览，尺寸、配色、排版和挂件比例对齐 Mac 的 GalleryMiniPreview.swift。
/// 本地外观用画廊 .thumbs\ 里的缩略图（背景与顶边最长边 1024，挂件 512，见 GalleryCardPrep）；在线外观的预览图解码时设 DecodePixelWidth。
/// 注意：WinUI 3 的 Grid 会被大尺寸 Image 撑开，所以背景层和顶边层不参与布局测量，
/// 而是跟着文字行 (candRow) 的实际大小同步宽高，确保候选条永远紧凑居中。
/// </summary>
public sealed class GalleryMiniPreview : Grid
{
    public const double PreviewHeight = 150;
    public const double PreviewCornerRadius = 9;
    // 手绘的候选字是 11，放大到和引擎画的卡片一样大
    private const double ContentScale = CardFrame.TextSize / 11;
    private static readonly string[] Words = { "方寸", "画廊", "输入" };   // 与在线封面图相同
    public const int BackgroundDecodeWidth = 1024;
    public const int WidgetDecodeWidth = 512;

    // 解码后的图片在整个程序里共用（一张 BitmapImage 可同时给多个 Image 用）：
    // 切页面、筛选、收藏引起的整页重画都直接复用，不重新解码、不闪。本地按“路径 + 修改时间”记，
    // 覆盖外观后缩略图重做、修改时间变了自然换新；在线按“下载源 + id + 版本 + 角色”记。
    private sealed record CachedImage(BitmapImage Image, int W, int H);
    private static readonly Dictionary<string, CachedImage> s_images = new();
    private const int ImageCacheLimit = 300;

    private static void Remember(string key, CachedImage image)
    {
        if (s_images.Count >= ImageCacheLimit) s_images.Clear();
        s_images[key] = image;
    }

    // 本地主题由候选窗同一套引擎出图，手绘的只在引擎不可用时和未下载的皮肤上用。整页重建卡片、再次进来都复用，每个主题只留最新的一张；键里带着文件的修改时间，改过的会重新画
    private sealed record SceneImage(WriteableBitmap Bitmap, CardFrame Frame);
    private static readonly Dictionary<string, SceneImage> s_scenes = new();

    private readonly Image _sceneImage;
    private readonly Canvas _sceneHost;   // 光影可以超出卡片，不能让布局裁掉或缩小
    private CardFrame? _frame;
    private string? _shown;   // 正在显示或等着显示的那张
    private double _fontSize = CardFrame.TextSize;
    private readonly Grid _stage;
    private readonly Grid _panelAssembly;
    private readonly Border _panelClip;
    private readonly Border _panelBorder;
    private readonly Grid _bgClipHost;
    private readonly Image _bgImage;
    private readonly Border _maskLayer;
    private readonly Image _frameTopImage;
    private readonly StackPanel _candRow;
    private readonly Border _hiBorder;
    private readonly TextBlock _hiIndex;
    private readonly TextBlock _hiWord;
    private readonly TextBlock _cand2Index;
    private readonly TextBlock _cand2Word;
    private readonly TextBlock _cand3Index;
    private readonly TextBlock _cand3Word;
    private readonly Image _widgetImage;
    private readonly ScaleTransform _widgetFlip;
    private readonly TranslateTransform _frameTopOffset;
    private readonly TranslateTransform _widgetOffset;

    private double _frameTopScale = 1.0;
    private double _frameTopX;
    private double _frameTopY;
    private double _widgetSize = 36;
    private double _widgetAspect = 1;
    private int _widgetAnchor = 2;
    private double _panelWidth;
    private double _panelHeight;

    public GalleryMiniPreview()
    {
        Height = PreviewHeight;
        CornerRadius = new CornerRadius(PreviewCornerRadius);
        ApplyWellBackground();
        ActualThemeChanged += (_, _) => ApplyWellBackground();
        Loaded += (_, _) => ApplyWellBackground();   // 建的时候还不在窗口里，外观可能正在切换

        // 单行紧凑候选条：1 方寸  2 画廊  3 输入（唯一决定候选框宽高的元素）
        _hiIndex = new TextBlock { Text = "1", FontSize = 8.5, VerticalAlignment = VerticalAlignment.Center, Opacity = 0.85 };
        _hiWord = new TextBlock { Text = "方寸", FontSize = 11, VerticalAlignment = VerticalAlignment.Center };
        var hiRow = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 2, VerticalAlignment = VerticalAlignment.Center };
        hiRow.Children.Add(_hiIndex);
        hiRow.Children.Add(_hiWord);
        _hiBorder = new Border
        {
            CornerRadius = new CornerRadius(4),
            Padding = new Thickness(6.5, 3.5, 6.5, 3.5),
            Child = hiRow,
        };

        _cand2Index = new TextBlock { Text = "2", FontSize = 8.5, VerticalAlignment = VerticalAlignment.Center };
        _cand2Word = new TextBlock { Text = "画廊", FontSize = 11, VerticalAlignment = VerticalAlignment.Center };
        var cand2Row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 2, VerticalAlignment = VerticalAlignment.Center };
        cand2Row.Children.Add(_cand2Index);
        cand2Row.Children.Add(_cand2Word);

        _cand3Index = new TextBlock { Text = "3", FontSize = 8.5, VerticalAlignment = VerticalAlignment.Center };
        _cand3Word = new TextBlock { Text = "输入", FontSize = 11, VerticalAlignment = VerticalAlignment.Center };
        var cand3Row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 2, VerticalAlignment = VerticalAlignment.Center };
        cand3Row.Children.Add(_cand3Index);
        cand3Row.Children.Add(_cand3Word);

        _candRow = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            Spacing = 6,
            Margin = new Thickness(8, 6, 8, 6),
            HorizontalAlignment = HorizontalAlignment.Left,
            VerticalAlignment = VerticalAlignment.Center,
        };
        _candRow.Children.Add(_hiBorder);
        _candRow.Children.Add(cand2Row);
        _candRow.Children.Add(cand3Row);

        // 背景图宿主：不参与撑大，严格锁定到 _panelBorder 的真实宽高
        _bgImage = new Image
        {
            Stretch = Stretch.UniformToFill,
            HorizontalAlignment = HorizontalAlignment.Stretch,
            VerticalAlignment = VerticalAlignment.Stretch,
        };
        _maskLayer = new Border
        {
            HorizontalAlignment = HorizontalAlignment.Stretch,
            VerticalAlignment = VerticalAlignment.Stretch,
        };
        _bgClipHost = new Grid
        {
            Width = 0,
            Height = 0,
            HorizontalAlignment = HorizontalAlignment.Left,
            VerticalAlignment = VerticalAlignment.Top,
            IsHitTestVisible = false,
        };
        _bgClipHost.Children.Add(_bgImage);
        _bgClipHost.Children.Add(_maskLayer);

        // 候选框主体
        var panelInner = new Grid();
        panelInner.Children.Add(_candRow);

        _panelClip = new Border
        {
            CornerRadius = new CornerRadius(6),
            Child = panelInner,
        };

        _panelBorder = new Border
        {
            CornerRadius = new CornerRadius(6),
            BorderThickness = new Thickness(0),
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Bottom,
            Child = _panelClip,
        };

        // 把背景图层叠在候选框底色之上、文字之下（用 Canvas 彻底脱离测量）
        var bgCanvas = new Canvas { IsHitTestVisible = false };
        bgCanvas.Children.Add(_bgClipHost);
        panelInner.Children.Insert(0, bgCanvas);

        _panelBorder.SizeChanged += (_, e) =>
        {
            _panelWidth = e.NewSize.Width;
            _panelHeight = e.NewSize.Height;
            UpdateOverlayBounds();
        };

        // 顶边装饰：用 Canvas 定位在候选框外缘顶部，不撑开宽度
        _frameTopOffset = new TranslateTransform();
        _frameTopImage = new Image
        {
            Stretch = Stretch.Fill,
            Width = 0,
            Height = 10,
            RenderTransform = _frameTopOffset,
            IsHitTestVisible = false,
            Visibility = Visibility.Collapsed,
        };

        // 挂件：用 Canvas 定位在候选框右上/左上外缘，不参与撑开布局
        _widgetFlip = new ScaleTransform { ScaleX = 1, ScaleY = 1 };
        _widgetOffset = new TranslateTransform();
        var widgetTransforms = new TransformGroup();
        widgetTransforms.Children.Add(_widgetFlip);
        widgetTransforms.Children.Add(_widgetOffset);

        _widgetImage = new Image
        {
            Height = 32,
            Stretch = Stretch.Uniform,
            RenderTransformOrigin = new Point(0.5, 0.5),
            RenderTransform = widgetTransforms,
            IsHitTestVisible = false,
            Visibility = Visibility.Collapsed,
        };

        var overlayCanvas = new Canvas { IsHitTestVisible = false };
        overlayCanvas.Children.Add(_frameTopImage);
        overlayCanvas.Children.Add(_widgetImage);

        _panelAssembly = new Grid
        {
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
        };
        _panelAssembly.Children.Add(_panelBorder);
        _panelAssembly.Children.Add(overlayCanvas);

        _stage = new Grid
        {
            HorizontalAlignment = HorizontalAlignment.Stretch,
            VerticalAlignment = VerticalAlignment.Stretch,
            RenderTransformOrigin = new Point(0.5, 0.5),
            RenderTransform = new ScaleTransform { ScaleX = ContentScale, ScaleY = ContentScale },
        };
        _stage.Children.Add(_panelAssembly);

        Children.Add(_stage);

        _sceneImage = new Image
        {
            Stretch = Stretch.Fill,
        };
        _sceneHost = new Canvas { IsHitTestVisible = false, Visibility = Visibility.Collapsed };
        _sceneHost.Children.Add(_sceneImage);
        Children.Add(_sceneHost);

        Unloaded += (_, _) => Play(false);
        SizeChanged += (_, e) =>
        {
            Clip = new RectangleGeometry
            {
                Rect = new Rect(0, 0, e.NewSize.Width, e.NewSize.Height),
            };
            PlaceImage();
        };
    }

    /// <summary>
    /// 换成引擎画的图，没画过的在后台画，画好再显示。场景缺失或引擎不可用时用手绘的候选框。
    /// folder 是外观存档目录，其 skins\、scenes\ 里有这套外观的图片和自制场景；旧存档没有场景，到 userDir 里找。
    /// </summary>
    public async void ShowRendered(AppearanceSettings? settings, string folder, string? userDir, double scale)
    {
        if (settings is null) return;
        Play(false);
        _still = null;
        if (scale <= 0) scale = 1;
        double zoom = scale * CardFrame.Zoom(settings.FontSize);
        uint dpi = (uint)Math.Round(96 * zoom);
        string json = AppearanceFormat.CardJson(settings, ThemeBrushes.Current == ElementTheme.Dark);
        string scene = Path.Combine("scenes", settings.Extras.Text("scene_theme") + ".json");
        long Stamp(string? dir, string file) => string.IsNullOrEmpty(dir) ? 0 : File.GetLastWriteTimeUtc(Path.Combine(dir, file)).Ticks;
        string[] folders = new[] { folder, userDir }.OfType<string>().Where(d => d.Length > 0).ToArray();
        string key = $"{folder}|{Stamp(folder, "appearance.json")}|{Stamp(folder, scene)}|{Stamp(userDir, scene)}|{dpi}|{json}";
        if (!s_scenes.TryGetValue(key, out SceneImage? image))
        {
            if (_shown == null) _stage.Visibility = Visibility.Collapsed;   // 不先闪一下手绘的
            _shown = key;
            Services.ThemeKit.ThemeFrame? f = await NativePreviewRenderer.CardAsync(json, folders, dpi, Words);
            if (_shown != key) return;   // 等的时候又换了内容
            if (f is null)
            {
                _shown = null;
                HideScene();
                return;
            }
            var bitmap = new WriteableBitmap(f.Width, f.Height);
            using (Stream stream = bitmap.PixelBuffer.AsStream()) stream.Write(f.Pixels, 0, f.Pixels.Length);
            bitmap.Invalidate();
            image = new SceneImage(bitmap, FrameOf(f, scale, settings.Extras.Text("scene_theme").Length > 0));
            // 改着的主题每次保存都会换一张，旧的不留
            foreach (string old in s_scenes.Keys.Where(k => k.StartsWith(folder + "|", StringComparison.Ordinal)).ToList()) s_scenes.Remove(old);
            s_scenes[key] = image;
        }
        _shown = key;
        ShowImage(image.Bitmap, image.Frame);
        _still = new(image, json, folders, dpi, scale, userDir);
        if (_wanted) Play(true);   // 图画好之前鼠标就停在上面了
    }

    // ---------------------------------------------------------------- 悬停播放

    private const int HoverDelay = 180, StayTime = 1100;   // 毫秒：停多久才开始，每个候选选中多久

    /// <summary>引擎画好的静止画面，和接着画动画要用的东西。在线主题的封面图和手绘的没有。</summary>
    private sealed record Still(SceneImage Image, string Json, string[] Folders, uint Dpi, double Scale, string? UserDir);

    private Still? _still;
    private bool _wanted;
    private CancellationTokenSource? _show;
    private static GalleryMiniPreview? s_playing;   // 同时最多一张在动

    /// <summary>鼠标停在卡片上时像打字那样动起来，移开恢复静止。停一小会儿才开始，只是路过时不动。</summary>
    public void Play(bool on)
    {
        _wanted = on;
        if (!on)
        {
            Stop();
            return;
        }
        if (_show != null || _still is not { } still || CalmMotion.HoldsStill(still.UserDir)) return;
        s_playing?.Stop();
        s_playing = this;
        _show = new CancellationTokenSource();
        _ = PlayAsync(still, _show.Token);
    }

    private void Stop()
    {
        if (_show == null) return;
        _show.Cancel();
        _show = null;
        if (s_playing == this) s_playing = null;
        if (_still is { } still) ShowImage(still.Image.Bitmap, still.Image.Frame);
    }

    private async Task PlayAsync(Still still, CancellationToken stopped)
    {
        try
        {
            await Task.Delay(HoverDelay, stopped);
            WriteableBitmap? bitmap = null;
            var clock = System.Diagnostics.Stopwatch.StartNew();
            for (bool first = true; ; first = false)
            {
                double now = clock.Elapsed.TotalMilliseconds;
                Services.ThemeKit.ThemeFrame? f = await NativePreviewRenderer.CardAsync(still.Json, still.Folders, still.Dpi, Words,
                    (int)(now / StayTime) % Words.Length, now / 1000, first);
                if (stopped.IsCancellationRequested) return;
                if (f is null) break;
                if (bitmap == null || bitmap.PixelWidth != f.Width || bitmap.PixelHeight != f.Height) bitmap = new WriteableBitmap(f.Width, f.Height);
                using (Stream stream = bitmap.PixelBuffer.AsStream()) stream.Write(f.Pixels, 0, f.Pixels.Length);
                bitmap.Invalidate();
                PlaceFrame(bitmap, f, still);
                await NextScreenFrame(stopped);
            }
            Stop();   // 画不出来，回到静止的
        }
        catch (OperationCanceledException)
        {
        }
    }

    /// <summary>候选框的左上角和大小照静止画面，换选时不跟着晃。</summary>
    private void PlaceFrame(WriteableBitmap bitmap, Services.ThemeKit.ThemeFrame f, Still still)
    {
        CardFrame rest = still.Image.Frame;
        var (scale, left, top) = rest.Place(ActualWidth, ActualHeight);
        double px = XamlRoot?.RasterizationScale ?? 1;
        _sceneImage.Source = bitmap;
        _sceneImage.Width = f.Width / still.Scale * scale;
        _sceneImage.Height = f.Height / still.Scale * scale;
        Canvas.SetLeft(_sceneImage, Math.Round((left + (rest.Box.X - f.X / still.Scale) * scale) * px) / px);
        Canvas.SetTop(_sceneImage, Math.Round((top + (rest.Box.Y - f.Y / still.Scale) * scale) * px) / px);
    }

    internal static async Task NextScreenFrame(CancellationToken stopped)
    {
        var next = new TaskCompletionSource();
        void Tick(object? sender, object e) => next.TrySetResult();
        CompositionTarget.Rendering += Tick;
        try { await next.Task.WaitAsync(stopped); }
        finally { CompositionTarget.Rendering -= Tick; }
    }

    /// <summary>场景报得出装置伸多远；普通皮肤的画面就是候选框加挂件、边框和阴影，超出太多的只会是阴影。</summary>
    private static CardFrame FrameOf(Services.ThemeKit.ThemeFrame f, double scale, bool scene)
    {
        double x = f.X / scale, y = f.Y / scale, w = f.PanelWidth / scale, h = f.PanelHeight / scale;
        double right = f.Width / scale - x - w, bottom = f.Height / scale - y - h;
        double[] reach = scene ? f.Reach.Select(r => r / scale).ToArray()
            : new[] { Math.Min(x, 60), Math.Min(y, 60), Math.Min(right, 60), Math.Min(bottom, 60) };
        return new CardFrame(f.Width / scale, f.Height / scale, new CardRect(x, y, w, h),
            new CardRect(x - reach[0], y - reach[1], w + reach[0] + reach[2], h + reach[1] + reach[3]));
    }

    private void HideScene()
    {
        _sceneHost.Visibility = Visibility.Collapsed;
        _stage.Visibility = Visibility.Visible;
    }

    private void ShowImage(ImageSource source, CardFrame frame)
    {
        _sceneImage.Source = source;
        _frame = frame;
        _sceneHost.Visibility = Visibility.Visible;
        _stage.Visibility = Visibility.Collapsed;
        PlaceImage();
    }

    private void PlaceImage()
    {
        if (_frame is not { } frame || ActualWidth <= 0 || ActualHeight <= 0) return;
        var (scale, left, top) = frame.Place(ActualWidth, ActualHeight);
        double px = XamlRoot?.RasterizationScale ?? 1;   // 对齐物理像素，字才不发虚
        _sceneImage.Width = frame.Width * scale;
        _sceneImage.Height = frame.Height * scale;
        Canvas.SetLeft(_sceneImage, Math.Round(left * px) / px);
        Canvas.SetTop(_sceneImage, Math.Round(top * px) / px);
    }

    private void UpdateOverlayBounds()
    {
        if (_panelWidth <= 0 || _panelHeight <= 0) return;
        _bgClipHost.Width = _panelWidth;
        _bgClipHost.Height = _panelHeight;
        _bgClipHost.Clip = new RectangleGeometry
        {
            Rect = new Rect(0, 0, _panelWidth, _panelHeight),
        };
        _frameTopImage.Width = _panelWidth;
        UpdateWidgetPosition();
    }

    /// <summary>
    /// 挂件宽高按图片像素比例直接算出（同 Mac：比例夹在 0.35～3，高 = widget_size × 0.85 夹在 22～40），
    /// 不读 ActualWidth：图片解码前后测得的宽度会变，读早了挂件就按“正方形”摆，整只往右歪出去。
    /// Mac 的挂件在候选框右上角内缩 6；左侧锚点是 -150（从右上角往左挪 150）。
    /// </summary>
    private void UpdateWidgetPosition()
    {
        double h = _widgetSize;
        double w = h * _widgetAspect;
        _widgetImage.Height = h;
        _widgetImage.Width = w;
        if (_panelWidth <= 0) return;
        double left = _widgetAnchor == 0 ? _panelWidth - w - 150 : _panelWidth - w - 6;
        Canvas.SetLeft(_widgetImage, left);
        Canvas.SetTop(_widgetImage, -h + 8);
    }

    private void SetWidgetPixels(int width, int height) =>
        _widgetAspect = width > 0 && height > 0 ? Math.Clamp((double)width / height, 0.35, 3.0) : 1;

    public void ApplySettings(AppearanceSettings? settings)
    {
        Dictionary<string, object> flat = settings != null
            ? AppearanceFormat.ToFlat(settings)
            : new Dictionary<string, object>();

        _fontSize = settings?.FontSize ?? CardFrame.TextSize;

        bool dark = ThemeBrushes.Current == ElementTheme.Dark;
        AppearancePalette builtin = AppearancePalette.Builtin(dark);

        Color panelBg = ParseColor(Str(flat, "color_panel_bg", builtin.Background), ParseColor(builtin.Background, Color.FromArgb(0xFF, 0x1E, 0x1F, 0x24)));
        Color hiBg = ParseColor(Str(flat, "color_highlight_bg", builtin.HighlightBackground), Color.FromArgb(0xFF, 0x8E, 0x8C, 0xD8));
        Color text = ParseColor(Str(flat, "color_text", builtin.Text), Color.FromArgb(0xFF, 0xF0, 0xF0, 0xF4));
        Color hiText = ParseColor(Str(flat, "color_highlight_text", builtin.HighlightText), Color.FromArgb(0xFF, 0xFF, 0xFF, 0xFF));
        Color label = ParseColor(Str(flat, "color_label", builtin.Label), text);
        Color border = ParseColor(Str(flat, "border_color", builtin.Border), Color.FromArgb(0x66, 0xFF, 0xFF, 0xFF));

        double radius = Math.Clamp(Num(flat, "corner_radius", 6) * 0.85, 2, 12);
        bool boldHighlight = flat.GetValueOrDefault("bold_highlight") is true;
        // 字重：高亮、序号 0 为跟随（同候选框 AppearanceConfig::HighlightWeight / LabelWeight）
        double textWeight = Math.Clamp(Num(flat, "font_weight", 400), 100, 900);
        double ownHighlight = Num(flat, "highlight_font_weight", 0);
        double ownLabel = Num(flat, "label_font_weight", 0);
        var wText = new Windows.UI.Text.FontWeight { Weight = (ushort)textWeight };
        var wHighlight = new Windows.UI.Text.FontWeight
        {
            Weight = (ushort)(ownHighlight > 0 ? ownHighlight : boldHighlight ? Math.Max(600, textWeight) : textWeight),
        };
        var wLabel = new Windows.UI.Text.FontWeight { Weight = (ushort)(ownLabel > 0 ? ownLabel : textWeight) };

        bool borderPerSide = flat.GetValueOrDefault("border_per_side") is true;
        bool hasBorder = flat.GetValueOrDefault("border_segmented") is true
            ? flat.Any(kv => kv.Value is double and > 0 && (kv.Key.StartsWith("border_corner_") || kv.Key is "border_top" or "border_right" or "border_bottom" or "border_left"))
            : borderPerSide
            ? Num(flat, "border_top", 0) > 0 || Num(flat, "border_right", 0) > 0
              || Num(flat, "border_bottom", 0) > 0 || Num(flat, "border_left", 0) > 0
            : Num(flat, "border_width", 0) > 0;

        _panelClip.CornerRadius = new CornerRadius(radius);
        _panelBorder.CornerRadius = new CornerRadius(radius);
        _panelClip.Background = new SolidColorBrush(panelBg);
        _panelBorder.BorderBrush = new SolidColorBrush(border);
        _panelBorder.BorderThickness = hasBorder ? new Thickness(1) : new Thickness(0);

        _hiBorder.CornerRadius = new CornerRadius(Math.Max(2, radius - 2));
        _hiBorder.Background = new SolidColorBrush(hiBg);
        _hiIndex.Foreground = new SolidColorBrush(hiText);
        _hiWord.Foreground = new SolidColorBrush(hiText);
        _hiWord.FontWeight = wHighlight;
        _hiIndex.FontWeight = wLabel;
        _cand2Index.FontWeight = wLabel;
        _cand3Index.FontWeight = wLabel;
        _cand2Word.FontWeight = wText;
        _cand3Word.FontWeight = wText;

        _cand2Index.Foreground = new SolidColorBrush(label);
        _cand2Word.Foreground = new SolidColorBrush(text);
        _cand3Index.Foreground = new SolidColorBrush(label);
        _cand3Word.Foreground = new SolidColorBrush(text);

        bool decorOn = flat.GetValueOrDefault("decorations_enabled") is true;
        double maskOpacity = decorOn ? Math.Clamp(Num(flat, "background_mask_opacity", 0), 0, 0.95) : 0;
        Color maskColor = ParseColor(Str(flat, "background_mask_color", "#000000"), Color.FromArgb(0xFF, 0, 0, 0));
        _maskLayer.Background = new SolidColorBrush(Color.FromArgb((byte)Math.Round(maskOpacity * 255), maskColor.R, maskColor.G, maskColor.B));

        _frameTopScale = Num(flat, "frame_part_top_scale", 1.0);
        _frameTopX = Num(flat, "frame_part_top_x", 0.0);
        _frameTopY = Num(flat, "frame_part_top_y", 0.0);

        _widgetSize = Math.Clamp(Num(flat, "widget_size", 40) * 0.85, 22, 40);
        _widgetAnchor = (int)Math.Round(Num(flat, "widget_anchor", 2));
        bool flipped = flat.GetValueOrDefault("widget_flipped") is true;
        _widgetFlip.ScaleX = flipped ? -1 : 1;
        UpdateWidgetPosition();

        if (!decorOn)
        {
            ClearImages();
        }
    }

    public void SetLocalImages(string bgPath, string widgetPath, string frameTopPath)
    {
        _bgImage.Source = LoadLocal(bgPath)?.Image;

        if (LoadLocal(frameTopPath) is { } top)
        {
            _frameTopImage.Source = top.Image;
            ApplyFrameTopLayout(top.H);
            _frameTopImage.Visibility = Visibility.Visible;
        }
        else
        {
            _frameTopImage.Source = null;
            _frameTopImage.Visibility = Visibility.Collapsed;
        }

        if (LoadLocal(widgetPath) is { } widget)
        {
            SetWidgetPixels(widget.W, widget.H);
            _widgetImage.Source = widget.Image;
            _widgetImage.Visibility = Visibility.Visible;
            UpdateWidgetPosition();
        }
        else
        {
            _widgetImage.Source = null;
            _widgetImage.Visibility = Visibility.Collapsed;
        }
    }

    public async Task SetOnlineImagesAsync(string cacheKey, OnlinePreviews images)
    {
        if (images.Scene is { Length: > 0 })
        {
            var (scene, w, h) = await LoadBytesAsync(cacheKey + "|scene", images.Scene, BackgroundDecodeWidth);
            if (scene != null && w > 0 && h > 0)
            {
                // 封面图是 2 倍像素，候选文字是主题自己的字号，裁到了装置的边
                double zoom = CardFrame.Zoom(_fontSize) / 2;
                var all = new CardRect(0, 0, w * zoom, h * zoom);
                ShowImage(scene, new CardFrame(all.W, all.H, all, all));
                return;
            }
        }
        var (bgBytes, widgetBytes, frameTopBytes, _) = images;
        _bgImage.Source = (await LoadBytesAsync(cacheKey + "|bg", bgBytes, BackgroundDecodeWidth)).Image;

        if (frameTopBytes is { Length: > 0 })
        {
            var (bmp, _, th) = await LoadBytesAsync(cacheKey + "|top", frameTopBytes, BackgroundDecodeWidth);
            _frameTopImage.Source = bmp;
            ApplyFrameTopLayout(th);
            _frameTopImage.Visibility = bmp != null ? Visibility.Visible : Visibility.Collapsed;
        }
        else
        {
            _frameTopImage.Source = null;
            _frameTopImage.Visibility = Visibility.Collapsed;
        }

        if (widgetBytes is { Length: > 0 })
        {
            var (bmp, w, h) = await LoadBytesAsync(cacheKey + "|widget", widgetBytes, WidgetDecodeWidth);
            SetWidgetPixels(w, h);
            _widgetImage.Source = bmp;
            _widgetImage.Visibility = bmp != null ? Visibility.Visible : Visibility.Collapsed;
            UpdateWidgetPosition();
        }
        else
        {
            _widgetImage.Source = null;
            _widgetImage.Visibility = Visibility.Collapsed;
        }
    }

    /// <summary>顶边高 = 缩略图像素高 × 缩放 × 0.9，夹在 4～14（同 Mac），按像素尺寸直接算，不等解码。</summary>
    private void ApplyFrameTopLayout(int pixelHeight)
    {
        double h = Math.Clamp((pixelHeight > 0 ? pixelHeight : 10) * _frameTopScale * 0.9, 4, 14);
        _frameTopImage.Height = h;
        _frameTopOffset.X = _frameTopX * 0.7;
        _frameTopOffset.Y = -_frameTopY * 0.7 - h * 0.35;
    }

    public void ClearImages()
    {
        _bgImage.Source = null;
        _frameTopImage.Source = null;
        _frameTopImage.Visibility = Visibility.Collapsed;
        _widgetImage.Source = null;
        _widgetImage.Visibility = Visibility.Collapsed;
    }

    /// <summary>读图片的像素宽高：缩略图都是 PNG，读文件头即可；其他格式返回 0。</summary>
    private static (int W, int H) PixelSize(string path)
    {
        try
        {
            using var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
            Span<byte> head = stackalloc byte[24];
            if (fs.Read(head) < 24 || head[0] != 0x89 || head[1] != (byte)'P' || head[12] != (byte)'I' || head[13] != (byte)'H') return (0, 0);
            static int Be(ReadOnlySpan<byte> b) => (b[0] << 24) | (b[1] << 16) | (b[2] << 8) | b[3];
            return (Be(head[16..20]), Be(head[20..24]));
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            return (0, 0);
        }
    }

    private static CachedImage? LoadLocal(string path)
    {
        if (string.IsNullOrEmpty(path) || !File.Exists(path)) return null;
        string key = $"file|{path}|{File.GetLastWriteTimeUtc(path).Ticks}";
        if (s_images.TryGetValue(key, out CachedImage? hit)) return hit;
        try
        {
            // 本地卡片传进来的是画廊 .thumbs\ 里已缩好的小图：按原尺寸解码（像素画不被放大糊掉）；
            // 覆盖外观后小图路径不变，不走 WinUI 的按地址缓存，免得显示旧图
            var bmp = new BitmapImage { CreateOptions = BitmapCreateOptions.IgnoreImageCache };
            bmp.UriSource = new Uri(path);
            var (w, h) = PixelSize(path);
            var entry = new CachedImage(bmp, w, h);
            Remember(key, entry);
            return entry;
        }
        catch (Exception)
        {
            return null;
        }
    }

    /// <summary>
    /// 在线预览图：比上限大才按最长边缩到上限（同 Mac 缩略图），小图按原尺寸解码，
    /// 免得把几十像素的像素画挂件放大到 512 再缩回来变糊。顺带返回原图像素宽高，用来算挂件比例。
    /// </summary>
    private static async Task<(BitmapImage? Image, int W, int H)> LoadBytesAsync(string key, byte[]? bytes, int maxPixel)
    {
        if (bytes == null || bytes.Length == 0) return (null, 0, 0);
        if (s_images.TryGetValue(key, out CachedImage? hit)) return (hit.Image, hit.W, hit.H);
        try
        {
            using var stream = new InMemoryRandomAccessStream();
            using (var writer = new DataWriter(stream.GetOutputStreamAt(0)))
            {
                writer.WriteBytes(bytes);
                await writer.StoreAsync();
                writer.DetachStream();
            }
            stream.Seek(0);
            var decoder = await Windows.Graphics.Imaging.BitmapDecoder.CreateAsync(stream);
            int w = (int)decoder.PixelWidth, h = (int)decoder.PixelHeight;
            stream.Seek(0);
            var bmp = new BitmapImage { DecodePixelType = DecodePixelType.Physical };
            if (Math.Max(w, h) > maxPixel)
            {
                if (w >= h) bmp.DecodePixelWidth = maxPixel;
                else bmp.DecodePixelHeight = maxPixel;
            }
            await bmp.SetSourceAsync(stream);
            Remember(key, new CachedImage(bmp, w, h));
            return (bmp, w, h);
        }
        catch (Exception)
        {
            return (null, 0, 0);
        }
    }

    private static string Str(Dictionary<string, object> flat, string key, string fallback) =>
        flat.GetValueOrDefault(key) is string s && s.Length > 0 ? s : fallback;

    private static double Num(Dictionary<string, object> flat, string key, double fallback) =>
        flat.GetValueOrDefault(key) switch
        {
            double d => d,
            int i => i,
            long l => l,
            _ => fallback,
        };

    private static Color ParseColor(string? hex, Color fallback)
    {
        if (string.IsNullOrWhiteSpace(hex)) return fallback;
        string s = hex.Trim().TrimStart('#');
        if (s.Length == 6 && uint.TryParse(s, System.Globalization.NumberStyles.HexNumber, null, out uint rgb))
            return Color.FromArgb(0xFF, (byte)(rgb >> 16), (byte)(rgb >> 8), (byte)rgb);
        if (s.Length == 8 && uint.TryParse(s, System.Globalization.NumberStyles.HexNumber, null, out uint argb))
            return Color.FromArgb((byte)(argb & 0xFF), (byte)(argb >> 24), (byte)((argb >> 16) & 0xFF), (byte)((argb >> 8) & 0xFF));
        return fallback;
    }

    private void ApplyWellBackground()
    {
        bool dark = ThemeBrushes.IsDark(this);
        Background = new SolidColorBrush(dark
            ? Color.FromArgb(0xFF, 0x13, 0x13, 0x18)
            : Color.FromArgb(0xFF, 0xE8, 0xE5, 0xDD));
    }
}
