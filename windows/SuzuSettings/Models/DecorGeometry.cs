namespace SuzuSettings.Models;

/// <summary>预览里一块图片的位置，相对候选框左上角，y 向下。</summary>
public readonly record struct DecorRect(double X, double Y, double W, double H)
{
    public bool IsEmpty => !(W > 0 && H > 0);
}

/// <summary>
/// 设置页预览的个性装饰几何，照候选框的 skin_geometry.cpp 写（BackgroundStrip、AspectRect、FrameRuns、
/// FramePieceRect、SliceRects、WidgetRect）。单位是预览里的 DIP，图片按 1 像素 = 1 DIP 计。
/// </summary>
public static class DecorGeometry
{
    /// <summary>
    /// 背景图片要画的各段。fit 为 height、fill、fit、tile 之一；height 下自动滚动时从左边铺起、多铺一段
    /// （预览不滚动，只画起点那一帧）。
    /// </summary>
    public static IReadOnlyList<DecorRect> BackgroundTiles(double boxW, double boxH, double imgW, double imgH,
        string fit, double align, bool repeat, bool scroll, bool pixelated)
    {
        var list = new List<DecorRect>();
        if (!(boxW > 0 && boxH > 0 && imgW > 0 && imgH > 0)) return list;
        switch (fit)
        {
            case "fill":
            case "fit":
            {
                double sx = boxW / imgW, sy = boxH / imgH;
                double k = fit == "fill" ? Math.Max(sx, sy) : Math.Min(sx, sy);
                double w = imgW * k, h = imgH * k;
                list.Add(new DecorRect((boxW - w) / 2, (boxH - h) / 2, w, h));
                return list;
            }
            case "tile":
                // 平铺：按原始像素大小从左上角铺起。图片极小时限制段数，免得预览里放上千个控件。
                if (Math.Ceiling(boxW / imgW) * Math.Ceiling(boxH / imgH) > 400) return list;
                for (double y = 0; y < boxH; y += imgH)
                {
                    for (double x = 0; x < boxW; x += imgW) list.Add(new DecorRect(x, y, imgW, imgH));
                }
                return list;
        }
        double tileH = pixelated ? imgH * Math.Max(1, Math.Ceiling(boxH / imgH - 1e-4)) : boxH;
        double tileW = imgW * tileH / imgH;
        double top = (boxH - tileH) / 2;
        double firstX;
        int count;
        if (scroll)
        {
            firstX = 0;
            count = (int)Math.Ceiling(boxW / tileW) + 1;
        }
        else
        {
            double aligned = align * (boxW - tileW);
            if (!repeat)
            {
                firstX = aligned;
                count = 1;
            }
            else
            {
                firstX = aligned - Math.Ceiling(Math.Max(0, aligned) / tileW) * tileW;
                count = Math.Max(1, (int)Math.Ceiling((boxW - firstX) / tileW));
            }
        }
        count = Math.Min(count, 400);
        for (int i = 0; i < count; i++) list.Add(new DecorRect(firstX + tileW * i, top, tileW, tileH));
        return list;
    }

    /// <summary>一条边上各段的起点和长度，与 skin::FrameRuns 相同。</summary>
    public static IReadOnlyList<(double Start, double Length)> FrameRuns(double span, double length, bool stretch, bool pixelated)
    {
        var list = new List<(double, double)>();
        if (!(span > 0 && length > 0)) return list;
        if (stretch)
        {
            list.Add((0, span));
            return list;
        }
        if (!pixelated)
        {
            int n = Math.Max(1, (int)Math.Round(span / length, MidpointRounding.AwayFromZero));
            double l = span / n;
            for (int i = 0; i < n; i++) list.Add((i * l, l));
            return list;
        }
        // 像素画：两端各自向中间铺满一半，中间重叠处由后铺的一侧盖住
        int half = Math.Min((int)Math.Ceiling(span / 2 / length), 200);
        for (int i = 0; i < half; i++) list.Add((i * length, length));
        for (int i = 0; i < half; i++) list.Add((span - (i + 1) * length, length));
        return list;
    }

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

    public static bool IsCorner(string piece) => piece is "top_left" or "top_right" or "bottom_left" or "bottom_right";

    public static bool IsHorizontalEdge(string piece) => piece is "top" or "bottom";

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
