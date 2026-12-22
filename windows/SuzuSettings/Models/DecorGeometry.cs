namespace SuzuSettings.Models;

/// <summary>预览里一块图片的位置，相对候选框左上角，y 向下。</summary>
public readonly record struct DecorRect(double X, double Y, double W, double H)
{
    public bool IsEmpty => !(W > 0 && H > 0);
}

/// <summary>
/// 设置页预览的个性装饰几何，照候选框的 skin_geometry.cpp 写（FramePieceRect、
/// SliceRects、WidgetRect），用来在画布上点选。单位是预览里的 DIP，图片按 1 像素 = 1 DIP 计。
/// </summary>
public static class DecorGeometry
{
    /// <summary>
    /// 一块边框装饰的位置：四角的内顶点对准候选框顶点，四边贴着候选框外沿。w、h 是已乘缩放的大小，
    /// x、y 是偏移（y 向下为正）。
    /// </summary>
    public static DecorRect PieceRect(string piece, double w, double h, double boxW, double boxH, double x, double y)
    {
        DecorRect r = piece switch
        {
            "top_left" => new DecorRect(-w, -h, w, h),
            "top" => new DecorRect(0, -h, boxW, h),
            "top_right" => new DecorRect(boxW, -h, w, h),
            "left" => new DecorRect(-w, 0, w, boxH),
            "right" => new DecorRect(boxW, 0, w, boxH),
            "bottom_left" => new DecorRect(-w, boxH, w, h),
            "bottom" => new DecorRect(0, boxH, boxW, h),
            "bottom_right" => new DecorRect(boxW, boxH, w, h),
            _ => default,
        };
        return r with { X = r.X + x, Y = r.Y + y };
    }

    /// <summary>整张边框图按切线切出的一块（图片像素），与 skin::SliceRects 相同。空块宽高为 0。</summary>
    public static DecorRect SliceRect(string piece, int w, int h, int top, int right, int bottom, int left)
    {
        if (w <= 0 || h <= 0) return default;
        int l = Math.Clamp(left, 0, w);
        int r = Math.Clamp(right, 0, w - l);
        int t = Math.Clamp(top, 0, h);
        int b = Math.Clamp(bottom, 0, h - t);
        int mw = w - l - r, mh = h - t - b;
        DecorRect rect = piece switch
        {
            "top_left" => new DecorRect(0, 0, l, t),
            "top" => new DecorRect(l, 0, mw, t),
            "top_right" => new DecorRect(w - r, 0, r, t),
            "left" => new DecorRect(0, t, l, mh),
            "right" => new DecorRect(w - r, t, r, mh),
            "bottom_left" => new DecorRect(0, h - b, l, b),
            "bottom" => new DecorRect(l, h - b, mw, b),
            "bottom_right" => new DecorRect(w - r, h - b, r, b),
            _ => default,
        };
        return rect.IsEmpty ? default : rect;
    }

    /// <summary>挂件：左边、中线或右边（anchor 0、0.5、1）对齐候选框上边，再右移 x；yDown 为正时向下移。</summary>
    public static DecorRect WidgetRect(double boxW, double widgetW, double widgetH, double anchor, double x, double yDown)
    {
        double left = anchor * boxW - anchor * widgetW + x;
        return new DecorRect(left, -widgetH + yDown, widgetW, widgetH);
    }

    /// <summary>
    /// 拖动挂件松手后按挂件中心贴靠：在左三分之一贴左，右三分之一贴右，否则居中；
    /// 返回对齐方式和保持当前位置所需的水平偏移（与 Mac 的 SkinImages.snapWidget 相同）。
    /// </summary>
    public static (double Anchor, double X) SnapWidget(double minX, double width, double boxWidth)
    {
        double center = minX + width / 2;
        double anchor = center < boxWidth / 3 ? 0 : (center > boxWidth * 2 / 3 ? 1 : 0.5);
        return (anchor, minX - anchor * boxWidth + anchor * width);
    }
}
