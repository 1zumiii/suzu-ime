using System.Numerics;
using Microsoft.UI;
using Microsoft.UI.Composition;
using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Automation.Peers;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Hosting;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Models;
using Windows.UI;

namespace SuzuSettings.Views;

/// <summary>
/// 进出方寸绘境的过场，画法和数值同 Mac 的 ApertureWipe.swift：上下合幕，中央取景框对焦扫光，换页后从中央撑开。
/// 换页会卡住界面线程，所以动画全部交给 Composition 播放，这里只管什么时候换页和散开。
/// </summary>
public sealed class ApertureWipe
{
    private const float DotStep = 18, EdgeLine = 1.5f, BeamWidth = 88;
    private const int RevealSteps = 24;

    private readonly Grid _layer;
    private readonly Compositor _compositor;
    private readonly List<IDisposable> _owned = new();
    private readonly CancellationTokenSource _stop = new();
    private readonly float _w, _h, _scale;
    private readonly bool _dark, _back;
    private readonly Color _center, _outer, _accent, _cyan, _subtext;
    private Action? _change;
    private bool _done;

    private SpriteVisual _stage = null!;                 // 底图，按 _mask 露出来
    private ContainerVisual _curtains = null!;           // 遮罩：合幕时的上下两片
    private ShapeVisual _around = null!;                 // 遮罩：揭幕时洞以外的部分
    private CompositionRoundedRectangleGeometry _hole = null!, _rim = null!;
    private ShapeVisual _rimLine = null!;
    private ContainerVisual _reticle = null!;
    private Visual? _caption;

    private double Covering => _back ? 0.21 : 0.25;
    private double Holding => _back ? 0.08 : 0.12;
    private double Leaving => _back ? 0.25 : 0.31;

    private ApertureWipe(Grid layer, bool dark, bool back, Action change)
    {
        _layer = layer;
        _dark = dark;
        _back = back;
        _change = change;
        _w = (float)layer.ActualWidth;
        _h = (float)layer.ActualHeight;
        _scale = (float)(layer.XamlRoot?.RasterizationScale ?? 1);
        (_center, _outer) = dark ? (Rgb(0x17171E), Rgb(0x111117)) : (Rgb(0xF5F2EC), Rgb(0xEAE5DB));
        (_accent, _cyan) = dark ? (Rgb(0x9B7BF7), Rgb(0x6FB8F2)) : (Rgb(0x4F80CF), Rgb(0x6CAAE0));
        _subtext = dark ? Rgb(0x8D8B9F) : Rgb(0x7A736A);
        _compositor = ElementCompositionPreview.GetElementVisual(layer).Compositor;
    }

    /// <summary>
    /// 开始过场，盖满窗口后调用 change 换页。back 为返回设置，快一些，也不写字。layer 要盖住整个窗口、不挡鼠标，平时收起；
    /// 它没有排好版时直接换页，返回 null。
    /// </summary>
    public static ApertureWipe? Start(Grid layer, bool dark, bool back, Action change)
    {
        layer.Visibility = Visibility.Visible;
        layer.UpdateLayout();
        if (!(layer.ActualWidth > 0 && layer.ActualHeight > 0))
        {
            layer.Visibility = Visibility.Collapsed;
            change();
            return null;
        }
        var wipe = new ApertureWipe(layer, dark, back, change);
        try
        {
            wipe.Build();
            wipe.Cover();
        }
        catch (Exception ex)
        {
            ErrorLog.Write(nameof(ApertureWipe), ex);   // 画不出来也要能换页
            wipe.Finish();
            return null;
        }
        layer.SizeChanged += wipe.OnResized;
        _ = wipe.RunAsync();
        return wipe;
    }

    /// <summary>立即收起。还没换页时，runChange 决定要不要补上。</summary>
    public void Finish(bool runChange = true)
    {
        if (_done) return;
        _done = true;
        _stop.Cancel();
        _layer.SizeChanged -= OnResized;
        foreach (UIElement child in _layer.Children) ElementCompositionPreview.SetElementChildVisual(child, null);
        _layer.Children.Clear();
        _layer.Visibility = Visibility.Collapsed;
        foreach (IDisposable d in Enumerable.Reverse(_owned)) d.Dispose();
        _owned.Clear();
        Action? change = _change;
        _change = null;
        if (runChange) change?.Invoke();
    }

    private void OnResized(object sender, SizeChangedEventArgs e) => Finish();   // 窗口大小变了，画好的盖不满

    private async Task RunAsync()
    {
        try
        {
            await Task.Delay(TimeSpan.FromSeconds(Covering + 0.03), _stop.Token);
            Action? change = _change;
            _change = null;
            change?.Invoke();
            await Task.Delay(20, _stop.Token);   // 新页面在这中间排版，排得慢就多等
            await Task.Delay(TimeSpan.FromSeconds(Holding), _stop.Token);
            Reveal();
            await Task.Delay(TimeSpan.FromSeconds(Leaving + 0.03), _stop.Token);
            Finish();
        }
        catch (OperationCanceledException)
        {
            // 新的切换或窗口大小变化已经接手
        }
        catch (Exception ex)
        {
            ErrorLog.Write(nameof(ApertureWipe), ex);
            Finish();
        }
    }

    // ---------------------------------------------------------------- 画面

    private static Color Rgb(uint hex) => Color.FromArgb(255, (byte)(hex >> 16), (byte)(hex >> 8), (byte)hex);
    private static Color Fade(Color c, double alpha) => Color.FromArgb((byte)Math.Round(alpha * 255), c.R, c.G, c.B);

    private T Own<T>(T item) where T : IDisposable
    {
        _owned.Add(item);
        return item;
    }

    private void Build()
    {
        var root = Own(_compositor.CreateContainerVisual());
        root.Size = new Vector2(_w, _h);
        root.Clip = Own(_compositor.CreateInsetClip());

        _stage = Sprite(_w, _h, Masked(Backdrop(), Mask()));
        root.Children.InsertAtTop(_stage);

        _rim = Own(_compositor.CreateRoundedRectangleGeometry());
        _rimLine = Shapes(_w, _h);
        _rimLine.Shapes.Add(Stroke(_rim, Solid(Fade(_accent, 0.88)), 1.4f));
        _rimLine.Opacity = 0;
        root.Children.InsertAtTop(_rimLine);

        float fw = Math.Clamp(_w * 0.28f, 190, 280), fh = Math.Clamp(_h * 0.24f, 96, 136);
        _reticle = Reticle(fw, fh);
        root.Children.InsertAtTop(_reticle);

        var host = new Border();
        AutomationProperties.SetAccessibilityView(host, AccessibilityView.Raw);
        _layer.Children.Add(host);
        ElementCompositionPreview.SetElementChildVisual(host, root);
        if (!_back) AddCaption(fw, fh);
    }

    /// <summary>底图：底色、两团柔光、点阵、基准线、刻度，和两条慢慢转的大弧线。</summary>
    private Visual Backdrop()
    {
        var all = Own(_compositor.CreateContainerVisual());
        all.Size = new Vector2(_w, _h);
        var middle = new Vector2(_w / 2, _h / 2);

        float far = Math.Max(_w, _h) * 0.72f;
        all.Children.InsertAtTop(Sprite(_w, _h, Radial(middle, far, (10 / far, _center), (1, _outer))));
        all.Children.InsertAtTop(Sprite(_w, _h, Radial(new(_w * 0.80f, _h * 0.18f), _w * 0.56f, (0, Fade(_accent, _dark ? 0.17 : 0.13)), (1, Fade(_accent, 0)))));
        all.Children.InsertAtTop(Sprite(_w, _h, Radial(new(_w * 0.18f, _h * 0.84f), _w * 0.50f, (0, Fade(_cyan, 0.11)), (1, Fade(_cyan, 0)))));

        ShapeVisual lines = Shapes(_w, _h);
        // 点阵：一行点就是一条虚线。越靠边越淡
        double peak = _dark ? 0.24 : 0.20;
        CompositionBrush dots = Radial(middle, (float)Math.Sqrt(_w * _w + _h * _h) * 0.52f, (0, Fade(_accent, peak)), (1, Fade(_accent, 0.18 * peak)));
        const float dot = 1.6f;
        for (float y = _h % DotStep / 2; y < _h; y += DotStep)
        {
            CompositionSpriteShape row = Line(lines, _w % DotStep / 2 - dot / 2, y, _w, y, dots, dot);
            row.StrokeDashArray.Add(dot);              // 这里按实际长度算，不乘线宽
            row.StrokeDashArray.Add(DotStep - dot);
        }

        Axis(all, new(0, _h / 2 - 0.5f), new(_w, 1), _dark ? 0.11 : 0.13, _dark ? 0.18 : 0.20);
        Axis(all, new(_w / 2 - 0.5f, 0), new(1, _h), _dark ? 0.10 : 0.12, _dark ? 0.15 : 0.17);

        CompositionBrush tick = Solid(Fade(_accent, _dark ? 0.22 : 0.26));
        for (int i = -5; i <= 5; i++)
        {
            float x = _w / 2 + i * 32, len = i == 0 ? 7 : 3.5f;
            Line(lines, x, 16, x, 16 + len, tick, 1);
            Line(lines, x, _h - 16, x, _h - 16 - len, tick, 1);
        }
        for (int i = -3; i <= 3; i++)
        {
            float y = _h / 2 + i * 32, len = i == 0 ? 7 : 3.5f;
            Line(lines, 18, y, 18 + len, y, tick, 1);
            Line(lines, _w - 18, y, _w - 18 - len, y, tick, 1);
        }
        foreach (float x in new[] { 28, _w - 28 })
        {
            foreach (float y in new[] { 28, _h - 28 })
            {
                Line(lines, x - 3.5f, y, x + 3.5f, y, tick, 1);
                Line(lines, x, y - 3.5f, x, y + 3.5f, tick, 1);
            }
        }
        all.Children.InsertAtTop(lines);

        // 角度从右侧起顺时针算
        ShapeVisual arcs = Shapes(_w, _h);
        Arc(arcs, new(_w * 0.86f, _h * 0.14f), _w * 0.46f, 0.30, 1.45 * Math.PI, Fade(_accent, _dark ? 0.18 : 0.20), -0.4f);
        Arc(arcs, new(_w * 0.08f, _h * 0.94f), _w * 0.52f, -0.70 * Math.PI, 0.20, Fade(_cyan, _dark ? 0.13 : 0.16), 0.3f);
        all.Children.InsertAtTop(arcs);
        return all;
    }

    private void Axis(ContainerVisual into, Vector2 at, Vector2 size, double mid, double peak)
    {
        SpriteVisual line = Sprite(size.X, size.Y, Across(size.Y > size.X, (0, Fade(_accent, 0)), (0.25f, Fade(_accent, mid)),
            (0.5f, Fade(_accent, peak)), (0.75f, Fade(_accent, mid)), (1, Fade(_accent, 0))));
        line.Offset = new Vector3(at, 0);
        into.Children.InsertAtTop(line);
    }

    private void Arc(ShapeVisual into, Vector2 center, float radius, double start, double end, Color color, float turn)
    {
        // 整圈的一段。椭圆从右侧起笔，起点靠转动整条来定，免得跨过接缝
        var circle = Own(_compositor.CreateEllipseGeometry());
        circle.Radius = new Vector2(radius);
        circle.TrimEnd = (float)((end - start) / (2 * Math.PI));
        CompositionSpriteShape arc = Stroke(circle, Solid(color), 1);
        arc.Offset = center;
        arc.RotationAngle = (float)start;
        into.Shapes.Add(arc);
        // 换页要停多久说不准，时长和角度都按全程的 5 倍给，免得半路转完
        arc.StartAnimation("RotationAngle", Scalar((Covering + Holding + Leaving) * 5, 0, (0, (float)start, null), (1, (float)start + turn, Linear)));
    }

    /// <summary>遮罩：白色的地方露出底图。合幕是上下两片，揭幕是很粗的圆角矩形描边，内沿正好是洞。</summary>
    private Visual Mask()
    {
        var all = Own(_compositor.CreateContainerVisual());
        all.Size = new Vector2(_w, _h);
        CompositionBrush white = Solid(Colors.White);

        _curtains = Own(_compositor.CreateContainerVisual());
        _curtains.Size = all.Size;
        SpriteVisual top = Sprite(_w, 0, white), bottom = Sprite(_w, 0, white);
        bottom.AnchorPoint = new Vector2(0, 1);
        bottom.Offset = new Vector3(0, _h, 0);
        _curtains.Children.InsertAtTop(top);
        _curtains.Children.InsertAtTop(bottom);
        all.Children.InsertAtTop(_curtains);

        _hole = Own(_compositor.CreateRoundedRectangleGeometry());
        _around = Shapes(_w, _h);
        _around.Shapes.Add(Stroke(_hole, white, Thick));
        _around.IsVisible = false;
        all.Children.InsertAtTop(_around);
        return all;
    }

    private float Thick => Math.Max(_w, _h);

    private CompositionBrush Masked(Visual source, Visual mask)
    {
        var brush = Own(_compositor.CreateMaskBrush());
        brush.Source = Picture(source);
        brush.Mask = Picture(mask);
        return brush;
    }

    /// <summary>把一组画面当成一张图用，会跟着动画更新。先按屏幕倍率放大再取，细线才清楚。</summary>
    private CompositionSurfaceBrush Picture(Visual source)
    {
        source.Scale = new Vector3(_scale, _scale, 1);
        var holder = Own(_compositor.CreateContainerVisual());
        holder.Size = new Vector2(_w, _h) * _scale;
        holder.Children.InsertAtTop(source);
        var surface = Own(_compositor.CreateVisualSurface());
        surface.SourceVisual = holder;
        surface.SourceSize = holder.Size;
        var brush = Own(_compositor.CreateSurfaceBrush(surface));
        brush.Stretch = CompositionStretch.Fill;
        return brush;
    }

    private ContainerVisual Reticle(float fw, float fh)
    {
        var all = Own(_compositor.CreateContainerVisual());
        all.Size = new Vector2(fw, fh);
        all.CenterPoint = new Vector3(fw / 2, fh / 2, 0);
        all.Offset = new Vector3((_w - fw) / 2, (_h - fh) / 2, 0);
        all.Opacity = 0;

        float gw = fw + 88, gh = fh + 88;
        var glow = Own(_compositor.CreateRadialGradientBrush());   // 默认按图形大小，正好是贴着四边的椭圆
        Stops(glow, (0, Fade(_accent, _dark ? 0.20 : 0.13)), (1, Fade(_accent, 0)));
        SpriteVisual soft = Sprite(gw, gh, glow);
        soft.Offset = new Vector3(-44, -44, 0);
        all.Children.InsertAtTop(soft);

        // 扫光，两边渐隐
        var window = Own(_compositor.CreateContainerVisual());
        window.Size = all.Size;
        window.Clip = Own(_compositor.CreateInsetClip());
        SpriteVisual beam = Sprite(BeamWidth, fh, Across(false, (0, Fade(_accent, 0)), (0.40f, Fade(_accent, 0.22)),
            (0.50f, Fade(Colors.White, _dark ? 0.36 : 0.48)), (0.60f, Fade(_accent, 0.22)), (1, Fade(_accent, 0))));
        beam.Offset = new Vector3(-BeamWidth * 1.05f, 0, 0);
        window.Children.InsertAtTop(beam);
        all.Children.InsertAtTop(window);
        beam.StartAnimation("Offset.X", Scalar(Math.Max(0.14, Holding + 0.06), Covering - 0.02,
            (0, -BeamWidth * 1.05f, null), (1, fw + BeamWidth * 0.05f, Focus)));

        // 细外框和十字准星
        ShapeVisual fine = Shapes(fw, fh);
        CompositionBrush outline = Solid(Fade(_accent, 0.26)), cross = Solid(Fade(_accent, 0.62));
        Line(fine, 0, 0, fw, 0, outline, 1);
        Line(fine, 0, fh, fw, fh, outline, 1);
        Line(fine, 0, 0, 0, fh, outline, 1);
        Line(fine, fw, 0, fw, fh, outline, 1);
        Line(fine, fw / 2 - 7, fh / 2, fw / 2 + 7, fh / 2, cross, 1);
        Line(fine, fw / 2, fh / 2 - 7, fw / 2, fh / 2 + 7, cross, 1);
        all.Children.InsertAtTop(fine);

        // 四角取景标。深色下带一圈光，四周留出光的位置
        const float pad = 24, arm = 17;
        ShapeVisual corners = Shapes(fw + pad * 2, fh + pad * 2);
        CompositionBrush solid = Solid(_accent);
        foreach ((float x, float dx) in new[] { (pad, arm), (pad + fw, -arm) })
        {
            foreach ((float y, float dy) in new[] { (pad, arm), (pad + fh, -arm) })
            {
                Round(Line(corners, x, y, x + dx, y, solid, 2.1f));
                Round(Line(corners, x, y, x, y + dy, solid, 2.1f));
            }
        }
        var lit = Own(_compositor.CreateLayerVisual());
        lit.Size = corners.Size;
        lit.Offset = new Vector3(-pad, -pad, 0);
        lit.Children.InsertAtTop(corners);
        if (_dark)
        {
            var shine = Own(_compositor.CreateDropShadow());
            shine.Color = _accent;
            shine.Opacity = 0.55f;
            shine.BlurRadius = 14;
            shine.Offset = Vector3.Zero;
            shine.SourcePolicy = CompositionDropShadowSourcePolicy.InheritFromVisualContent;
            lit.Shadow = shine;
        }
        all.Children.InsertAtTop(lit);
        return all;

        static void Round(CompositionSpriteShape line) => line.StrokeStartCap = line.StrokeEndCap = CompositionStrokeCap.Round;
    }

    private void AddCaption(float fw, float fh)
    {
        var text = new TextBlock
        {
            Text = "方寸绘境 · STUDIO",
            FontFamily = new FontFamily("Cascadia Mono, Consolas, Microsoft YaHei UI"),
            FontSize = 10.5,
            FontWeight = FontWeights.Medium,
            CharacterSpacing = 114,
            Foreground = new SolidColorBrush(_subtext),
            Width = fw + 80,
            TextAlignment = TextAlignment.Center,
            HorizontalAlignment = HorizontalAlignment.Left,
            VerticalAlignment = VerticalAlignment.Top,
            Margin = new Thickness((_w - fw) / 2 - 40, (_h + fh) / 2 + 10, 0, 0),
        };
        AutomationProperties.SetAccessibilityView(text, AccessibilityView.Raw);
        _layer.Children.Add(text);
        _caption = ElementCompositionPreview.GetElementVisual(text);
        _caption.CenterPoint = new Vector3((fw + 80) / 2, -10 - fh / 2, 0);   // 跟取景框绕同一点缩放
        _caption.Opacity = 0;
    }

    // ---------------------------------------------------------------- 动画

    private void Cover()
    {
        float half = _h / 2 + 1;
        foreach (Visual curtain in _curtains.Children) curtain.StartAnimation("Size.Y", Scalar(Covering, 0, (0, 0, null), (1, half, Close)));

        // 两片前沿各有一条细线
        CompositionBrush glow = Across(false, (0, Fade(_accent, 0)), (0.5f, Fade(_accent, 0.75)), (1, Fade(_accent, 0)));
        foreach (float from in new[] { 0, _h })
        {
            SpriteVisual edge = Sprite(_w, EdgeLine, glow);
            edge.Opacity = 0;
            ((ContainerVisual)_stage.Parent).Children.InsertAbove(edge, _stage);
            edge.StartAnimation("Offset.Y", Scalar(Covering, 0, (0, from - EdgeLine / 2, null), (1, (_h - EdgeLine) / 2, Close)));
            edge.StartAnimation("Opacity", EdgeFade());
        }

        float met = (float)(Covering / (Covering + Holding));
        foreach (Visual v in Framed)
        {
            v.StartAnimation("Opacity", Scalar(Covering * 0.65, Covering * 0.30, (0, 0, null), (1, 1, Close)));
            v.StartAnimation("Scale", Scaling(Covering + Holding, (0, 1.15f, null), (met, 1.03f, Close), (1, 0.98f, Focus)));
        }
    }

    private IEnumerable<Visual> Framed => _caption is null ? new Visual[] { _reticle } : new[] { _reticle, _caption };

    private void Reveal()
    {
        // 洞从中央的 1% 撑到比窗口大一圈，圆角同时变直
        float t = Thick;
        Vector2KeyFrameAnimation size = Vector(Leaving), at = Vector(Leaving), round = Vector(Leaving);
        Vector2KeyFrameAnimation wideSize = Vector(Leaving), wideAt = Vector(Leaving), wideRound = Vector(Leaving);
        for (int i = 0; i <= RevealSteps; i++)
        {
            float k = (float)i / RevealSteps;
            (Vector2 hole, float r) = HoleAt(k, _w, _h);
            Vector2 corner = (new Vector2(_w, _h) - hole) / 2;
            size.InsertKeyFrame(k, hole, Linear);
            at.InsertKeyFrame(k, corner, Linear);
            round.InsertKeyFrame(k, new Vector2(r), Linear);
            wideSize.InsertKeyFrame(k, hole + new Vector2(t), Linear);
            wideAt.InsertKeyFrame(k, corner - new Vector2(t / 2), Linear);
            wideRound.InsertKeyFrame(k, new Vector2(r + t / 2), Linear);
            if (i > 0) continue;
            (_rim.Size, _rim.Offset, _rim.CornerRadius) = (hole, corner, new Vector2(r));
            (_hole.Size, _hole.Offset, _hole.CornerRadius) = (hole + new Vector2(t), corner - new Vector2(t / 2), new Vector2(r + t / 2));
        }
        _rim.StartAnimation("Size", size);
        _rim.StartAnimation("Offset", at);
        _rim.StartAnimation("CornerRadius", round);
        _hole.StartAnimation("Size", wideSize);
        _hole.StartAnimation("Offset", wideAt);
        _hole.StartAnimation("CornerRadius", wideRound);
        _around.IsVisible = true;
        _curtains.IsVisible = false;

        _stage.StartAnimation("Opacity", Scalar(Leaving, 0, (0, 1, null), (1, 0.65f, Open)));
        _rimLine.StartAnimation("Opacity", Scalar(Leaving, 0, (0, 0.88f, null), (1, 0, Open)));
        foreach (Visual v in Framed)
        {
            v.StartAnimation("Scale", Scaling(Leaving, (0, 0.98f, null), (1, 1.95f, Open)));
            v.StartAnimation("Opacity", Scalar(Leaving * 0.68, 0, (0, 1, null), (1, 0, Open)));
        }
    }

    /// <summary>揭幕到 t（0～1）时洞的大小和圆角，按 easeInOutCubic。</summary>
    private static (Vector2 Size, float Radius) HoleAt(double t, double w, double h)
    {
        double e = t < 0.5 ? 4 * t * t * t : 1 - Math.Pow(-2 * t + 2, 3) / 2;
        double hw = Math.Max(2, w * (0.01 + 1.11 * e)), hh = Math.Max(2, h * (0.01 + 1.11 * e));
        return (new Vector2((float)hw, (float)hh), (float)Math.Min(Math.Min(hw, hh) / 2, Math.Max(0, 18 * (1 - e))));
    }

    private CompositionEasingFunction? _close, _focus, _open, _linear;
    private CompositionEasingFunction Close => _close ??= Own(_compositor.CreateCubicBezierEasingFunction(new(0.22f, 1), new(0.36f, 1)));
    private CompositionEasingFunction Focus => _focus ??= Own(_compositor.CreateCubicBezierEasingFunction(new(0.25f, 0.85f), new(0.35f, 1)));
    private CompositionEasingFunction Open => _open ??= Own(_compositor.CreateCubicBezierEasingFunction(new(0.76f, 0), new(0.24f, 1)));
    private CompositionEasingFunction Linear => _linear ??= Own(_compositor.CreateLinearEasingFunction());

    private ScalarKeyFrameAnimation Scalar(double seconds, double delay, params (float At, float Value, CompositionEasingFunction? Ease)[] keys)
    {
        ScalarKeyFrameAnimation a = Own(_compositor.CreateScalarKeyFrameAnimation());
        foreach (var (at, value, ease) in keys) a.InsertKeyFrame(at, value, ease ?? Linear);
        a.Duration = TimeSpan.FromSeconds(seconds);
        if (delay > 0) a.DelayTime = TimeSpan.FromSeconds(delay);
        a.DelayBehavior = AnimationDelayBehavior.SetInitialValueBeforeDelay;
        return a;
    }

    private Vector3KeyFrameAnimation Scaling(double seconds, params (float At, float Value, CompositionEasingFunction? Ease)[] keys)
    {
        Vector3KeyFrameAnimation a = Own(_compositor.CreateVector3KeyFrameAnimation());
        foreach (var (at, value, ease) in keys) a.InsertKeyFrame(at, new Vector3(value, value, 1), ease ?? Linear);
        a.Duration = TimeSpan.FromSeconds(seconds);
        return a;
    }

    private Vector2KeyFrameAnimation Vector(double seconds)
    {
        Vector2KeyFrameAnimation a = Own(_compositor.CreateVector2KeyFrameAnimation());
        a.Duration = TimeSpan.FromSeconds(seconds);
        return a;
    }

    /// <summary>前沿细线的亮度。Mac 上整段按合幕的曲线推进，先快后慢，这里把各个点换算成实际时刻。</summary>
    private ScalarKeyFrameAnimation EdgeFade()
    {
        ScalarKeyFrameAnimation a = Scalar(Covering + 0.04, 0, (0, 0, null));
        const int n = 24;
        for (int i = 1; i <= n; i++)
        {
            double p = (double)i / n, x = Bezier(p, 0.22, 0.36), y = Bezier(p, 1, 1);
            double v = y < 0.15 ? 0.9 * y / 0.15 : y < 0.85 ? 0.9 - 0.15 * (y - 0.15) / 0.70 : 0.75 * (1 - y) / 0.15;
            a.InsertKeyFrame((float)x, (float)Math.Max(0, v), Linear);
        }
        return a;

        static double Bezier(double t, double a, double b) => 3 * (1 - t) * (1 - t) * t * a + 3 * (1 - t) * t * t * b + t * t * t;
    }

    // ---------------------------------------------------------------- 小件

    private CompositionBrush Solid(Color color) => Own(_compositor.CreateColorBrush(color));

    private CompositionBrush Radial(Vector2 center, float radius, params (float At, Color Color)[] stops)
    {
        var brush = Own(_compositor.CreateRadialGradientBrush());
        brush.MappingMode = CompositionMappingMode.Absolute;
        brush.EllipseCenter = center;
        brush.EllipseRadius = new Vector2(radius);
        return Stops(brush, stops);
    }

    private CompositionBrush Across(bool down, params (float At, Color Color)[] stops)
    {
        var brush = Own(_compositor.CreateLinearGradientBrush());
        brush.EndPoint = down ? new Vector2(0, 1) : new Vector2(1, 0);
        return Stops(brush, stops);
    }

    private CompositionBrush Stops(CompositionGradientBrush brush, params (float At, Color Color)[] stops)
    {
        foreach (var (at, color) in stops) brush.ColorStops.Add(Own(_compositor.CreateColorGradientStop(at, color)));
        return brush;
    }

    private SpriteVisual Sprite(float w, float h, CompositionBrush brush)
    {
        SpriteVisual v = Own(_compositor.CreateSpriteVisual());
        v.Size = new Vector2(w, h);
        v.Brush = brush;
        return v;
    }

    private ShapeVisual Shapes(float w, float h)
    {
        ShapeVisual v = Own(_compositor.CreateShapeVisual());
        v.Size = new Vector2(w, h);
        return v;
    }

    private CompositionSpriteShape Stroke(CompositionGeometry geometry, CompositionBrush brush, float width)
    {
        CompositionSpriteShape s = Own(_compositor.CreateSpriteShape(geometry));
        s.StrokeBrush = brush;
        s.StrokeThickness = width;
        return s;
    }

    private CompositionSpriteShape Line(ShapeVisual into, float x0, float y0, float x1, float y1, CompositionBrush brush, float width)
    {
        var line = Own(_compositor.CreateLineGeometry());
        line.Start = new Vector2(x0, y0);
        line.End = new Vector2(x1, y1);
        CompositionSpriteShape s = Stroke(line, brush, width);
        into.Shapes.Add(s);
        return s;
    }
}
