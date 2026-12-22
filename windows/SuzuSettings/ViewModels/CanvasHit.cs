using SuzuSettings.Models;

namespace SuzuSettings.ViewModels;

/// <summary>绘境画布上可以单独设置的元素。顺序就是场景结构和元素下拉框的顺序。</summary>
public enum CanvasElement
{
    Overall,
    Panel,
    Highlight,
    Text,
    HighlightText,
    Label,
    Comment,
    Preedit,
    AiBadge,
    Pager,
    Scene,
    Decor,
    Background,
    Widget,
    Frame,
}

/// <summary>画布上一个元素占的位置，单位是预览图的物理像素。</summary>
public readonly record struct CanvasRegion(CanvasElement Element, double X, double Y, double W, double H)
{
    public bool Contains(double x, double y, double slop) =>
        x >= X - slop && x < X + W + slop && y >= Y - slop && y < Y + H + slop;
}

/// <summary>预览图里候选框的位置和每 DIP 的像素数。</summary>
public readonly record struct CanvasPanel(double X, double Y, double W, double H, double Scale);

/// <summary>画布点选：哪些元素在哪里、点到了谁。不依赖界面，便于测试。</summary>
public static class CanvasHit
{
    /// <summary>引擎给的编号（suzu::render::HitKind）对应的元素。</summary>
    public static CanvasElement? FromNative(int kind) => kind switch
    {
        1 => CanvasElement.Panel,
        2 => CanvasElement.Highlight,
        3 => CanvasElement.Text,
        4 => CanvasElement.HighlightText,
        5 => CanvasElement.Label,
        6 => CanvasElement.Comment,
        7 => CanvasElement.Preedit,
        8 => CanvasElement.AiBadge,
        9 => CanvasElement.Pager,
        _ => null,
    };

    /// <summary>按从下到上的顺序排出全部区域：面板、背景图片、引擎给的其余元素、边缘装饰、挂件。</summary>
    public static List<CanvasRegion> Compose(IReadOnlyList<CanvasRegion> native, CanvasPanel panel, DecorPreview decor)
    {
        var all = new List<CanvasRegion>(native.Where(r => r.Element == CanvasElement.Panel));
        if (decor.Enabled && decor.HasBackground)
            all.Add(new(CanvasElement.Background, panel.X, panel.Y, panel.W, panel.H));
        all.AddRange(native.Where(r => r.Element != CanvasElement.Panel));
        if (!decor.Enabled || !(panel.Scale > 0)) return all;

        double boxW = panel.W / panel.Scale, boxH = panel.H / panel.Scale;
        void Add(CanvasElement element, DecorRect r)
        {
            if (!r.IsEmpty)
                all.Add(new(element, panel.X + r.X * panel.Scale, panel.Y + r.Y * panel.Scale, r.W * panel.Scale, r.H * panel.Scale));
        }
        if (decor.HasWholeFrame && decor.FrameSize is { } size)
        {
            foreach (var (piece, _) in AppearanceSchema.Pieces)
            {
                DecorRect src = DecorGeometry.SliceRect(piece, size.Width, size.Height,
                    (int)decor.SliceTop, (int)decor.SliceRight, (int)decor.SliceBottom, (int)decor.SliceLeft);
                if (!src.IsEmpty)
                    Add(CanvasElement.Frame, DecorGeometry.PieceRect(piece, src.W * decor.FrameScale, src.H * decor.FrameScale, boxW, boxH, 0, 0));
            }
        }
        foreach (FramePiecePreview p in decor.Pieces)
            Add(CanvasElement.Frame, DecorGeometry.PieceRect(p.Piece, p.Width, p.Height, boxW, boxH, p.OffsetX, p.OffsetY));
        if (decor.HasWidget)
            Add(CanvasElement.Widget, DecorGeometry.WidgetRect(boxW, decor.WidgetWidth, decor.WidgetHeight,
                decor.WidgetAnchor, decor.WidgetX, decor.WidgetY));
        return all;
    }

    /// <summary>这一点上的元素，最上面的在前，不重复。slop 是小元素四周放宽的像素。</summary>
    public static List<CanvasElement> At(IReadOnlyList<CanvasRegion> regions, double x, double y, double slop)
    {
        var hits = new List<CanvasElement>();
        for (int i = regions.Count - 1; i >= 0; i--)
        {
            CanvasRegion r = regions[i];
            bool small = r.Element is not (CanvasElement.Panel or CanvasElement.Highlight or CanvasElement.Background);
            if (r.Contains(x, y, small ? slop : 0) && !hits.Contains(r.Element)) hits.Add(r.Element);
        }
        return hits;
    }

    /// <summary>在同一处再点一次时，选当前元素下面的一层；到底后回到最上面。</summary>
    public static CanvasElement Next(IReadOnlyList<CanvasElement> hits, CanvasElement current)
    {
        for (int i = 0; i < hits.Count - 1; i++)
        {
            if (hits[i] == current) return hits[i + 1];
        }
        return hits[0];
    }
}
