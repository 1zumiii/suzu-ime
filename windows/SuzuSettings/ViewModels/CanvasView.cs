namespace SuzuSettings.ViewModels;

/// <summary>
/// 绘境画布的视口：缩放倍数和候选框在画布上的位置。100% 是候选框的实际大小。
/// “适合窗口”时自动缩到放得下（不放大）；缩放或平移过之后由用户决定，画布变大变小时位置相对画布中心不变。
/// 不依赖界面，便于测试。长度单位是 DIP。
/// </summary>
public sealed class CanvasView
{
    public const double Min = 0.25, Max = 4;
    private const double Keep = 48;  // 平移到头时，候选框至少还露出这么多
    private const double Gap = 20;   // 适合窗口时，画面离边缘至少这么远

    public bool IsFit { get; private set; } = true;
    public double Zoom { get; private set; } = 1;

    /// <summary>候选框中心相对画布中心的偏移。</summary>
    public double OffsetX { get; private set; }
    public double OffsetY { get; private set; }

    /// <summary>
    /// 引擎按几倍出图：跟着缩放走，文字才清楚；最多两倍，再大就拉伸，免得动画跟不上。
    /// 按 0.25 一档，连续缩放时不必每一下都换尺寸。
    /// </summary>
    public double RenderScale => IsFit ? 1 : Math.Clamp(Math.Ceiling(Zoom * 4 - 1e-6) / 4, 1, 2);

    public void Fit() => IsFit = true;

    /// <summary>缩放到指定倍数，候选框回到正中。</summary>
    public void SetZoom(double zoom)
    {
        IsFit = false;
        Zoom = Math.Clamp(zoom, Min, Max);
        OffsetX = OffsetY = 0;
    }

    /// <summary>以 (x, y)（相对画布中心）为不动点缩放。</summary>
    public void ZoomBy(double factor, double x, double y)
    {
        double next = Math.Clamp(Zoom * factor, Min, Max);
        OffsetX = x - (x - OffsetX) * next / Zoom;
        OffsetY = y - (y - OffsetY) * next / Zoom;
        Zoom = next;
        IsFit = false;
    }

    public void PanBy(double dx, double dy)
    {
        OffsetX += dx;
        OffsetY += dy;
        IsFit = false;
    }

    /// <summary>
    /// 算出预览图左上角的位置和每像素多少 DIP。width、height 是画布大小，imageW、imageH 是预览图的像素数，
    /// raster 是屏幕缩放。平移到头时候选框仍露出一截，不会拖丢，放大后两头也都看得到。
    /// </summary>
    public (double Left, double Top, double Unit) Place(double width, double height, double imageW, double imageH, CanvasPanel panel, double raster)
    {
        double cx = panel.X + panel.W / 2, cy = panel.Y + panel.H / 2, unit, left, top;
        if (IsFit)
        {
            unit = Math.Min(1 / panel.Scale, Math.Min(Math.Max(40, width - Gap * 2) / imageW, Math.Max(40, height - Gap * 2) / imageH));
            // 候选框居中；四周的光影放不下时整体挪一点
            left = Within(width, cx * unit, imageW * unit);
            top = Within(height, cy * unit, imageH * unit);
            Zoom = unit * panel.Scale;
            OffsetX = left + cx * unit - width / 2;
            OffsetY = top + cy * unit - height / 2;
        }
        else
        {
            unit = Zoom / panel.Scale;
            double maxX = Reach(width, panel.W * unit), maxY = Reach(height, panel.H * unit);
            OffsetX = Math.Clamp(OffsetX, -maxX, maxX);
            OffsetY = Math.Clamp(OffsetY, -maxY, maxY);
            left = width / 2 + OffsetX - cx * unit;
            top = height / 2 + OffsetY - cy * unit;
        }
        // 对齐物理像素，文字才不会发虚
        return (Math.Round(left * raster) / raster, Math.Round(top * raster) / raster, unit);
    }

    /// <summary>候选框中心最多能离画布中心多远：整个移出去，只留 Keep 宽的一截。</summary>
    private static double Reach(double room, double length) => room / 2 + Math.Max(0, length / 2 - Keep);

    private static double Within(double room, double center, double length) =>
        Math.Clamp(room / 2 - center, Math.Min(Gap, room - Gap - length), Math.Max(Gap, room - Gap - length));
}
