using System.Runtime.InteropServices.WindowsRuntime;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using Windows.UI;

namespace SuzuSettings.Views;

/// <summary>
/// 浅色/深色切换的半色调擦除：以星图底纹的点阵（18 像素间距）为格，点从左到右依次长大、连成一片盖住窗口，
/// 盖满后换外观并停一会（底纹在遮挡下按新外观重画），再从左到右依次缩小消失。
/// 同一列的点一样大，所以每列只是在预先画好的十几张“不同点大小”的竖条图之间切换，不逐帧重画整个窗口。
/// </summary>
public sealed class DotWipe
{
    private const double Step = 18, Origin = 10;
    private const int Levels = 14;                 // 0 为没有点，Levels 为整格填满
    private const double CoverMs = 430, HoldMs = 180, RevealMs = 430;
    private const double Spread = 0.45;            // 过渡带宽度（占整体进度），越大点的大小变化越平缓

    private readonly Canvas _layer;
    private readonly Image[] _columns;
    private readonly ImageSource[] _strips;
    private readonly double[] _columnX;
    private readonly double _width;
    private readonly Action _covered;
    private readonly DateTime _start = DateTime.UtcNow;
    private bool _switched;
    private bool _done;

    private DotWipe(Canvas layer, double w, double h, double scale, Color fill, Action covered)
    {
        _layer = layer;
        _width = w;
        _covered = covered;
        _strips = new ImageSource[Levels + 1];
        for (int k = 0; k <= Levels; k++) _strips[k] = RenderStrip(k, h, scale, fill);

        // 第 i 列覆盖 [Origin - Step/2 + i*Step, 再加一个 Step)，点心在 Origin + i*Step，与底纹的点重合
        int n = (int)Math.Ceiling((w - (Origin - Step / 2)) / Step) + 1;
        _columns = new Image[n];
        _columnX = new double[n];
        layer.Children.Clear();
        for (int i = 0; i < n; i++)
        {
            double left = Origin - Step / 2 + (i - 1) * Step;
            var img = new Image { Width = Step, Height = h, Stretch = Stretch.Fill, Source = _strips[0] };
            Canvas.SetLeft(img, left);
            layer.Children.Add(img);
            _columns[i] = img;
            _columnX[i] = left + Step / 2;
        }
        layer.Visibility = Visibility.Visible;
    }

    /// <summary>开始擦除。盖满时调用 covered（在那里换外观）。返回的对象可用 Cancel 提前结束。</summary>
    public static DotWipe Start(Canvas layer, double w, double h, double scale, Color fill, Action covered)
    {
        var wipe = new DotWipe(layer, w, h, scale, fill, covered);
        CompositionTarget.Rendering += wipe.OnFrame;
        return wipe;
    }

    /// <summary>被新的切换打断：立即收起（若还没换外观，先换）。</summary>
    public void Cancel()
    {
        if (_done) return;
        if (!_switched)
        {
            _switched = true;
            _covered();
        }
        Finish();
    }

    private void Finish()
    {
        _done = true;
        CompositionTarget.Rendering -= OnFrame;
        _layer.Children.Clear();
        _layer.Visibility = Visibility.Collapsed;
    }

    private static double Smooth(double t) => t * t * (3 - 2 * t);

    private void OnFrame(object? sender, object e)
    {
        if (_done) return;
        double ms = (DateTime.UtcNow - _start).TotalMilliseconds;
        bool reveal = ms >= CoverMs + HoldMs;
        double t = reveal ? (ms - CoverMs - HoldMs) / RevealMs : ms / CoverMs;
        t = Math.Clamp(t, 0, 1);

        if (!reveal && t >= 1 && !_switched)
        {
            _switched = true;
            _covered();
        }
        if (reveal && t >= 1)
        {
            Finish();
            return;
        }

        // 每列的进度：波前从左往右推，过渡带内点的大小平滑变化
        double front = Smooth(t) * (1 + Spread);
        for (int i = 0; i < _columns.Length; i++)
        {
            double x = Math.Clamp(_columnX[i] / _width, 0, 1);
            double p = Math.Clamp((front - x) / Spread, 0, 1);
            if (reveal) p = 1 - p;
            int level = (int)Math.Round(Smooth(p) * Levels);
            ImageSource src = _strips[level];
            if (!ReferenceEquals(_columns[i].Source, src)) _columns[i].Source = src;
        }
    }

    // 一列竖条：宽一格，点心在格中央、纵向每 Step 一个（与底纹对齐）。k 级点半径从 0 长到足以连成一片
    private static ImageSource RenderStrip(int k, double h, double scale, Color fill)
    {
        int pw = Math.Max(1, (int)Math.Ceiling(Step * scale));
        int ph = Math.Max(1, (int)Math.Ceiling(h * scale));
        var bmp = new WriteableBitmap(pw, ph);
        var buf = new byte[pw * ph * 4];
        if (k > 0)
        {
            double full = Step * Math.Sqrt(0.5) + 0.6;            // 半径到这里相邻四点的空隙也盖住了
            double r = k >= Levels ? double.MaxValue : full * k / Levels;
            double cx = Step / 2;
            float fa = fill.A / 255f;
            for (int py = 0; py < ph; py++)
            {
                double y = (py + 0.5) / scale;
                double cy = Origin + Math.Round((y - Origin) / Step) * Step;
                int row = py * pw * 4;
                for (int px = 0; px < pw; px++)
                {
                    double cover;
                    if (r == double.MaxValue)
                    {
                        cover = 1;
                    }
                    else
                    {
                        double x = (px + 0.5) / scale;
                        // 最近的点心可能在上下相邻的格里（大点会伸进来）
                        double d = Math.Sqrt((x - cx) * (x - cx) + Math.Min((y - cy) * (y - cy),
                            Math.Min((y - cy - Step) * (y - cy - Step), (y - cy + Step) * (y - cy + Step))));
                        // 左右相邻列的点由那一列自己画；大点伸到本列的部分在这里补上，避免列间出现竖缝
                        double dl = Math.Sqrt((x - cx + Step) * (x - cx + Step) + (y - cy) * (y - cy));
                        double dr = Math.Sqrt((x - cx - Step) * (x - cx - Step) + (y - cy) * (y - cy));
                        d = Math.Min(d, Math.Min(dl, dr));
                        cover = Math.Clamp((r - d) * scale + 0.5, 0, 1);
                    }
                    if (cover <= 0) continue;
                    float a = (float)cover * fa;
                    int i = row + px * 4;
                    buf[i] = (byte)(fill.B * a + 0.5f);
                    buf[i + 1] = (byte)(fill.G * a + 0.5f);
                    buf[i + 2] = (byte)(fill.R * a + 0.5f);
                    buf[i + 3] = (byte)(255 * a + 0.5f);
                }
            }
        }
        using (Stream s = bmp.PixelBuffer.AsStream()) s.Write(buf, 0, buf.Length);
        bmp.Invalidate();
        return bmp;
    }
}
