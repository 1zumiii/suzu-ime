using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>
/// 绘境画布上可以单独设置的元素。Card 与 Highlight、Text 与 HighlightText 是候选词平时和选中时的底板、文字；
/// Base 与 Frame 是边框的线条或实体、贴图；ScenePart 是场景里的部件，可以有多个。
/// </summary>
public enum CanvasElement
{
    Overall,
    Panel,
    Base,
    Item,
    Card,
    Highlight,
    Text,
    HighlightText,
    Label,
    Comment,
    Marker,
    Preedit,
    AiBadge,
    Pages,
    PagerPlate,
    Pager,
    Scene,
    ScenePart,
    Decor,
    Background,
    Widget,
    Frame,
    Nothing,   // 没有选中
}

/// <summary>选中或点到的是哪一个。Part 只在 Element 为 ScenePart 时有意义。</summary>
public readonly record struct CanvasTarget(CanvasElement Element, ScenePartId Part = default);

/// <summary>引擎给出的场景部件：静止时的中心和半宽半高，单位是预览图的物理像素。灯光没有大小。</summary>
public readonly record struct CanvasPart(ScenePartId Id, bool Behind, double X, double Y, double HalfW, double HalfH)
{
    /// <summary>光环的倾斜（弧度）和线宽。</summary>
    public double Tilt { get; init; }
    public double Stroke { get; init; }

    /// <summary>光环只画出一部分（弧、流星、刻度），见 SceneDocument.IsSparse。</summary>
    public bool Sparse { get; init; }

    /// <summary>它所跟随的矩形，拖动时换算比例用。</summary>
    public double AnchorX { get; init; }
    public double AnchorY { get; init; }
    public double AnchorW { get; init; }
    public double AnchorH { get; init; }
}

/// <summary>画布上一个元素占的位置，单位是预览图的物理像素。</summary>
public readonly record struct CanvasRegion(CanvasElement Element, double X, double Y, double W, double H)
{
    /// <summary>场景部件：X、Y、W、H 是没有倾斜时的外框。</summary>
    public CanvasPart Part { get; init; }

    /// <summary>两种状态共用一个元素时，这一处是哪种：序号、注释、标记在选中的候选里，箭头不可翻页。没有状态之分时为 null。</summary>
    public bool? State { get; init; }

    public CanvasTarget Target => new(Element, Part.Id);
    public bool IsLight => Part.Id.Kind == ScenePartKind.Light;

    public bool Contains(double x, double y, double slop)
    {
        if (Element != CanvasElement.ScenePart || Part.Id.Kind == ScenePartKind.Sprite)
            return x >= X - slop && x < X + W + slop && y >= Y - slop && y < Y + H + slop;
        if (!(W > 0 && H > 0)) return false;
        // 部件都是圆或椭圆；光环只有线条附近算点中
        double dx = x - (X + W / 2), dy = y - (Y + H / 2);
        double c = Math.Cos(Part.Tilt), s = Math.Sin(Part.Tilt);
        double r = Math.Sqrt(Math.Pow((dx * c + dy * s) / (W / 2), 2) + Math.Pow((dy * c - dx * s) / (H / 2), 2));
        if (Part.Id.Kind == ScenePartKind.Ring)
            return r > 0 && Math.Abs(r - 1) * Math.Sqrt(dx * dx + dy * dy) / r <= Part.Stroke / 2 + slop;
        return r <= 1 + (Part.Behind ? 0 : 2 * slop / Math.Min(W, H));
    }
}

/// <summary>预览图里候选框的位置和每 DIP 的像素数。</summary>
public readonly record struct CanvasPanel(double X, double Y, double W, double H, double Scale, CanvasReach Reach = default);

/// <summary>摇杆、管子这类装置伸到候选框外多远，像素。光影不算。</summary>
public readonly record struct CanvasReach(double Left, double Top, double Right, double Bottom);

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
        10 => CanvasElement.Marker,
        11 => CanvasElement.Card,
        _ => null,
    };

    /// <summary>灯光标记的半径，DIP。</summary>
    public const double LightRadius = 11;

    /// <summary>
    /// 按从下到上的顺序排出全部区域：垫在后面的场景部件、面板、背景图片、候选底板、选中框、实体边框、光环、引擎给的其余元素、
    /// 前面的模型、边缘装饰、挂件、灯光标记。光环排在文字下面，免得点字时点到横过的线。
    /// </summary>
    public static List<CanvasRegion> Compose(IReadOnlyList<CanvasRegion> native, CanvasPanel panel, DecorPreview decor,
        IReadOnlyList<CanvasPart>? parts = null)
    {
        parts ??= Array.Empty<CanvasPart>();
        IEnumerable<CanvasRegion> Parts(Func<CanvasPart, bool> which) => parts.Where(which).Select(p =>
        {
            bool light = p.Id.Kind == ScenePartKind.Light;
            double w = light ? LightRadius * panel.Scale : p.HalfW, h = light ? LightRadius * panel.Scale : p.HalfH;
            return new CanvasRegion(CanvasElement.ScenePart, p.X - w, p.Y - h, w * 2, h * 2) { Part = p };
        });
        // 粒子的范围常常就是整个候选框，垫在最下面，点底板和文字时不挡着
        var all = new List<CanvasRegion>(Parts(p => p.Id.Kind == ScenePartKind.Particles));
        all.AddRange(Parts(p => p.Behind && p.Id.Kind is not (ScenePartKind.Light or ScenePartKind.Particles)));
        all.AddRange(native.Where(r => r.Element == CanvasElement.Panel));
        if (decor.Enabled && decor.HasBackground)
            all.Add(new(CanvasElement.Background, panel.X, panel.Y, panel.W, panel.H));
        foreach (CanvasElement e in new[] { CanvasElement.Card, CanvasElement.Highlight, CanvasElement.Base })
            all.AddRange(native.Where(r => r.Element == e));
        all.AddRange(Parts(p => p.Id.Kind == ScenePartKind.Halo && !p.Behind));   // 挪到前面的光晕很大，排在文字下面才点得到字
        // 重合的几个环里，整圈的线排在最上面：点到的应当是看得见的那条
        all.AddRange(Parts(p => p.Id.Kind == ScenePartKind.Ring && !p.Behind && p.Sparse));
        all.AddRange(Parts(p => p.Id.Kind == ScenePartKind.Ring && !p.Behind && !p.Sparse));
        // 示例是第一页，左边的箭头不可翻页
        CanvasRegion[] chosen = native.Where(r => r.Element == CanvasElement.Highlight).Take(1).ToArray();
        double left = native.Where(r => r.Element == CanvasElement.Pager).Select(r => r.X).DefaultIfEmpty().Min();
        all.AddRange(native.Where(r => !IsBoard(r.Element)).Select(r => r.Element switch
        {
            CanvasElement.Label or CanvasElement.Comment or CanvasElement.Marker when chosen.Length > 0 =>
                r with { State = r.X + r.W / 2 is var middle && middle >= chosen[0].X && middle < chosen[0].X + chosen[0].W },
            CanvasElement.Pager => r with { State = r.X == left },
            _ => r,
        }));
        all.AddRange(Parts(p => p.Id.Kind is ScenePartKind.Model or ScenePartKind.Sprite && !p.Behind));
        if (decor.Enabled && panel.Scale > 0) AddDecor(all, panel, decor);
        all.AddRange(Parts(p => p.Id.Kind == ScenePartKind.Light));
        return all;
    }

    private static bool IsBoard(CanvasElement e) =>
        e is CanvasElement.Panel or CanvasElement.Card or CanvasElement.Highlight or CanvasElement.Base or CanvasElement.Background;

    /// <summary>这一点上的某个元素是哪种状态。</summary>
    public static bool? State(IReadOnlyList<CanvasRegion> regions, double x, double y, CanvasTarget target, double slop) =>
        regions.LastOrDefault(r => r.Target == target && r.Contains(x, y, slop)).State;

    private static void AddDecor(List<CanvasRegion> all, CanvasPanel panel, DecorPreview decor)
    {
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
    }

    /// <summary>这一点上的元素，最上面的在前，不重复。slop 是小元素四周放宽的像素；lights 为 false 时灯光标记没有显示，不算。</summary>
    public static List<CanvasTarget> At(IReadOnlyList<CanvasRegion> regions, double x, double y, double slop, bool lights = true)
    {
        var hits = new List<CanvasTarget>();
        for (int i = regions.Count - 1; i >= 0; i--)
        {
            CanvasRegion r = regions[i];
            if ((lights || !r.IsLight) && r.Contains(x, y, IsBoard(r.Element) ? 0 : slop) && !hits.Contains(r.Target)) hits.Add(r.Target);
        }
        return hits;
    }

    /// <summary>
    /// 这次点击选中谁。again 是紧接着在同一处又点了一次：往下选一层。
    /// 否则选最上面的；但已选中的部件也在这里、又和最上面的同类时保持不变，免得调完参数点回来却换成了另一个环。
    /// </summary>
    public static CanvasTarget Pick(IReadOnlyList<CanvasTarget> hits, CanvasTarget current, bool again)
    {
        if (again) return Next(hits, current);
        bool keep = current.Element == CanvasElement.ScenePart && hits[0].Element == CanvasElement.ScenePart &&
                    hits[0].Part.Kind == current.Part.Kind && hits.Contains(current);
        return keep ? current : hits[0];
    }

    /// <summary>在同一处再点一次时，选当前元素下面的一层；到底后回到最上面。</summary>
    public static CanvasTarget Next(IReadOnlyList<CanvasTarget> hits, CanvasTarget current)
    {
        for (int i = 0; i < hits.Count - 1; i++)
        {
            if (hits[i] == current) return hits[i + 1];
        }
        return hits[0];
    }
}
