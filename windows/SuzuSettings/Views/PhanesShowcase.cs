using System.Diagnostics;
using System.Runtime.InteropServices.WindowsRuntime;
using System.Text.Json.Nodes;
using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using Microsoft.UI.Xaml.Shapes;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.Services.ThemeKit;
using Windows.Foundation;
using Windows.UI;

namespace SuzuSettings.Views;

/// <summary>
/// 新功能介绍的头图，同 Mac 的 PhanesShowcase.swift：同一个场景画两份，左半边不开光线追踪，右半边全开，分割线正好从晶体中间穿过。
/// 两份都由渲染引擎现画，像打字时那样轮流换选。各用一个线程，画的是同一时刻，都画好才一起换上。
/// </summary>
public sealed class PhanesShowcase : Grid
{
    private const double Zoom = 1.2, Middle = 0.42;   // 候选框放大几倍；中心在多高的地方
    private const int StayTime = 1300;                // 毫秒：每个候选选中多久
    private const double MinFrameTime = 15;           // 毫秒：高刷新率的屏幕不必每次都画
    private static readonly string[] Words = { "方寸", "绘境", "输入" };
    private static readonly Color Accent = Color.FromArgb(0xFF, 0x9B, 0x7B, 0xF7);

    private readonly Canvas[] _hosts = { new(), new() };
    private readonly Image[] _images = { new() { Stretch = Stretch.Fill }, new() { Stretch = Stretch.Fill } };
    private readonly Grid _stage = new() { Opacity = 0 };   // 画出第一张才露面
    private readonly string? _userDir;
    private ThemeFrame[]? _shown;
    private double _fit;
    private CancellationTokenSource? _running;

    public PhanesShowcase(string? userDir)
    {
        _userDir = userDir;
        IsHitTestVisible = false;
        Background = new SolidColorBrush(Color.FromArgb(0xFF, 0x0E, 0x0E, 0x14));
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetAccessibilityView(this, Microsoft.UI.Xaml.Automation.Peers.AccessibilityView.Raw);

        for (int i = 0; i < 2; i++)
        {
            _hosts[i].Children.Add(_images[i]);
            _stage.Children.Add(_hosts[i]);
        }
        Children.Add(Halves(new SolidColorBrush(Color.FromArgb(0x08, 0xFF, 0xFF, 0xFF)), Glow()));
        Children.Add(_stage);
        Children.Add(Divider());
        Children.Add(Tags());

        SizeChanged += (_, _) => Arrange();
        Loaded += (_, _) => Start();
        Unloaded += (_, _) => { if (!IsLoaded) Stop(); };   // 弹窗打开时会先发几次移出，其实还在窗口里
    }

    // ---------------------------------------------------------------- 背景、分割线和标签

    private static Grid Halves(Brush left, Brush right)
    {
        var grid = new Grid();
        grid.ColumnDefinitions.Add(new ColumnDefinition());
        grid.ColumnDefinitions.Add(new ColumnDefinition());
        var a = new Rectangle { Fill = left };
        var b = new Rectangle { Fill = right };
        SetColumn(b, 1);
        grid.Children.Add(a);
        grid.Children.Add(b);
        return grid;
    }

    private static Color Fade(Color c, double alpha) => Color.FromArgb((byte)Math.Round(alpha * 255), c.R, c.G, c.B);

    private static GradientStop Shade(Color color, double offset) => new() { Color = color, Offset = offset };

    private static RadialGradientBrush Glow()
    {
        var brush = new RadialGradientBrush { Center = new Point(0, Middle), GradientOrigin = new Point(0, Middle), RadiusX = 1.1, RadiusY = 1.1 };
        brush.GradientStops.Add(Shade(Fade(Accent, 0.34), 0));
        brush.GradientStops.Add(Shade(Fade(Accent, 0), 1));
        return brush;
    }

    private static Grid Divider()
    {
        // 光晕跟着线一起在两头淡掉
        var halo = new RadialGradientBrush { Center = new Point(0.5, 0.35), GradientOrigin = new Point(0.5, 0.35), RadiusX = 0.5, RadiusY = 0.35 };
        halo.GradientStops.Add(Shade(Fade(Accent, 0.7), 0));
        halo.GradientStops.Add(Shade(Fade(Accent, 0.3), 0.5));
        halo.GradientStops.Add(Shade(Fade(Accent, 0), 1));
        var line = new LinearGradientBrush { StartPoint = new Point(0, 0), EndPoint = new Point(0, 1) };
        Color white = Color.FromArgb(0xFF, 0xFF, 0xFF, 0xFF);
        line.GradientStops.Add(Shade(Fade(white, 0), 0));
        line.GradientStops.Add(Shade(Fade(white, 0.9), 0.2));
        line.GradientStops.Add(Shade(Fade(white, 0.9), 0.5));
        line.GradientStops.Add(Shade(Fade(white, 0), 0.7));   // 在标题上方收住，不穿过标题
        var grid = new Grid();
        grid.RowDefinitions.Add(new RowDefinition { Height = new GridLength(6, GridUnitType.Star) });
        grid.RowDefinitions.Add(new RowDefinition { Height = new GridLength(4, GridUnitType.Star) });
        var aura = new Rectangle { Fill = halo, Width = 20, HorizontalAlignment = HorizontalAlignment.Center };
        SetRowSpan(aura, 2);
        grid.Children.Add(aura);
        var core = new Rectangle { Fill = line, Width = 1.5, HorizontalAlignment = HorizontalAlignment.Center };
        SetRowSpan(core, 2);
        grid.Children.Add(core);
        // 下半截压暗，标题才看得清
        var shade = new LinearGradientBrush { StartPoint = new Point(0, 0), EndPoint = new Point(0, 1) };
        shade.GradientStops.Add(Shade(Color.FromArgb(0, 0, 0, 0), 0));
        shade.GradientStops.Add(Shade(Color.FromArgb(0x8C, 0, 0, 0), 1));
        var floor = new Rectangle { Fill = shade };
        SetRow(floor, 1);
        grid.Children.Add(floor);
        return grid;
    }

    private static Grid Tags()
    {
        static TextBlock Tag(string text, double alpha, HorizontalAlignment side, Thickness margin) => new()
        {
            Text = text, FontFamily = new FontFamily("Cascadia Mono, Consolas"), FontSize = 13, FontWeight = FontWeights.Bold, CharacterSpacing = 100,
            Foreground = new SolidColorBrush(Color.FromArgb((byte)Math.Round(alpha * 255), 0xFF, 0xFF, 0xFF)), HorizontalAlignment = side, Margin = margin,
        };
        var grid = new Grid { VerticalAlignment = VerticalAlignment.Top, Margin = new Thickness(0, 14, 0, 0) };
        grid.ColumnDefinitions.Add(new ColumnDefinition());
        grid.ColumnDefinitions.Add(new ColumnDefinition());
        TextBlock off = Tag("RT OFF", 0.5, HorizontalAlignment.Right, new Thickness(0, 0, 14, 0));
        TextBlock on = Tag("RT ON", 1, HorizontalAlignment.Left, new Thickness(14, 0, 0, 0));
        SetColumn(on, 1);
        grid.Children.Add(off);
        grid.Children.Add(on);
        return grid;
    }

    // ---------------------------------------------------------------- 出图

    /// <summary>一半的画面：自己的线程、自己的场景。</summary>
    private sealed class Half
    {
        private static readonly string Folder = System.IO.Path.Combine(AppContext.BaseDirectory, "Phanes");
        private readonly SerialThread _thread;
        private readonly string _json;

        public Half(string scene)
        {
            JsonNode look = JsonNode.Parse(AppearanceFormat.CardJson(AppearanceFormat.FromFlat(new Dictionary<string, object?>()), dark: true))!;
            look["scene_theme"] = scene;
            look["decorations_enabled"] = true;
            _json = look.ToJsonString();
            _thread = new SerialThread("SuzuSettings.Showcase." + scene);
            _thread.Post(ThemeEngine.UseOwnCache);
        }

        public Task<ThemeFrame?> DrawAsync(uint dpi, int selected, double seconds, bool restart)
        {
            var done = new TaskCompletionSource<ThemeFrame?>(TaskCreationOptions.RunContinuationsAsynchronously);
            _thread.Post(() =>
            {
                ThemeFrame? frame = null;
                try { frame = ThemeEngine.Render(_json, Folder, dpi, Words, selected, "", seconds, restart); }
                catch (Exception ex) { ErrorLog.Write(nameof(PhanesShowcase), ex); }
                finally { done.SetResult(frame); }
            });
            return done.Task;
        }

        public void Close()
        {
            _thread.Post(ThemeEngine.Release);   // 线程结束前必须释放
            _thread.Finish();
        }
    }

    private void Start()
    {
        if (_running != null || !NativePreviewRenderer.IsAvailable) return;
        _running = new CancellationTokenSource();
        _ = PlayAsync(_running.Token);
    }

    private void Stop()
    {
        _running?.Cancel();
        _running = null;
    }

    private async Task PlayAsync(CancellationToken stopped)
    {
        Half[] halves = { new("rt-off"), new("rt-on") };
        try
        {
            bool still = CalmMotion.HoldsStill(_userDir);
            var clock = Stopwatch.StartNew();
            for (bool first = true; ; first = false)
            {
                double now = clock.Elapsed.TotalMilliseconds;
                int selected = (int)(now / StayTime) % Words.Length;
                uint dpi = (uint)Math.Round(96 * Zoom * (XamlRoot?.RasterizationScale ?? 1));
                ThemeFrame?[] frames = await Task.WhenAll(halves.Select(h => h.DrawAsync(dpi, selected, now / 1000, first)));
                if (stopped.IsCancellationRequested || frames[0] is not { } off || frames[1] is not { } on) return;
                Show(off, on);
                if (still) return;
                do await GalleryMiniPreview.NextScreenFrame(stopped);
                while (clock.Elapsed.TotalMilliseconds - now < MinFrameTime);
            }
        }
        catch (OperationCanceledException)
        {
        }
        catch (Exception ex)
        {
            ErrorLog.Write(nameof(PhanesShowcase), ex);
        }
        finally
        {
            foreach (Half half in halves) half.Close();
        }
    }

    private void Show(params ThemeFrame[] frames)
    {
        for (int i = 0; i < 2; i++)
        {
            ThemeFrame f = frames[i];
            if (_images[i].Source is not WriteableBitmap bitmap || bitmap.PixelWidth != f.Width || bitmap.PixelHeight != f.Height)
                _images[i].Source = bitmap = new WriteableBitmap(f.Width, f.Height);
            using (Stream stream = bitmap.PixelBuffer.AsStream()) stream.Write(f.Pixels, 0, f.Pixels.Length);
            bitmap.Invalidate();
        }
        _shown = frames;
        Arrange();
        _stage.Opacity = 1;
    }

    /// <summary>两张图的候选框都以分割线为中心，各露半边。</summary>
    private void Arrange()
    {
        double w = ActualWidth, h = ActualHeight, px = XamlRoot?.RasterizationScale ?? 1;
        if (w <= 0 || h <= 0) return;
        Clip = new RectangleGeometry { Rect = new Rect(0, 0, w, h) };
        _hosts[0].Clip = new RectangleGeometry { Rect = new Rect(0, 0, w / 2, h) };
        _hosts[1].Clip = new RectangleGeometry { Rect = new Rect(w / 2, 0, w / 2, h) };
        if (_shown is not { } shown) return;
        if (_fit <= 0) _fit = Math.Min(1, w * 0.84 / (shown[1].PanelWidth / px));   // 定下来就不再变，换选时不跟着晃
        for (int i = 0; i < 2; i++)
        {
            ThemeFrame f = shown[i];
            double unit = _fit / px;   // 每像素多少 DIP
            _images[i].Width = f.Width * unit;
            _images[i].Height = f.Height * unit;
            Canvas.SetLeft(_images[i], Math.Round((w / 2 - (f.X + f.PanelWidth / 2.0) * unit) * px) / px);
            Canvas.SetTop(_images[i], Math.Round((h * Middle - (f.Y + f.PanelHeight / 2.0) * unit) * px) / px);
        }
    }
}
