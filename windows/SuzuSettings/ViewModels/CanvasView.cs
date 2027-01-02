namespace SuzuSettings.ViewModels;

/// <summary>
/// 绘境画布的视口：缩放倍数和候选框在画布上的位置。100% 是候选框的实际大小。
/// “适合窗口”时按候选框的大小放大或缩小，连同伸出去的装置一起居中，光影不参与计算；缩放或平移过之后由用户决定，画布变大变小时位置相对画布中心不变。
/// 不依赖界面，便于测试。长度单位是 DIP。
/// </summary>
public sealed class CanvasView
{
    public const double Min = 0.25, Max = 4;
    private const double Keep = 48;  // 平移到头时，候选框至少还露出这么多
    private const double FitWidth = 0.84;  // 适合窗口时，候选框最多占画布宽度的这么多
    private const double FitWhole = 0.92;  // 连同两边伸出去的装置，最多占这么多
    private const double FitGap = 72;      // 上下各留这么高，避开画布上的工具栏和按钮
    private const double FitEdge = 24;     // 上下伸出去的装置离画布边缘至少这么远
    private const double FitMax = 2;       // 适合窗口最多放大两倍
    private const double SharpPixels = 4;  // 物理总倍率最多四倍（与 Mac Retina 2×2 一致）

    public bool IsFit { get; private set; } = true;
    public double Zoom { get; private set; } = 1;

    /// <summary>画布右上角显示的倍数。</summary>
    public string Label => $"{Math.Round(Zoom * 100)}%";

    /// <summary>候选框中心相对画布中心的偏移。</summary>
    public double OffsetX { get; private set; }
    public double OffsetY { get; private set; }

    /// <summary>
    /// 引擎按几倍出图：跟着缩放走，文字才清楚；物理总倍率最多四倍，再大就拉伸，免得动画跟不上。
    /// 按 0.25 一档，连续缩放时不必每一下都换尺寸。
    /// </summary>
    public double RenderScale => RenderScaleFor(1);

    public double RenderScaleFor(double raster) =>
        IsFit ? _fitScale : Step(Zoom, Math.Clamp(SharpPixels / Math.Max(raster, 0.5), 1, Max));

    private double _fitScale = 1;

    private static double Step(double zoom, double cap = FitMax) => Math.Clamp(Math.Ceiling(zoom * 4 - 1e-6) / 4, 1, cap);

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
    /// 算出预览图左上角的位置和每像素多少 DIP。width、height 是画布大小，raster 是屏幕缩放。平移到头时候选框仍露出一截，不会拖丢，放大后两头也都看得到。
    /// </summary>
    public (double Left, double Top, double Unit) Place(double width, double height, CanvasPanel panel, double raster)
    {
        if (IsFit)
        {
            CanvasReach r = panel.Reach;
            double across = Math.Min(width * FitWidth / panel.W, width * FitWhole / (r.Left + panel.W + r.Right));
            double down = Math.Min(Math.Max(40, height - FitGap * 2) / panel.H, Math.Max(40, height - FitEdge * 2) / (r.Top + panel.H + r.Bottom));
            Zoom = Math.Min(FitMax, Math.Min(across, down) * panel.Scale);
            OffsetX = (r.Left - r.Right) / 2 * Zoom / panel.Scale;
            OffsetY = (r.Top - r.Bottom) / 2 * Zoom / panel.Scale;
            // 换出图倍数后候选框的像素数会取整，倍数随之微动；在档位边上不来回换
            if (Zoom > _fitScale + 0.02 || Zoom < _fitScale - 0.27) _fitScale = Step(Zoom);
        }
        else
        {
            double maxX = Reach(width, panel.W * Zoom / panel.Scale), maxY = Reach(height, panel.H * Zoom / panel.Scale);
            OffsetX = Math.Clamp(OffsetX, -maxX, maxX);
            OffsetY = Math.Clamp(OffsetY, -maxY, maxY);
        }
        double unit = Zoom / panel.Scale;
        double left = width / 2 + OffsetX - (panel.X + panel.W / 2) * unit, top = height / 2 + OffsetY - (panel.Y + panel.H / 2) * unit;
        // 对齐物理像素，文字才不会发虚
        return (Math.Round(left * raster) / raster, Math.Round(top * raster) / raster, unit);
    }

    /// <summary>候选框中心最多能离画布中心多远：整个移出去，只留 Keep 宽的一截。</summary>
    private static double Reach(double room, double length) => room / 2 + Math.Max(0, length / 2 - Keep);
}
