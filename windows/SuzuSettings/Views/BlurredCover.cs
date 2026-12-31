using System.Runtime.InteropServices.WindowsRuntime;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;

namespace SuzuSettings.Views;

/// <summary>
/// 把一块内容换成轻微虚化的影子，轮廓还认得出（Mac 的 .blur(radius: 2.5).opacity(0.32)）。
/// 系统亚克力的模糊半径固定而且很大，内容会糊成一片，所以拍一张静态图自己模糊。
/// </summary>
public sealed class BlurredCover : Grid
{
    private const double Sigma = 2.5, Faded = 0.38;

    public static readonly DependencyProperty ActiveProperty = DependencyProperty.Register(
        nameof(Active), typeof(bool), typeof(BlurredCover), new PropertyMetadata(false, (d, _) => ((BlurredCover)d).Restart()));

    public static readonly DependencyProperty StampProperty = DependencyProperty.Register(
        nameof(Stamp), typeof(int), typeof(BlurredCover), new PropertyMetadata(0, (d, _) => ((BlurredCover)d).Restart()));

    private readonly Image _image = new() { Stretch = Stretch.Fill, Opacity = Faded };
    private readonly DispatcherTimer _timer = new();
    private int _generation;
    private bool _settled;

    public BlurredCover()
    {
        IsHitTestVisible = false;
        // 放进 Canvas：图片不参与排版，否则它按自己的像素大小把卡片撑宽
        var canvas = new Canvas();
        canvas.Children.Add(_image);
        Children.Add(canvas);
        _timer.Tick += (_, _) =>
        {
            _timer.Stop();
            _ = RefreshAsync();
            if (_settled) return;
            // 下拉框的选中项等要晚一点才排好，再拍一次
            _settled = true;
            _timer.Interval = TimeSpan.FromMilliseconds(600);
            _timer.Start();
        };
        SizeChanged += (_, _) => Restart();
        ActualThemeChanged += (_, _) => Restart();
        Loaded += (_, _) => Restart();
        Unloaded += (_, _) => { ++_generation; _timer.Stop(); };
    }

    /// <summary>放内容的控件：虚化时隐藏。</summary>
    public ContentControl? Host { get; set; }

    public bool Active
    {
        get => (bool)GetValue(ActiveProperty);
        set => SetValue(ActiveProperty, value);
    }

    /// <summary>内容换了就变的数（推理模式），变了重拍。</summary>
    public int Stamp
    {
        get => (int)GetValue(StampProperty);
        set => SetValue(StampProperty, value);
    }

    private void Restart()
    {
        ++_generation;
        _timer.Stop();
        if (Host == null) return;
        Host.Opacity = Active ? 0 : 1;
        if (!Active) _image.Source = null;
        if (!Active || !IsLoaded) return;
        _settled = false;
        _timer.Interval = TimeSpan.FromMilliseconds(40);
        _timer.Start();
    }

    private async Task RefreshAsync()
    {
        int gen = _generation;
        try
        {
            if (Host?.Content is not FrameworkElement body || body.ActualWidth < 1) return;
            // 拍图按画出来的边界取范围：内容要有透明背景，四周的留白才算进去；里面也不能有伸出去的东西
            var shot = new RenderTargetBitmap();
            await shot.RenderAsync(body);
            int w = shot.PixelWidth, h = shot.PixelHeight;
            if (w < 1 || h < 1) return;
            byte[] pixels = (await shot.GetPixelsAsync()).ToArray();
            double scale = XamlRoot?.RasterizationScale ?? 1;
            await Task.Run(() => Blur(pixels, w, h, Sigma * scale));
            if (gen != _generation) return;
            var bmp = new WriteableBitmap(w, h);
            using (Stream s = bmp.PixelBuffer.AsStream()) s.Write(pixels, 0, pixels.Length);
            bmp.Invalidate();
            _image.Width = ActualWidth;
            _image.Height = ActualHeight;
            _image.Source = bmp;
        }
        catch (Exception ex)
        {
            Models.ErrorLog.Write(nameof(BlurredCover), ex);
            // 拍不成就直接淡显内容
            if (gen == _generation && Active && Host != null) Host.Opacity = 0.2;
        }
    }

    /// <summary>三次方框模糊近似高斯模糊。像素是预乘 BGRA，四个通道一样算。</summary>
    private static void Blur(byte[] px, int w, int h, double sigma)
    {
        int r = Math.Max(1, (int)Math.Round((Math.Sqrt(4 * sigma * sigma + 1) - 1) / 2));
        var tmp = new byte[px.Length];
        for (int pass = 0; pass < 3; pass++)
        {
            Parallel.For(0, h, y => Box(px, tmp, y * w * 4, 4, w, r));
            Parallel.For(0, w, x => Box(tmp, px, x * 4, w * 4, h, r));
        }
    }

    private static void Box(byte[] src, byte[] dst, int start, int step, int n, int r)
    {
        int size = 2 * r + 1;
        for (int c = 0; c < 4; c++)
        {
            int at = start + c, sum = 0;
            for (int i = 0; i <= r && i < n; i++) sum += src[at + i * step];
            for (int i = 0; i < n; i++)
            {
                dst[at + i * step] = (byte)((sum + r) / size);
                if (i + r + 1 < n) sum += src[at + (i + r + 1) * step];
                if (i - r >= 0) sum -= src[at + (i - r) * step];
            }
        }
    }
}
