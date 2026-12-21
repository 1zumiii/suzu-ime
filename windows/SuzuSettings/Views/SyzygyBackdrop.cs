using System.Diagnostics;
using Microsoft.UI.Xaml.Shapes;
using Windows.UI.ViewManagement;
using System.Runtime.InteropServices.WindowsRuntime;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;

namespace SuzuSettings.Views;

/// <summary>
/// Syzygy 模式下内容区的星图底纹，照 Mac 的 PleromaMacBackdrop：浅色时一层极淡的冷紫底晕，
/// 右上、左下两团星云紫 / 靛蓝微光，18 像素间距的淡紫点阵，两条细扫弧。
/// 按物理像素逐点画进位图（在后台线程算），窗口大小、缩放或外观变化后稍等片刻重画，期间先拉伸旧图。
/// </summary>
public sealed class SyzygyBackdrop : Grid
{
    private readonly Image _image = new() { Stretch = Stretch.Fill };
    private readonly DispatcherQueue _queue = DispatcherQueue.GetForCurrentThread();
    private readonly DispatcherQueueTimer _debounce;
    private int _generation;
    private const double Step = 18, Origin = 10, DotRadius = 0.97;
    private readonly Canvas _stars = new() { UseLayoutRounding = false };
    private readonly DispatcherQueueTimer _pulse;
    private readonly UISettings _settings = new();
    private XamlRoot? _root;
    private readonly List<(Ellipse Dot, double X, double Y, int Seed)> _dots = new();

    public SyzygyBackdrop()
    {
        IsHitTestVisible = false;
        Children.Add(_image);
        Children.Add(_stars);
        _pulse = _queue.CreateTimer();
        _pulse.Interval = TimeSpan.FromSeconds(1.0 / 15);
        _pulse.Tick += (_, _) => UpdateStars();
        _debounce = _queue.CreateTimer();
        _debounce.Interval = TimeSpan.FromMilliseconds(120);
        _debounce.IsRepeating = false;
        _debounce.Tick += (_, _) => _ = RedrawAsync();
        SizeChanged += (_, _) => Schedule();
        ActualThemeChanged += (_, _) => Schedule();
        RegisterPropertyChangedCallback(VisibilityProperty, (_, _) => Schedule());
        Loaded += (_, _) =>
        {
            _root = XamlRoot;
            _root.Changed += RootChanged;
            _settings.AnimationsEnabledChanged += MotionChanged;
            Schedule();
        };
        Unloaded += (_, _) =>
        {
            _settings.AnimationsEnabledChanged -= MotionChanged;
            if (_root != null) _root.Changed -= RootChanged;
            _root = null;
            Schedule();
        };
    }

    private void RootChanged(XamlRoot sender, XamlRootChangedEventArgs args) => Schedule();

    private void MotionChanged(UISettings sender, object args) =>
        _queue.TryEnqueue(RefreshStars);

    private void Schedule()
    {
        ++_generation;
        _debounce.Stop();
        _pulse.Stop();
        _stars.Children.Clear();
        _dots.Clear();
        if (_root?.IsHostVisible != true || Visibility != Visibility.Visible) return;
        _debounce.Start();
    }

    private async Task RedrawAsync()
    {
        double w = ActualWidth, h = ActualHeight;
        if (w < 1 || h < 1 || Visibility != Visibility.Visible) return;
        double scale = XamlRoot?.RasterizationScale ?? 1.0;
        int pw = (int)Math.Ceiling(w * scale), ph = (int)Math.Ceiling(h * scale);
        bool dark = ActualTheme == ElementTheme.Dark;
        int gen = _generation;
        byte[] pixels;
        try
        {
            pixels = await Task.Run(() => Render(pw, ph, scale, w, h, dark));
        }
        catch (Exception ex)
        {
            Models.ErrorLog.Write(nameof(SyzygyBackdrop), ex);
            return;
        }
        if (gen != _generation) return;   // 期间又变了尺寸或外观，等下一次
        var bmp = new WriteableBitmap(pw, ph);
        using (Stream s = bmp.PixelBuffer.AsStream()) s.Write(pixels, 0, pixels.Length);
        bmp.Invalidate();
        _image.Source = bmp;
        RefreshStars();
    }

    // 静态底图只在尺寸、缩放或主题改变时重画。每 5×5 格复用一个亮点。
    private void RefreshStars()
    {
        _pulse.Stop();
        _stars.Children.Clear();
        _dots.Clear();
        if (_root?.IsHostVisible != true || Visibility != Visibility.Visible ||
            !_settings.AnimationsEnabled || _image.Source == null) return;

        _stars.Clip = new RectangleGeometry { Rect = new Windows.Foundation.Rect(0, 0, ActualWidth, ActualHeight) };
        var brush = new SolidColorBrush(ActualTheme == ElementTheme.Dark
            ? Windows.UI.Color.FromArgb(255, 207, 186, 255)
            : Windows.UI.Color.FromArgb(255, 79, 128, 207));
        for (double x = Origin; x < ActualWidth; x += Step * 5)
        for (double y = Origin; y < ActualHeight; y += Step * 5)
        {
            var dot = new Ellipse { Width = DotRadius * 2, Height = DotRadius * 2,
                Fill = brush, UseLayoutRounding = false };
            _stars.Children.Add(dot);
            _dots.Add((dot, x, y, HashCode.Combine(x, y)));
        }
        UpdateStars();
        _pulse.Start();
    }

    private void UpdateStars()
    {
        double time = Stopwatch.GetTimestamp() / (3.2 * Stopwatch.Frequency);
        double peak = ActualTheme == ElementTheme.Dark ? 0.28 : 0.22;
        foreach (var (dot, x, y, seed) in _dots)
        {
            double phase = time + (seed & 1023) / 1024.0;
            long cycle = (long)phase;
            // 每个区域在亮度归零时换点，重建画布也不会打断相位。
            int index = (int)((uint)HashCode.Combine(seed, cycle) % 25);
            double left = x + index % 5 * Step - DotRadius;
            double top = y + index / 5 * Step - DotRadius;
            if (Canvas.GetLeft(dot) != left) Canvas.SetLeft(dot, left);
            if (Canvas.GetTop(dot) != top) Canvas.SetTop(dot, top);
            dot.Opacity = peak * (0.5 - 0.5 * Math.Cos(Math.Tau * (phase - cycle)));
        }
    }

    private readonly record struct Rgb(float R, float G, float B);

    /// <summary>画出预乘 BGRA 像素。坐标按逻辑像素计算，与 Mac 的点数一致。</summary>
    internal static byte[] Render(int pw, int ph, double scale, double w, double h, bool dark)
    {
        var paper = new Rgb(246 / 255f, 244 / 255f, 239 / 255f);
        var sand = new Rgb(214 / 255f, 205 / 255f, 190 / 255f);
        var lilac = new Rgb(0.73f, 0.63f, 1.0f);
        var indigo = new Rgb(0.39f, 0.40f, 0.95f);
        Rgb topColor = dark ? new Rgb(0.61f, 0.48f, 0.97f) : new Rgb(122 / 255f, 162 / 255f, 216 / 255f);
        Rgb bottomColor = dark ? indigo : new Rgb(232 / 255f, 190 / 255f, 184 / 255f);
        var centerColor = new Rgb(226 / 255f, 214 / 255f, 186 / 255f);
        float topAlpha = dark ? 0.14f : 0.10f, bottomAlpha = dark ? 0.11f : 0.11f;
        Rgb dotColor = dark ? lilac : new Rgb(116 / 255f, 108 / 255f, 98 / 255f);
        // 比 Mac 略重：Windows 多是 100%～150% 缩放，同样点数画出的点比 Retina 上细，看着发虚
        float dotAlpha = dark ? 0.145f : 0.145f;
        Rgb arcColor = dark ? lilac : new Rgb(132 / 255f, 154 / 255f, 186 / 255f);
        float arc1Alpha = dark ? 0.18f : 0.15f, arc2Alpha = dark ? 0.13f : 0.12f;

        double topX = w * 0.84, topY = h * 0.14, topR = w * 0.62;
        double botX = w * (dark ? 0.14 : 0.16), botY = h * (dark ? 0.88 : 0.84), botR = w * (dark ? 0.56 : 0.58);
        double midX = w * 0.52, midY = h * 0.48, midR = w * 0.52;
        double a1X = w * 0.86, a1Y = h * 0.14, a1R = w * 0.50;
        double a2X = w * 0.05, a2Y = h * 0.95, a2R = w * 0.58;
        const double lineHalf = 0.5;

        var buf = new byte[pw * ph * 4];
        Parallel.For(0, ph, py =>
        {
            double y = (py + 0.5) / scale;
            int row = py * pw * 4;
            for (int px = 0; px < pw; px++)
            {
                double x = (px + 0.5) / scale;
                float r = 0, g = 0, b = 0, a = 0;

                void Over(Rgb c, float alpha)
                {
                    if (alpha <= 0) return;
                    float k = 1 - alpha;
                    r = c.R * alpha + r * k;
                    g = c.G * alpha + g * k;
                    b = c.B * alpha + b * k;
                    a = alpha + a * k;
                }

                // 0. 浅色：暖纸底 #F6F4EF + 极淡暖砂底晕（与官网、Mac 同步）
                if (!dark)
                {
                    Over(paper, 1.0f);
                    Over(sand, 0.08f);
                }

                // 1. 弥散微光（径向渐变，中心不透明度线性降到边缘为 0）
                double d = Math.Sqrt((x - topX) * (x - topX) + (y - topY) * (y - topY));
                if (d < topR) Over(topColor, topAlpha * (float)(1 - d / topR));
                d = Math.Sqrt((x - botX) * (x - botX) + (y - botY) * (y - botY));
                if (d < botR) Over(bottomColor, bottomAlpha * (float)(1 - d / botR));
                if (!dark)
                {
                    d = Math.Sqrt((x - midX) * (x - midX) + (y - midY) * (y - midY));
                    if (d < midR) Over(centerColor, 0.09f * (float)(1 - d / midR));
                }

                // 2. 点阵：离最近的格点多远（换算成物理像素做抗锯齿）
                if (x >= Origin - 2 && y >= Origin - 2)
                {
                    double gx = Origin + Math.Round((x - Origin) / Step) * Step;
                    double gy = Origin + Math.Round((y - Origin) / Step) * Step;
                    double dp = Math.Sqrt((x - gx) * (x - gx) + (y - gy) * (y - gy)) * scale;
                    double cover = Math.Clamp(DotRadius * scale + 0.5 - dp, 0, 1);
                    if (cover > 0) Over(dotColor, dotAlpha * (float)cover);
                }

                // 3. 两条 1 像素宽的细扫弧
                d = Math.Abs(Math.Sqrt((x - a1X) * (x - a1X) + (y - a1Y) * (y - a1Y)) - a1R) * scale;
                if (d < lineHalf * scale + 0.5) Over(arcColor, arc1Alpha * (float)Math.Clamp(lineHalf * scale + 0.5 - d, 0, 1));
                d = Math.Abs(Math.Sqrt((x - a2X) * (x - a2X) + (y - a2Y) * (y - a2Y)) - a2R) * scale;
                if (d < lineHalf * scale + 0.5) Over(arcColor, arc2Alpha * (float)Math.Clamp(lineHalf * scale + 0.5 - d, 0, 1));

                int i = row + px * 4;
                buf[i] = (byte)(b * 255 + 0.5f);
                buf[i + 1] = (byte)(g * 255 + 0.5f);
                buf[i + 2] = (byte)(r * 255 + 0.5f);
                buf[i + 3] = (byte)(a * 255 + 0.5f);
            }
        });
        return buf;
    }
}
