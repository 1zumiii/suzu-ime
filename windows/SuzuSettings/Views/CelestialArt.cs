using System.Numerics;
using System.Runtime.InteropServices.WindowsRuntime;
using Microsoft.UI.Composition;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Hosting;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using Microsoft.UI.Xaml.Shapes;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Windows.UI.ViewManagement;

namespace SuzuSettings.Views;

/// <summary>
/// 推理卡片背后的天象：原初一道地平星弧，交织三弧日食，汇流三道弧汇入日食金环。照 Mac 的 SyzygyCardArt 与 HenosisCelestialArt。
/// WinUI 没有锥形渐变，所以在后台线程逐点画进位图；光晕单独一张，明暗呼吸由合成器做，不占界面线程。
/// </summary>
public sealed class CelestialArt : Grid
{
    /// <summary>天象按卡片高度缩放，内容多的卡片不跟着无限放大。</summary>
    private const double MaxArtHeight = 300;

    public static readonly DependencyProperty ModeProperty = DependencyProperty.Register(
        nameof(Mode), typeof(int), typeof(CelestialArt), new PropertyMetadata(-1, (d, _) => ((CelestialArt)d).Schedule(true)));

    private readonly Image _halo = new() { Stretch = Stretch.Fill }, _body = new() { Stretch = Stretch.Fill };
    private readonly DispatcherQueueTimer _debounce;
    private readonly UISettings _settings = new();
    private int _generation;

    public CelestialArt()
    {
        IsHitTestVisible = false;
        Children.Add(_halo);
        Children.Add(_body);
        _debounce = DispatcherQueue.GetForCurrentThread().CreateTimer();
        _debounce.Interval = TimeSpan.FromMilliseconds(100);
        _debounce.IsRepeating = false;
        _debounce.Tick += (_, _) => _ = RedrawAsync();
        SizeChanged += (_, _) => Schedule(_body.Source == null);
        ActualThemeChanged += (_, _) => Schedule(true);
        Loaded += (_, _) => Schedule(true);
        Unloaded += (_, _) => { ++_generation; _debounce.Stop(); };
    }

    public int Mode
    {
        get => (int)GetValue(ModeProperty);
        set => SetValue(ModeProperty, value);
    }

    private void Schedule(bool now)
    {
        ++_generation;
        _debounce.Stop();
        if (!IsLoaded || Mode < 0) return;
        if (now) _ = RedrawAsync();
        else _debounce.Start();
    }

    private async Task RedrawAsync()
    {
        double w = ActualWidth, h = ActualHeight;
        if (w < 1 || h < 1) return;
        double scale = XamlRoot?.RasterizationScale ?? 1;
        int pw = (int)Math.Ceiling(w * scale), ph = (int)Math.Ceiling(h * scale), mode = Mode, gen = _generation;
        bool dark = ThemeBrushes.IsDark(this);
        try
        {
            var (halo, body) = await Task.Run(() => Render(mode, pw, ph, scale, w, Math.Min(h, MaxArtHeight), dark));
            if (gen != _generation) return;
            _halo.Source = Bitmap(halo, pw, ph);
            _body.Source = Bitmap(body, pw, ph);
            Breathe(mode != ModelsViewModel.SyzygyMode && _settings.AnimationsEnabled);
        }
        catch (Exception ex)
        {
            Models.ErrorLog.Write(nameof(CelestialArt), ex);
        }
    }

    private static WriteableBitmap Bitmap(byte[] pixels, int w, int h)
    {
        var bmp = new WriteableBitmap(w, h);
        using (Stream s = bmp.PixelBuffer.AsStream()) s.Write(pixels, 0, pixels.Length);
        bmp.Invalidate();
        return bmp;
    }

    private void Breathe(bool on)
    {
        Visual v = ElementCompositionPreview.GetElementVisual(_halo);
        v.StopAnimation("Opacity");
        v.Opacity = 1;
        if (!on) return;
        ScalarKeyFrameAnimation a = v.Compositor.CreateScalarKeyFrameAnimation();
        a.InsertKeyFrame(0, 0.82f);
        a.InsertKeyFrame(0.5f, 1);
        a.InsertKeyFrame(1, 0.82f);
        a.Duration = TimeSpan.FromSeconds(5.4);
        a.IterationBehavior = AnimationIterationBehavior.Forever;
        v.StartAnimation("Opacity", a);
    }

    // ---- 出图

    private readonly record struct Paint(float R, float G, float B, float A)
    {
        public Paint Fade(double k) => this with { A = (float)(A * k) };

        /// <summary>按预乘颜色插值，渐变到透明时不发灰。</summary>
        public Vector4 Mix(Paint to, double t)
        {
            float u = (float)Math.Clamp(t, 0, 1);
            return Vector4.Lerp(new Vector4(R * A, G * A, B * A, A), new Vector4(to.R * to.A, to.G * to.A, to.B * to.A, to.A), u);
        }
    }

    private static Paint C(double r, double g, double b, double a = 1) => new((float)r, (float)g, (float)b, (float)a);

    private static Paint C(Windows.UI.Color c, double a = 1) => new(c.R / 255f, c.G / 255f, c.B / 255f, (float)a);

    private static readonly Paint Clear = C(0, 0, 0, 0);

    private delegate Vector4 Layer(double x, double y);

    private static Vector4 Ramp((double At, Paint C)[] stops, double t)
    {
        for (int i = 1; i < stops.Length; i++)
        {
            if (t <= stops[i].At) return stops[i - 1].C.Mix(stops[i].C, (t - stops[i - 1].At) / (stops[i].At - stops[i - 1].At));
        }
        return stops[^1].C.Mix(stops[^1].C, 0);
    }

    private static Layer Radial(double cx, double cy, double r, params (double, Paint)[] stops) => (x, y) =>
    {
        double d = Math.Sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy)) / r;
        return d >= 1 ? default : Ramp(stops, d);
    };

    /// <summary>圆内才画，边缘做抗锯齿。</summary>
    private static Layer Inside(double cx, double cy, double r, double scale, Layer inner) => (x, y) =>
    {
        double cover = Math.Clamp((r - Math.Sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy))) * scale + 0.5, 0, 1);
        return cover <= 0 ? default : inner(x, y) * (float)cover;
    };

    /// <summary>一段弧：peakDeg 处最亮，向两侧各铺开 left、right 度后消失。</summary>
    private static Layer Arc(double cx, double cy, double r, double peakDeg, double left, double right, double width, double scale,
        Paint peak, Paint mid, Paint tail) => (x, y) =>
    {
        double off = Math.Abs(Math.Sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy)) - r);
        double cover = Math.Clamp((width / 2 - off) * scale + 0.5, 0, 1);
        if (cover <= 0) return default;
        double diff = Math.IEEERemainder(Math.Atan2(y - cy, x - cx) * 180 / Math.PI - peakDeg, 360);
        double t = Math.Abs(diff) / (diff < 0 ? left : right);
        if (t >= 1) return default;
        Vector4 c = t < 0.24 ? peak.Mix(mid, t / 0.24) : t < 0.58 ? mid.Mix(tail, (t - 0.24) / 0.34) : tail.Mix(tail.Fade(0), (t - 0.58) / 0.42);
        return c * (float)cover;
    };

    /// <summary>沿弧线方向拉长的一点微芒。</summary>
    private static Layer Glint(double cx, double cy, double deg, double sx, double sy, double r, params (double, Paint)[] stops)
    {
        double a = (deg + 90) * Math.PI / 180, cos = Math.Cos(a), sin = Math.Sin(a);
        Layer dot = Radial(0, 0, r, stops);
        return (x, y) => dot(((x - cx) * cos + (y - cy) * sin) / sx, (-(x - cx) * sin + (y - cy) * cos) / sy);
    }

    private static (byte[] Halo, byte[] Body) Render(int mode, int pw, int ph, double scale, double w, double h, bool dark)
    {
        var (halo, body) = mode switch
        {
            ModelsViewModel.HenosisMode => Henosis(w, h, scale, dark),
            ModelsViewModel.SyzygyMode => Syzygy(w, h, scale, dark),
            _ => Arche(w, h, scale, dark),
        };
        return (Draw(new[] { halo }, pw, ph, scale), Draw(body, pw, ph, scale));
    }

    private static byte[] Draw(Layer[] layers, int pw, int ph, double scale)
    {
        var buf = new byte[pw * ph * 4];
        Parallel.For(0, ph, py =>
        {
            double y = (py + 0.5) / scale;
            for (int px = 0; px < pw; px++)
            {
                double x = (px + 0.5) / scale;
                Vector4 c = default;
                foreach (Layer layer in layers)
                {
                    Vector4 s = layer(x, y);
                    if (s.W > 0) c = s + c * (1 - s.W);
                }
                if (c.W <= 0) continue;
                int i = (py * pw + px) * 4;
                buf[i] = (byte)(c.Z * 255 + 0.5f);
                buf[i + 1] = (byte)(c.Y * 255 + 0.5f);
                buf[i + 2] = (byte)(c.X * 255 + 0.5f);
                buf[i + 3] = (byte)(c.W * 255 + 0.5f);
            }
        });
        return buf;
    }

    /// <summary>过焦点 (fx, fy)、切点角度为 deg 的圆的圆心。</summary>
    private static (double X, double Y) Center(double fx, double fy, double r, double deg) =>
        (fx - r * Math.Cos(deg * Math.PI / 180), fy - r * Math.Sin(deg * Math.PI / 180));

    private static (Layer, Layer[]) Arche(double w, double h, double s, bool dark)
    {
        double fx = w * 0.83, fy = h * 0.30, r = h * 0.96;
        const double deg = -80;
        var (cx, cy) = Center(fx, fy, r, deg);
        Paint accent = C(TierPalette.Accent(false)), soft = C(TierPalette.PurpleSoft), white = C(1, 1, 1), glow = dark ? soft : accent;
        Paint bloom = glow.Fade(dark ? 0.22 : 0.20), line = dark ? white : accent;
        return (Radial(fx, fy, h * 0.41, (0, glow.Fade(dark ? 0.24 : 0.20)), (0.48, C(TierPalette.Purple, dark ? 0.09 : 0.08)), (1, Clear)), new[]
        {
            Inside(cx, cy, r, s, Radial(fx - h * 0.05, fy + h * 0.16, h * 0.68,
                (0, dark ? C(0.11, 0.10, 0.17, 0.36) : C(0.88, 0.90, 0.97, 0.75)), (1, Clear))),
            Arc(cx, cy, r, deg, 32, 24, 3.4, s, bloom, bloom.Fade(0.32), Clear),
            Arc(cx, cy, r, deg, 72, 36, 1.15, s, dark ? C(0.93, 0.90, 1.0, 0.86) : accent.Fade(0.85), line.Fade(0.28), line.Fade(0.08)),
            Radial(fx, fy, h * 0.022, (0, white.Fade(0.90)), (0.55, soft.Fade(0.38)), (1, Clear)),
        });
    }

    private static (Layer, Layer[]) Syzygy(double w, double h, double s, bool dark)
    {
        double fx = w * 0.82, fy = h * 0.29, r1 = h * 0.82, r2 = h * 0.72, r3 = h * 0.50;
        const double a1 = -76.5, a2 = -22.7, a3 = -125.4;
        var (x1, y1) = Center(fx, fy, r1, a1);
        var (x2, y2) = Center(fx, fy, r2, a2);
        var (x3, y3) = Center(fx, fy, r3, a3);
        Paint accent = C(TierPalette.Accent(dark)), line = dark ? C(1, 1, 1) : accent;
        Paint peak = dark ? C(0.96, 0.84, 0.70, 0.58) : C(0.80, 0.54, 0.24, 0.62), mid = line.Fade(dark ? 0.24 : 0.28), tail = line.Fade(dark ? 0.10 : 0.12);
        Paint bloom = dark ? C(0.96, 0.78, 0.58, 0.28) : C(0.94, 0.68, 0.34, 0.30);
        Layer planet = dark
            ? Radial(fx - h * 0.06, fy + h * 0.16, h * 0.72, (0, C(0.12, 0.11, 0.18, 0.32)), (0.45, C(0.14, 0.13, 0.20, 0.16)), (1, Clear))
            : Radial(fx - h * 0.06, fy + h * 0.16, h * 0.72, (0, C(0.855, 0.896, 0.968, 0.88)), (0.48, C(0.895, 0.926, 0.980, 0.48)), (1, Clear));
        return (Radial(fx - h * 0.02, fy - h * 0.015, h * (dark ? 0.42 : 0.45),
            (0, dark ? C(0.94, 0.78, 0.62, 0.36) : C(0.96, 0.72, 0.40, 0.36)), (0.47, accent.Fade(0.14)), (1, Clear)), new[]
        {
            Arc(x2, y2, r2, a2, 62, 10, 1, s, peak, mid, tail),
            Arc(x3, y3, r3, a3, 10, 50, 1, s, peak, mid, tail),
            Inside(x1, y1, r1, s, planet),
            Arc(x1, y1, r1, a1, 26, 18, 3.8, s, bloom, bloom.Fade(0.35), Clear),
            Arc(x1, y1, r1, a1, 66, 30, 1.25, s, dark ? C(1, 0.92, 0.80, 0.92) : C(0.86, 0.58, 0.22, 0.90), line.Fade(0.36), line.Fade(dark ? 0.12 : 0.14)),
            Glint(fx, fy, a1, 1.8, 0.7, h * 0.026, (0, dark ? C(1, 0.96, 0.90, 0.72) : C(1, 1, 1, 0.90)),
                (0.45, dark ? C(0.96, 0.78, 0.60, 0.28) : C(0.94, 0.74, 0.46, 0.36)), (1, Clear)),
        });
    }

    private static (Layer, Layer[]) Henosis(double w, double h, double s, bool dark)
    {
        double fx = w * 0.82, fy = h * 0.27, ring = Math.Min(h * 0.145, 36), r1 = h * 0.88, r2 = h * 0.72, r3 = h * 0.56;
        const double a1 = -74, a2 = -18, a3 = -132, gem = -42;
        var (x1, y1) = Center(fx, fy, r1, a1);
        var (x2, y2) = Center(fx, fy, r2, a2);
        var (x3, y3) = Center(fx, fy, r3, a3);
        Paint gold = C(TierPalette.Gold), purple = C(TierPalette.Purple), violet = dark ? C(TierPalette.PurpleSoft) : C(TierPalette.Accent(false));
        Paint partner = dark ? C(0.44, 0.72, 0.95) : C(0.69, 0.55, 0.88), join = (dark ? C(0.96, 0.88, 0.74) : C(0.80, 0.54, 0.20)).Fade(0.68);
        Paint rim = (dark ? gold : C(0.92, 0.64, 0.24)).Fade(dark ? 0.30 : 0.28);
        Layer halo = dark
            ? Radial(fx, fy, h * 0.61, (0, gold.Fade(0.39)), (0.26, C(0.85, 0.62, 0.44, 0.18)), (0.56, purple.Fade(0.14)), (1, Clear))
            : Radial(fx, fy, h * 0.61, (0, C(0.96, 0.74, 0.36, 0.34)), (0.48, purple.Fade(0.12)), (1, Clear));
        Layer planet = dark
            ? Radial(fx - h * 0.06, fy + h * 0.15, h * 0.72, (0, C(0.11, 0.10, 0.17, 0.38)), (0.45, C(0.13, 0.11, 0.19, 0.18)), (1, Clear))
            : Radial(fx - h * 0.06, fy + h * 0.15, h * 0.72, (0, C(0.96, 0.93, 0.88, 0.84)), (1, Clear));
        Layer core = dark
            ? Radial(fx, fy, ring + 1, (0, C(0.10, 0.09, 0.15, 0.92)), (0.72, C(0.14, 0.12, 0.20, 0.76)), (1, gold.Fade(0.18)))
            : Radial(fx, fy, ring + 1, (0, C(0.99, 0.97, 0.93, 0.92)), (0.75, C(0.97, 0.91, 0.80, 0.72)), (1, C(TierPalette.GoldDeep, 0.24)));
        Paint glow = gold.Fade(dark ? 0.24 : 0.22);
        return (halo, new[]
        {
            Arc(fx, fy, ring * 2.55, -50, 135, 110, 0.9, s, (dark ? gold : C(0.78, 0.54, 0.18)).Fade(dark ? 0.24 : 0.22), violet.Fade(0.12), Clear),
            Arc(x2, y2, r2, a2, 66, 14, 1.1, s, join, partner.Fade(dark ? 0.36 : 0.34), partner.Fade(0.08)),
            Arc(x3, y3, r3, a3, 14, 58, 1.1, s, join, violet.Fade(0.36), purple.Fade(0.08)),
            Inside(x1, y1, r1, s, planet),
            Arc(x1, y1, r1, a1, 32, 22, 4, s, rim, rim.Fade(0.32), Clear),
            Arc(x1, y1, r1, a1, 74, 36, 1.3, s, dark ? C(1, 0.94, 0.82, 0.95) : C(0.84, 0.56, 0.18, 0.92),
                (dark ? gold : C(0.84, 0.58, 0.24)).Fade(0.42), violet.Fade(0.14)),
            Arc(fx, fy, ring, 0, 1e6, 1e6, 4.5, s, glow, glow, glow),
            Inside(fx, fy, ring, s, core),
            Arc(fx, fy, ring, gem, 175, 175, 1.35, s, dark ? C(1, 0.97, 0.90, 0.98) : C(0.86, 0.58, 0.18, 0.95),
                (dark ? gold : C(0.84, 0.60, 0.24)).Fade(0.55), violet.Fade(0.22)),
            Glint(fx + ring * Math.Cos(gem * Math.PI / 180), fy + ring * Math.Sin(gem * Math.PI / 180), gem, 2, 0.68, h * 0.032,
                (0, C(1, 1, 1, dark ? 0.94 : 0.98)), (0.42, gold.Fade(0.45)), (1, Clear)),
        });
    }
}

/// <summary>汇流的流光条：一段紫金渐变缓缓流过。下载 Ennoia 时兼作进度条。</summary>
public sealed class HenosisFlowBar : Grid
{
    public static readonly DependencyProperty PercentProperty = DependencyProperty.Register(
        nameof(Percent), typeof(double), typeof(HenosisFlowBar), new PropertyMetadata(100.0, (d, _) => ((HenosisFlowBar)d).Arrange(false)));

    private readonly Grid _fill = new() { HorizontalAlignment = HorizontalAlignment.Left };
    private readonly Rectangle _flow = new();
    private double _flowWidth;

    public HenosisFlowBar()
    {
        Height = 7;
        CornerRadius = _fill.CornerRadius = new CornerRadius(3.5);
        // 首尾同色，连着铺两段就能无缝循环
        var colors = new[] { TierPalette.Purple, TierPalette.PurpleSoft, TierPalette.Gold, TierPalette.Rgb(0xA7, 0x8B, 0xFA) };
        var brush = new LinearGradientBrush { StartPoint = new Windows.Foundation.Point(0, 0), EndPoint = new Windows.Foundation.Point(1, 0) };
        for (int i = 0; i <= 8; i++) brush.GradientStops.Add(new GradientStop { Color = colors[i % 4], Offset = i / 8.0 });
        _flow.Fill = brush;
        var canvas = new Canvas();   // Canvas 不裁子元素，圆角由外层裁
        canvas.Children.Add(_flow);
        _fill.Children.Add(canvas);
        Children.Add(_fill);
        ElementCompositionPreview.SetIsTranslationEnabled(_flow, true);
        SizeChanged += (_, _) => Arrange(true);
        Loaded += (_, _) => Arrange(true);
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetAccessibilityView(this, Microsoft.UI.Xaml.Automation.Peers.AccessibilityView.Raw);
    }

    public double Percent
    {
        get => (double)GetValue(PercentProperty);
        set => SetValue(PercentProperty, value);
    }

    private void Arrange(bool resized)
    {
        double w = ActualWidth;
        if (w < 1) return;
        _fill.Width = w * Math.Clamp(Percent, 0, 100) / 100;
        // 圆角只裁画面，渐变条的两倍宽仍会算进拍图的边界（BlurredCover），这里按大小裁掉
        Clip = new RectangleGeometry { Rect = new Windows.Foundation.Rect(0, 0, w, Height) };
        if (!resized || Math.Abs(w - _flowWidth) < 0.5) return;
        _flowWidth = w;
        _flow.Width = w * 2;
        _flow.Height = Height;
        Visual v = ElementCompositionPreview.GetElementVisual(_flow);
        v.StopAnimation("Translation.X");
        if (!new UISettings().AnimationsEnabled) return;
        ScalarKeyFrameAnimation a = v.Compositor.CreateScalarKeyFrameAnimation();
        a.InsertKeyFrame(0, 0);
        a.InsertKeyFrame(1, (float)-w, v.Compositor.CreateLinearEasingFunction());
        a.Duration = TimeSpan.FromSeconds(6);
        a.IterationBehavior = AnimationIterationBehavior.Forever;
        v.StartAnimation("Translation.X", a);
    }
}
