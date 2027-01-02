using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Windows.Foundation;
using Windows.UI;
using Path = Microsoft.UI.Xaml.Shapes.Path;

namespace SuzuSettings.Views;

/// <summary>画布最上面的线：四角取景框、选中部件的坐标轴、灯光标记。尺寸与 Mac 的 StudioCanvas.swift 相同，不随缩放变。</summary>
internal static class CanvasMarks
{
    private static readonly Color XColor = Color.FromArgb(235, 240, 107, 107), YColor = Color.FromArgb(235, 87, 194, 112);

    /// <summary>主题可能和主题色撞色，线提亮一些。</summary>
    private static Color Bright(Canvas on, double opacity)
    {
        Color c = (ThemeBrushes.Get("StudioAccentBrush", ThemeBrushes.ThemeOf(on)) as SolidColorBrush)?.Color ?? Microsoft.UI.Colors.White;
        byte Mix(byte v) => (byte)Math.Round(v * 0.45 + 255 * 0.55);
        return Color.FromArgb((byte)Math.Round(opacity * 255), Mix(c.R), Mix(c.G), Mix(c.B));
    }

    private static void Stroke(Canvas on, Func<Geometry> shape, Color color, double width, bool dashed = false, Transform? turn = null)
    {
        var path = new Path
        {
            Data = shape(),
            Stroke = new SolidColorBrush(color),
            StrokeThickness = width,
            StrokeStartLineCap = PenLineCap.Round,
            StrokeEndLineCap = PenLineCap.Round,
            StrokeLineJoin = PenLineJoin.Round,
            RenderTransform = turn,
        };
        if (dashed)
        {
            path.StrokeStartLineCap = path.StrokeEndLineCap = PenLineCap.Flat;
            path.StrokeDashArray = new DoubleCollection { 5 / width, 4 / width };   // 以线宽为单位
        }
        on.Children.Add(path);
    }

    /// <summary>外面垫一圈深色，什么底色上都分得出来。一个几何图形只能用一次，所以各建一份。</summary>
    private static void Outlined(Canvas on, Func<Geometry> shape, Color color, double width, bool dashed = false, Transform? turn = null)
    {
        Stroke(on, shape, Color.FromArgb((byte)(0.62 * color.A), 0, 0, 0), width + 2, dashed, turn);
        Stroke(on, shape, color, width, dashed, turn);
    }

    private static void Fill(Canvas on, Color color, params Point[] corners)
    {
        var shape = new Polygon { Fill = new SolidColorBrush(color) };
        foreach (Point p in corners) shape.Points.Add(p);
        on.Children.Add(shape);
    }

    /// <summary>外扩的四角，不遮挡元素自己的边缘和投影。光环的四角跟着它倾斜。</summary>
    public static void AddCorners(Canvas on, Rect at, CanvasElement element, double tilt, bool strong)
    {
        double pad = element switch
        {
            CanvasElement.Panel or CanvasElement.Background => 7,
            CanvasElement.Highlight or CanvasElement.Card => 4,
            _ => 3,   // 文字之间挨得近
        };
        double left = at.X - pad, top = at.Y - pad, right = at.X + at.Width + pad, bottom = at.Y + at.Height + pad;
        double side = Math.Min(right - left, bottom - top);
        double arm = Math.Min(Math.Clamp(side * 0.26, 8, 15), side * 0.36);   // 很小的元素也留出缺口
        Geometry Shape()
        {
            var geo = new PathGeometry();
            foreach (var (x, dx) in new[] { (left, arm), (right, -arm) })
            {
                foreach (var (y, dy) in new[] { (top, arm), (bottom, -arm) })
                {
                    var corner = new PathFigure { StartPoint = new Point(x, y + dy), IsClosed = false };
                    corner.Segments.Add(new LineSegment { Point = new Point(x, y) });
                    corner.Segments.Add(new LineSegment { Point = new Point(x + dx, y) });
                    geo.Figures.Add(corner);
                }
            }
            return geo;
        }
        Transform? turn = tilt == 0 ? null : new RotateTransform { Angle = tilt * 180 / Math.PI, CenterX = (left + right) / 2, CenterY = (top + bottom) / 2 };
        Outlined(on, Shape, Bright(on, strong ? 1 : 0.78), strong ? 2.2 : 1.6, turn: turn);
    }

    /// <summary>选中的场景部件：虚线圈、横竖两根轴，和它到锚点的连线。</summary>
    public static void AddGizmo(Canvas on, Rect at, Rect anchor)
    {
        Point c = new(at.X + at.Width / 2, at.Y + at.Height / 2), a = new(anchor.X, anchor.Y);
        if (Math.Abs(a.X - c.X) + Math.Abs(a.Y - c.Y) > 1)
            Outlined(on, () => new LineGeometry { StartPoint = a, EndPoint = c }, Bright(on, 0.8), 1.3, dashed: true);
        Outlined(on, () => new EllipseGeometry { Center = a, RadiusX = 3, RadiusY = 3 }, Bright(on, 0.95), 1.5);
        double radius = Math.Max(18, Math.Min(Math.Max(at.Width, at.Height) * 0.52, 54));
        Outlined(on, () => new EllipseGeometry { Center = c, RadiusX = radius, RadiusY = radius }, Bright(on, 0.9), 1.5, dashed: true);

        double axis = Math.Min(Math.Max(radius + 10, 32), 48);
        Outlined(on, () => new LineGeometry { StartPoint = c, EndPoint = new Point(c.X + axis, c.Y) }, XColor, 2);
        Fill(on, XColor, new(c.X + axis + 4, c.Y), new(c.X + axis - 3, c.Y - 3.5), new(c.X + axis - 3, c.Y + 3.5));
        Outlined(on, () => new LineGeometry { StartPoint = c, EndPoint = new Point(c.X, c.Y - axis) }, YColor, 2);
        Fill(on, YColor, new(c.X, c.Y - axis - 4), new(c.X - 3.5, c.Y - axis + 3), new(c.X + 3.5, c.Y - axis + 3));

        var pivot = new Rectangle
        {
            Width = 8, Height = 8, RadiusX = 1.5, RadiusY = 1.5, StrokeThickness = 1.1,
            Fill = new SolidColorBrush(Color.FromArgb(178, 0, 0, 0)), Stroke = new SolidColorBrush(Color.FromArgb(235, 255, 255, 255)),
        };
        Canvas.SetLeft(pivot, c.X - 4);
        Canvas.SetTop(pivot, c.Y - 4);
        on.Children.Add(pivot);
    }

    /// <summary>灯光标记：灯的颜色的圆点，中间一个灯泡。</summary>
    public static void AddLight(Canvas on, Rect at, string hex)
    {
        var mark = new Grid { Width = at.Width, Height = at.Height };
        mark.Children.Add(new Ellipse { Fill = UiConverters.HexBrush(hex), Stroke = new SolidColorBrush(Color.FromArgb(0x90, 0, 0, 0)), StrokeThickness = 1.5 });
        mark.Children.Add(new FontIcon { Glyph = "\uEA80", FontSize = at.Width * 0.55, Foreground = new SolidColorBrush(Color.FromArgb(0xB0, 0, 0, 0)) });
        Canvas.SetLeft(mark, at.X);
        Canvas.SetTop(mark, at.Y);
        on.Children.Add(mark);
    }
}
