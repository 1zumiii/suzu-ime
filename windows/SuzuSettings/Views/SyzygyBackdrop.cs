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
    private readonly DispatcherQueueTimer _debounce;
    private int _generation;

    public SyzygyBackdrop()
    {
        IsHitTestVisible = false;
        Children.Add(_image);
        _debounce = DispatcherQueue.GetForCurrentThread().CreateTimer();
        _debounce.Interval = TimeSpan.FromMilliseconds(120);
        _debounce.IsRepeating = false;
        _debounce.Tick += (_, _) => _ = RedrawAsync();
        SizeChanged += (_, _) => Schedule();
        ActualThemeChanged += (_, _) => Schedule();
        RegisterPropertyChangedCallback(VisibilityProperty, (_, _) => Schedule());
        Loaded += (_, _) =>
        {
            if (XamlRoot != null) XamlRoot.Changed += (_, _) => Schedule();
            Schedule();
        };
    }

    private void Schedule()
    {
        if (Visibility != Visibility.Visible) return;
        _debounce.Stop();
        _debounce.Start();
    }

    private async Task RedrawAsync()
    {
        double w = ActualWidth, h = ActualHeight;
        if (w < 1 || h < 1 || Visibility != Visibility.Visible) return;
        double scale = XamlRoot?.RasterizationScale ?? 1.0;
        int pw = (int)Math.Ceiling(w * scale), ph = (int)Math.Ceiling(h * scale);
        bool dark = ActualTheme == ElementTheme.Dark;
        int gen = ++_generation;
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
    }

    private readonly record struct Rgb(float R, float G, float B);

    /// <summary>画出预乘 BGRA 像素。坐标按逻辑像素计算，与 Mac 的点数一致。</summary>
    internal static byte[] Render(int pw, int ph, double scale, double w, double h, bool dark)
    {
        var purple = new Rgb(0.45f, 0.31f, 0.85f);
        var lilac = new Rgb(0.73f, 0.63f, 1.0f);
        var indigo = new Rgb(0.39f, 0.40f, 0.95f);
        Rgb topColor = dark ? new Rgb(0.61f, 0.48f, 0.97f) : purple;
        float topAlpha = dark ? 0.14f : 0.16f, bottomAlpha = dark ? 0.11f : 0.13f;
        Rgb dotColor = dark ? lilac : purple;
        // 比 Mac 略重：Windows 多是 100%～150% 缩放，同样点数画出的点比 Retina 上细，看着发虚（取 Mac 与加重版的中间值）
        float dotAlpha = dark ? 0.145f : 0.21f;
        Rgb arcColor = dark ? lilac : purple;
        float arc1Alpha = dark ? 0.18f : 0.21f, arc2Alpha = dark ? 0.13f : 0.16f;

        double topX = w * 0.84, topY = h * 0.14, topR = w * 0.62;
        double botX = w * 0.14, botY = h * 0.88, botR = w * 0.56;
        double a1X = w * 0.86, a1Y = h * 0.14, a1R = w * 0.50;
        double a2X = w * 0.05, a2Y = h * 0.95, a2R = w * 0.58;
        const double step = 18, origin = 10, dotR = 0.97, lineHalf = 0.5;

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

                // 0. 浅色：极淡冷紫底晕
                if (!dark) Over(purple, 0.035f);

                // 1. 两团弥散微光（径向渐变，中心不透明度线性降到边缘为 0）
                double d = Math.Sqrt((x - topX) * (x - topX) + (y - topY) * (y - topY));
                if (d < topR) Over(topColor, topAlpha * (float)(1 - d / topR));
                d = Math.Sqrt((x - botX) * (x - botX) + (y - botY) * (y - botY));
                if (d < botR) Over(indigo, bottomAlpha * (float)(1 - d / botR));

                // 2. 点阵：离最近的格点多远（换算成物理像素做抗锯齿）
                if (x >= origin - 2 && y >= origin - 2)
                {
                    double gx = origin + Math.Round((x - origin) / step) * step;
                    double gy = origin + Math.Round((y - origin) / step) * step;
                    double dp = Math.Sqrt((x - gx) * (x - gx) + (y - gy) * (y - gy)) * scale;
                    double cover = Math.Clamp(dotR * scale + 0.5 - dp, 0, 1);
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
