using Microsoft.UI;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Markup;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;
using Windows.Foundation;
using Windows.UI;
using Path = Microsoft.UI.Xaml.Shapes.Path;

namespace SuzuSettings.Views;

// 组合推理（Pleroma / Syzygy）的图标与背景纹理，照 Mac 端 macos/SuzuSettings/Sources/Models/PleromaView.swift
// （SyzygyRingsGlyph、BaseModelGlyph、PartnerModelGlyph、SyzygyCardArt、PleromaMacBackdrop）。
// 图标按 24×24 的网格画，线条颜色跟随 Foreground（放进按钮时随选中状态变色）。

/// <summary>24×24 网格上的线框图标：线条颜色取 Foreground。</summary>
public abstract class PleromaGlyph : UserControl
{
    private readonly List<(Path Path, double Opacity)> _paths = new();

    protected PleromaGlyph()
    {
        IsTabStop = false;
        Width = Height = 16;
        var canvas = new Canvas { Width = 24, Height = 24 };
        foreach ((string data, double opacity, double thickness) in Strokes())
        {
            var p = new Path
            {
                Data = (Geometry)XamlBindingHelper.ConvertValue(typeof(Geometry), data),
                StrokeThickness = thickness,
                StrokeLineJoin = PenLineJoin.Round,
                StrokeStartLineCap = PenLineCap.Round,
                StrokeEndLineCap = PenLineCap.Round,
                Opacity = opacity,
            };
            _paths.Add((p, opacity));
            canvas.Children.Add(p);
        }
        Content = new Viewbox { Child = canvas, Stretch = Stretch.Uniform };
        RegisterPropertyChangedCallback(ForegroundProperty, (_, _) => ApplyStroke());
        Loaded += (_, _) => ApplyStroke();
        AutomationProperties_Hide();
    }

    protected abstract IEnumerable<(string Data, double Opacity, double Thickness)> Strokes();

    private void ApplyStroke()
    {
        foreach ((Path p, _) in _paths) p.Stroke = Foreground;
    }

    private void AutomationProperties_Hide() =>
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetAccessibilityView(
            this, Microsoft.UI.Xaml.Automation.Peers.AccessibilityView.Raw);
}

/// <summary>Syzygy 双环标识（两环相交）。</summary>
public sealed class SyzygyRingsGlyph : PleromaGlyph
{
    // r = 0.29 × 24，两环圆心各偏 0.62 r
    protected override IEnumerable<(string, double, double)> Strokes()
    {
        yield return ("M14.65,12 A6.96,6.96 0 1 1 0.73,12 A6.96,6.96 0 1 1 14.65,12 Z", 1, 1.8);
        yield return ("M23.27,12 A6.96,6.96 0 1 1 9.35,12 A6.96,6.96 0 1 1 23.27,12 Z", 1, 1.8);
    }
}

/// <summary>“基础模型”图标：线框四面体，背面的棱较淡。</summary>
public sealed class BaseModelGlyph : PleromaGlyph
{
    protected override IEnumerable<(string, double, double)> Strokes()
    {
        yield return ("M12,2.5 L3,16.5 L11,21.5 L21,16.5 Z M12,2.5 L11,21.5", 1, 1.5);
        yield return ("M3,16.5 L21,16.5", 0.4, 1.5);
    }
}

/// <summary>“协同模型”图标：八芒星（四长四短）。</summary>
public sealed class PartnerModelGlyph : PleromaGlyph
{
    protected override IEnumerable<(string, double, double)> Strokes()
    {
        yield return ("M12,2 L12.88,9.88 L16.1,7.9 L14.12,11.12 L22,12 L14.12,12.88 L16.1,16.1 L12.88,14.12 " +
                      "L12,22 L11.12,14.12 L7.9,16.1 L9.88,12.88 L2,12 L9.88,11.12 L7.9,7.9 L11.12,9.88 Z", 1, 1.5);
    }
}

/// <summary>
/// 按控件大小重画的纹理：大小或明暗主题变化时清空重画。
/// 渐变淡出一律用同色的透明（WithAlpha(c, 0)），不用 Colors.Transparent：WinUI 的渐变不按预乘插值，
/// 淡向透明白会在边缘带出一圈发白的晕。
/// </summary>
public abstract class PleromaArtBase : UserControl
{
    protected readonly Canvas Surface = new() { IsHitTestVisible = false };

    protected PleromaArtBase()
    {
        IsTabStop = false;
        IsHitTestVisible = false;
        Content = Surface;
        SizeChanged += (_, _) => Redraw();
        ActualThemeChanged += (_, _) => Redraw();
        Loaded += (_, _) => Redraw();
    }

    protected bool IsDark => ActualTheme == ElementTheme.Dark;

    /// <summary>系统主题色（对应 Mac 的 accentColor）。</summary>
    protected static Color Accent =>
        Application.Current.Resources.TryGetValue("SystemAccentColor", out object? c) && c is Color color
            ? color
            : Color.FromArgb(255, 0, 103, 192);

    protected static Color WithAlpha(Color c, double alpha) => Color.FromArgb((byte)Math.Clamp(alpha * 255, 0, 255), c.R, c.G, c.B);

    protected static Color Rgb(double r, double g, double b, double alpha = 1) =>
        Color.FromArgb((byte)(alpha * 255), (byte)(r * 255), (byte)(g * 255), (byte)(b * 255));

    protected static Color Gray(double v, double alpha = 1) => Rgb(v, v, v, alpha);

    private void Redraw()
    {
        Surface.Children.Clear();
        double w = ActualWidth, h = ActualHeight;
        Surface.Width = w;
        Surface.Height = h;
        if (w < 1 || h < 1) return;
        Surface.Clip = new RectangleGeometry { Rect = new Rect(0, 0, w, h) };
        Draw(w, h);
    }

    protected abstract void Draw(double w, double h);

    /// <summary>铺满一块矩形的径向渐变（中心与半径用绝对坐标）。</summary>
    protected void Glow(double w, double h, Point center, double radius, params (Color Color, double Offset)[] stops)
    {
        if (radius <= 0) return;
        var brush = new RadialGradientBrush
        {
            MappingMode = BrushMappingMode.Absolute,
            Center = center,
            GradientOrigin = center,
            RadiusX = radius,
            RadiusY = radius,
        };
        foreach ((Color c, double o) in stops) brush.GradientStops.Add(new GradientStop { Color = c, Offset = o });
        Surface.Children.Add(new Rectangle { Width = w, Height = h, Fill = brush });
    }

    protected void Circle(Point c, double r, Color stroke, double thickness)
    {
        var e = new Ellipse { Width = r * 2, Height = r * 2, Stroke = new SolidColorBrush(stroke), StrokeThickness = thickness };
        Canvas.SetLeft(e, c.X - r);
        Canvas.SetTop(e, c.Y - r);
        Surface.Children.Add(e);
    }

    protected static Point OnCircle(Point c, double r, double deg)
    {
        double a = deg * Math.PI / 180;
        return new Point(c.X + r * Math.Cos(a), c.Y + r * Math.Sin(a));
    }

    /// <summary>
    /// 一段圆弧：peakDeg 处最亮，向两侧（spreadLeft、spreadRight 度）淡出。Mac 用圆锥渐变，
    /// 这里用沿弦方向的两段线性渐变近似。
    /// </summary>
    protected void Arc(Point c, double r, double peakDeg, double spreadLeft, double spreadRight, double thickness,
                       Color peak, Color mid, Color tail)
    {
        void Half(double fromDeg, double toDeg, bool towardPeak)
        {
            Point p0 = OnCircle(c, r, fromDeg), p1 = OnCircle(c, r, toDeg);
            var fig = new PathFigure { StartPoint = p0, IsClosed = false };
            fig.Segments.Add(new ArcSegment
            {
                Point = p1,
                Size = new Size(r, r),
                SweepDirection = toDeg > fromDeg ? SweepDirection.Clockwise : SweepDirection.Counterclockwise,
                IsLargeArc = Math.Abs(toDeg - fromDeg) > 180,
            });
            var geo = new PathGeometry();
            geo.Figures.Add(fig);
            var brush = new LinearGradientBrush { MappingMode = BrushMappingMode.Absolute, StartPoint = p0, EndPoint = p1 };
            Color clear = WithAlpha(tail, 0);
            if (towardPeak)
            {
                brush.GradientStops.Add(new GradientStop { Color = clear, Offset = 0 });
                brush.GradientStops.Add(new GradientStop { Color = tail, Offset = 0.42 });
                brush.GradientStops.Add(new GradientStop { Color = mid, Offset = 0.76 });
                brush.GradientStops.Add(new GradientStop { Color = peak, Offset = 1 });
            }
            else
            {
                brush.GradientStops.Add(new GradientStop { Color = peak, Offset = 0 });
                brush.GradientStops.Add(new GradientStop { Color = mid, Offset = 0.24 });
                brush.GradientStops.Add(new GradientStop { Color = tail, Offset = 0.58 });
                brush.GradientStops.Add(new GradientStop { Color = clear, Offset = 1 });
            }
            Surface.Children.Add(new Path
            {
                Data = geo,
                Stroke = brush,
                StrokeThickness = thickness,
                StrokeStartLineCap = PenLineCap.Round,
                StrokeEndLineCap = PenLineCap.Round,
            });
        }

        // 屏幕坐标 y 向下，角度顺时针增加；Mac 的 spreadLeft 是峰值之前（角度更小）的一侧
        if (spreadLeft > 0) Half(peakDeg - spreadLeft, peakDeg, towardPeak: true);
        if (spreadRight > 0) Half(peakDeg, peakDeg + spreadRight, towardPeak: false);
    }
}

/// <summary>
/// 组合卡片的日食三弧纹理（Mac 的 SyzygyCardArt）：三个圆共点于右上的交汇点，
/// 交汇处有日冕光晕与切线微芒，前景主天体遮住下半光晕。随系统浅色、深色变化，不强行染色。
/// </summary>
public sealed class SyzygyCardArt : PleromaArtBase
{
    protected override void Draw(double w, double h)
    {
        bool dark = IsDark;
        Color accent = Accent;

        // 1. 底色微渐变：浅色为冰蓝银白，深色为石墨炭灰
        var bg = new LinearGradientBrush { StartPoint = new Point(0, 0), EndPoint = new Point(0.25, 1) };
        (Color, double)[] bgStops = dark
            ? new[] { (Gray(0.165), 0.0), (Gray(0.142), 0.55), (Gray(0.180), 1.0) }
            : new[] { (Rgb(0.960, 0.973, 0.996), 0.0), (Rgb(0.922, 0.945, 0.988), 0.55), (Rgb(0.892, 0.924, 0.980), 1.0) };
        foreach ((Color c, double o) in bgStops) bg.GradientStops.Add(new GradientStop { Color = c, Offset = o });
        Surface.Children.Add(new Rectangle { Width = w, Height = h, Fill = bg });

        // 三个圆精确共点于交汇点 F
        var f = new Point(w * 0.82, h * 0.29);
        (Point C, double R) Body(double r, double deg)
        {
            double a = deg * Math.PI / 180;
            return (new Point(f.X - r * Math.Cos(a), f.Y - r * Math.Sin(a)), r);
        }
        const double ang1 = -76.5, ang2 = -22.7, ang3 = -125.4;
        var (c1, r1) = Body(h * 0.82, ang1);
        var (c2, r2) = Body(h * 0.72, ang2);
        var (c3, r3) = Body(h * 0.50, ang3);

        // 2. 日冕光晕
        var glowCenter = new Point(f.X - h * 0.02, f.Y - h * 0.015);
        if (dark)
        {
            Glow(w, h, glowCenter, h * 0.42,
                (Rgb(0.94, 0.78, 0.62, 0.36), 0), (WithAlpha(accent, 0.14), 0.48), (WithAlpha(accent, 0), 1));
        }
        else
        {
            Glow(w, h, glowCenter, h * 0.45,
                (Rgb(0.96, 0.72, 0.40, 0.36), 0), (WithAlpha(accent, 0.14), 0.46), (WithAlpha(accent, 0), 1));
        }

        // 3. 背景两条细弧
        Color backPeak = dark ? Rgb(0.96, 0.84, 0.70, 0.58) : Rgb(0.80, 0.54, 0.24, 0.62);
        Color backMid = dark ? WithAlpha(Colors.White, 0.24) : WithAlpha(accent, 0.28);
        Color backTail = dark ? WithAlpha(Colors.White, 0.10) : WithAlpha(accent, 0.12);
        Arc(c2, r2, ang2, 62, 10, 1.0, backPeak, backMid, backTail);
        Arc(c3, r3, ang3, 10, 50, 1.0, backPeak, backMid, backTail);

        // 4. 前景主天体的柔和剪影，遮住下半光晕
        var bodyBrush = new RadialGradientBrush
        {
            MappingMode = BrushMappingMode.Absolute,
            Center = new Point(f.X - h * 0.06 - (c1.X - r1), f.Y + h * 0.16 - (c1.Y - r1)),
            RadiusX = h * 0.72,
            RadiusY = h * 0.72,
        };
        bodyBrush.GradientOrigin = bodyBrush.Center;
        (Color, double)[] bodyStops = dark
            ? new[] { (Gray(0.115, 0.90), 0.0), (Gray(0.138, 0.58), 0.45), (Gray(0.138, 0), 1.0) }
            : new[] { (Rgb(0.855, 0.896, 0.968, 0.88), 0.0), (Rgb(0.895, 0.926, 0.980, 0.48), 0.48), (Rgb(0.895, 0.926, 0.980, 0), 1.0) };
        foreach ((Color c, double o) in bodyStops) bodyBrush.GradientStops.Add(new GradientStop { Color = c, Offset = o });
        var planet = new Ellipse { Width = r1 * 2, Height = r1 * 2, Fill = bodyBrush };
        Canvas.SetLeft(planet, c1.X - r1);
        Canvas.SetTop(planet, c1.Y - r1);
        Surface.Children.Add(planet);

        // 5. 前景主弧的边缘高光：一道宽而淡的晕，一道细而亮的线
        Color bloom = dark ? Rgb(0.96, 0.78, 0.58, 0.28) : Rgb(0.94, 0.68, 0.34, 0.30);
        Arc(c1, r1, ang1, 26, 18, 3.8, bloom, WithAlpha(bloom, bloom.A / 255.0 * 0.35), WithAlpha(bloom, 0));
        Color rimPeak = dark ? Rgb(1.0, 0.92, 0.80, 0.92) : Rgb(0.86, 0.58, 0.22, 0.90);
        Color rimMid = dark ? WithAlpha(Colors.White, 0.36) : WithAlpha(accent, 0.36);
        Color rimTail = dark ? WithAlpha(Colors.White, 0.12) : WithAlpha(accent, 0.14);
        Arc(c1, r1, ang1, 66, 30, 1.25, rimPeak, rimMid, rimTail);

        // 6. 交汇点沿切线方向的微芒
        double gr = h * 0.026;
        var glintBrush = new RadialGradientBrush();
        glintBrush.GradientStops.Add(new GradientStop { Color = dark ? Rgb(1.0, 0.96, 0.90, 0.72) : WithAlpha(Colors.White, 0.90), Offset = 0 });
        glintBrush.GradientStops.Add(new GradientStop { Color = dark ? Rgb(0.96, 0.78, 0.60, 0.28) : Rgb(0.94, 0.74, 0.46, 0.36), Offset = 0.45 });
        glintBrush.GradientStops.Add(new GradientStop { Color = dark ? Rgb(0.96, 0.78, 0.60, 0) : Rgb(0.94, 0.74, 0.46, 0), Offset = 1 });
        var glint = new Ellipse
        {
            Width = gr * 2,
            Height = gr * 2,
            Fill = glintBrush,
            RenderTransformOrigin = new Point(0.5, 0.5),
            RenderTransform = new CompositeTransform { ScaleX = 1.8, ScaleY = 0.7, Rotation = ang1 + 90 },
        };
        Canvas.SetLeft(glint, f.X - gr);
        Canvas.SetTop(glint, f.Y - gr);
        Surface.Children.Add(glint);
    }
}

/// <summary>
/// 组合推理时整页背后的几何圆弧纹理与两团柔光（Mac 的 PleromaMacBackdrop）。不改变系统浅色、深色底色。
/// </summary>
public sealed class PleromaBackdrop : PleromaArtBase
{
    protected override void Draw(double w, double h)
    {
        bool dark = IsDark;
        Color accent = Accent;
        Color haze = WithAlpha(accent, dark ? 0.08 : 0.075);
        Glow(w, h, new Point(w * 0.86, h * 0.14), w * 0.65, (haze, 0), (WithAlpha(haze, 0), 1));
        Glow(w, h, new Point(w * 0.10, h * 0.84), w * 0.60, (WithAlpha(haze, haze.A / 255.0 * 0.85), 0), (WithAlpha(haze, 0), 1));

        Color line = dark ? Colors.White : accent;
        Circle(new Point(w * 0.78, h * 0.16), w * 0.44, WithAlpha(line, dark ? 0.14 : 0.15), 1.1);
        Circle(new Point(w * 0.78, h * 0.16), w * 0.62, WithAlpha(line, dark ? 0.08 : 0.09), 0.9);
        Circle(new Point(w * 1.04, h * 0.62), w * 0.70, WithAlpha(line, dark ? 0.12 : 0.13), 1.1);
        Circle(new Point(-w * 0.14, h * 0.80), w * 0.62, WithAlpha(line, dark ? 0.11 : 0.12), 1.1);
    }
}
