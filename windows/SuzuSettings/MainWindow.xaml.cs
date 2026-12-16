using System.ComponentModel;
using System.Diagnostics;
using System.Numerics;
using Microsoft.UI.Composition;
using Microsoft.UI.Xaml.Hosting;
using System.Runtime.InteropServices;
using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Animation;
using SuzuSettings.Models;
using SuzuSettings.Pages;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using SuzuSettings.Views;
using Windows.Graphics;
using WinRT.Interop;

namespace SuzuSettings;

/// <summary>导航壳：只负责窗口外观、导航项与 Frame 的衔接，业务状态全部在 <see cref="ShellViewModel"/>。</summary>
public sealed partial class MainWindow : Window
{
    private bool _initialized;
    private bool _guideOpen;
    private readonly SetupGuideState _guideState = new();
    private readonly SettingsThemeState _themeState = new();
    private readonly SyzygyThemeState _syzygyThemeState = new();

    public MainWindow(ShellViewModel viewModel)
    {
        ViewModel = viewModel;
        InitializeComponent();
        Bindings.Update();

        SystemBackdrop = new MicaBackdrop();
        ExtendsContentIntoTitleBar = true;
        SetTitleBar(AppTitleBar);

        ViewModel.PropertyChanged += OnViewModelPropertyChanged;
        ConfigureWindowSize();
        InitTheme();
        SyzygyTheme.Changed += OnSyzygyChanged;
        SyzygyTheme.ModeReported += OnSyzygyModeReported;
        OnSyzygyChanged();
        Closed += (_, _) =>
        {
            SyzygyTheme.Changed -= OnSyzygyChanged;
            SyzygyTheme.ModeReported -= OnSyzygyModeReported;
        };
        Activated += OnFirstActivated;
    }

    public ShellViewModel ViewModel { get; }

    public IntPtr WindowHandle => WindowNative.GetWindowHandle(this);

    [DllImport("user32.dll")]
    private static extern uint GetDpiForWindow(IntPtr hwnd);

    private void ConfigureWindowSize()
    {
        try
        {
            WindowId windowId = Win32Interop.GetWindowIdFromWindow(WindowHandle);
            AppWindow appWindow = AppWindow.GetFromWindowId(windowId);
            // 没有这一步，标题栏和任务栏显示的是空白的默认程序图标。
            string iconPath = Path.Combine(AppContext.BaseDirectory, "Assets", "suzu.ico");
            if (File.Exists(iconPath))
            {
                appWindow.SetIcon(iconPath);
            }
            uint dpi = GetDpiForWindow(WindowHandle);
            double scale = dpi >= 48 ? dpi / 96.0 : 1.0;

            int width = (int)Math.Round(1200 * scale);
            int height = (int)Math.Round(860 * scale);

            DisplayArea? displayArea = DisplayArea.GetFromWindowId(windowId, DisplayAreaFallback.Primary);
            if (displayArea != null)
            {
                RectInt32 wa = displayArea.WorkArea;
                width = Math.Min(width, (int)(wa.Width * 0.9));
                height = Math.Min(height, (int)(wa.Height * 0.9));
                appWindow.Resize(new SizeInt32(width, height));
                int x = wa.X + (wa.Width - width) / 2;
                int y = wa.Y + (wa.Height - height) / 2;
                appWindow.Move(new PointInt32(x, y));
            }
            else
            {
                appWindow.Resize(new SizeInt32(width, height));
            }
        }
        catch (Exception ex)
        {
            Trace.TraceWarning("调整窗口初始尺寸失败：" + ex.Message);
        }
    }

    // 事件处理器允许 async void，整个主体包在 try/catch 里，失败走反馈条。
    private async void OnFirstActivated(object sender, WindowActivatedEventArgs args)
    {
        if (_initialized) return;
        _initialized = true;
        try
        {
            await ViewModel.InitializeAsync();
            if (!SelectPage(Program.StartPage)) NavView.SelectedItem = NavAppearance;
            if (Program.PreviewUpdate)
            {
                ShowUpdatePreview();
                return;
            }
            // 升级后第一次打开：这一版引导还没弹过，直接打开推理模式那一步（全新安装由安装程序以 --page guide 打开整个引导）
            if (Program.StartPage != "guide" && _guideState.NeedsShow()) _ = ShowGuideAsync(SetupGuideViewModel.ModelStep);
        }
        catch (Exception ex)
        {
            ErrorLog.Write(nameof(MainWindow), ex);
            ViewModel.Show(FeedbackSeverity.Error, "操作未能完成", ErrorLog.FirstLine(ex.Message));
        }
    }

    /// <summary>--preview-update：切到“状态与诊断”，用内置说明打开更新弹窗。</summary>
    public void ShowUpdatePreview()
    {
        SelectPage("status");
        (ViewModel.PageFor("status") as StatusViewModel)?.ShowUpdatePreview();
    }

    /// <summary>选中 Tag 为 tag 的导航项；没有这一项返回 false。</summary>
    public bool SelectPage(string? tag)
    {
        if (string.IsNullOrEmpty(tag)) return false;
        if (tag == "guide")
        {
            NavView.SelectedItem ??= NavAppearance;
            _ = ShowGuideAsync();
            return true;
        }
        foreach (object o in NavView.MenuItems.Concat(NavView.FooterMenuItems))
        {
            if (o is NavigationViewItem item && item.Tag?.ToString() == tag)
            {
                NavView.SelectedItem = item;
                return true;
            }
        }
        return false;
    }

    // 照 Mac：进入 Syzygy 自动切深色、退出切回浅色，只在模式真正变化时切一次
    private void OnSyzygyModeReported(bool syzygy, bool initial)
    {
        string? mode = initial ? _syzygyThemeState.OnInitial(syzygy) : _syzygyThemeState.OnChanged(syzygy);
        if (mode == null) return;
        // 打开窗口时那次同步直接换（Mac 也不播），使用中切换模式时从右上角播波纹
        SwitchTheme(mode, animated: !initial, fromButton: false);
    }

    private void OnSyzygyChanged() =>
        Backdrop.Visibility = SyzygyTheme.Active ? Visibility.Visible : Visibility.Collapsed;

    private void OnGuideClick(object sender, RoutedEventArgs e) => _ = ShowGuideAsync();

    private FrameworkElement ThemeRoot => (FrameworkElement)Content;

    private void InitTheme()
    {
        ThemeRoot.RequestedTheme = ToElementTheme(_themeState.Load());
        ThemeRoot.ActualThemeChanged += (_, _) => UpdateThemeChrome();
        NavView.PaneOpening += (_, _) => GuideButton.Visibility = Visibility.Visible;
        NavView.PaneClosing += (_, _) => GuideButton.Visibility = Visibility.Collapsed;
        UpdateThemeChrome();
    }

    private void OnThemeToggleClick(object sender, RoutedEventArgs e)
    {
        string next = SettingsThemeState.Toggle(ThemeRoot.ActualTheme == ElementTheme.Dark);
        SwitchTheme(next, animated: true, fromButton: true);
    }

    private int _rippleGeneration;

    /// <summary>
    /// 照 Mac 的 triggerThemeSwitch：从切换按钮（手动）或右上角（Syzygy 自动切换）扩散出一个填着目标底色的圆，
    /// 0.42 秒时换外观，再淡出。系统关了动画效果时直接换。
    /// </summary>
    private void SwitchTheme(string mode, bool animated, bool fromButton)
    {
        _themeState.Save(mode);
        var root = (FrameworkElement)Content;
        bool animate = animated && new Windows.UI.ViewManagement.UISettings().AnimationsEnabled
            && root.ActualWidth > 0 && root.ActualHeight > 0;
        if (!animate)
        {
            ThemeRoot.RequestedTheme = ToElementTheme(mode);
            return;
        }

        int gen = ++_rippleGeneration;
        double w = root.ActualWidth, h = root.ActualHeight;
        Windows.Foundation.Point origin = new(w * 0.86, h * 0.14);
        if (fromButton && ThemeButton.ActualWidth > 0)
        {
            Windows.Foundation.Point p = ThemeButton.TransformToVisual(root).TransformPoint(new Windows.Foundation.Point(0, 0));
            origin = new(p.X + ThemeButton.ActualWidth / 2, p.Y + ThemeButton.ActualHeight / 2);
        }
        double maxR = Math.Sqrt(Math.Pow(Math.Max(origin.X, w - origin.X), 2) + Math.Pow(Math.Max(origin.Y, h - origin.Y), 2)) + 24;
        bool toDark = mode == SettingsThemeState.Dark;
        var fill = toDark ? Windows.UI.Color.FromArgb(255, 28, 26, 38) : Windows.UI.Color.FromArgb(255, 245, 242, 252);
        var ring = toDark ? Windows.UI.Color.FromArgb(166, 158, 122, 250) : Windows.UI.Color.FromArgb(166, 250, 189, 61);
        var circle = new Microsoft.UI.Xaml.Shapes.Ellipse
        {
            Width = maxR * 2,
            Height = maxR * 2,
            Fill = new SolidColorBrush(fill),
            Stroke = new SolidColorBrush(ring),
            StrokeThickness = 2.5,
            Opacity = 0.94,
            RenderTransformOrigin = new Windows.Foundation.Point(0.5, 0.5),
            RenderTransform = new ScaleTransform { ScaleX = 0.01, ScaleY = 0.01 },
        };
        Canvas.SetLeft(circle, origin.X - maxR);
        Canvas.SetTop(circle, origin.Y - maxR);
        RippleLayer.Children.Clear();
        RippleLayer.Children.Add(circle);
        RippleLayer.Visibility = Visibility.Visible;

        // 扩散：0.48 秒，曲线同 Mac 的 timingCurve(0.22, 0.90, 0.34, 1.0)
        var grow = new Storyboard();
        foreach (string axis in new[] { "ScaleX", "ScaleY" })
        {
            var frames = new DoubleAnimationUsingKeyFrames();
            frames.KeyFrames.Add(new SplineDoubleKeyFrame
            {
                KeyTime = TimeSpan.FromMilliseconds(480),
                Value = 1.0,
                KeySpline = new KeySpline { ControlPoint1 = new(0.22, 0.90), ControlPoint2 = new(0.34, 1.0) },
            });
            Storyboard.SetTarget(frames, circle.RenderTransform);
            Storyboard.SetTargetProperty(frames, axis);
            grow.Children.Add(frames);
        }
        grow.Begin();

        DispatcherQueue.TryEnqueue(async () =>
        {
            await Task.Delay(420);
            if (gen != _rippleGeneration) return;
            ThemeRoot.RequestedTheme = ToElementTheme(mode);
            var fade = new Storyboard();
            var anim = new DoubleAnimation
            {
                To = 0,
                Duration = TimeSpan.FromMilliseconds(360),
                EasingFunction = new CubicEase { EasingMode = EasingMode.EaseOut },
            };
            Storyboard.SetTarget(anim, circle);
            Storyboard.SetTargetProperty(anim, "Opacity");
            fade.Children.Add(anim);
            fade.Begin();
            await Task.Delay(380);
            if (gen != _rippleGeneration) return;
            RippleLayer.Children.Clear();
            RippleLayer.Visibility = Visibility.Collapsed;
        });
    }

    private static ElementTheme ToElementTheme(string? mode) => mode switch
    {
        SettingsThemeState.Light => ElementTheme.Light,
        SettingsThemeState.Dark => ElementTheme.Dark,
        _ => ElementTheme.Default,
    };

    /// <summary>跟 Mac 一样：深色时显示太阳（点了变浅色），浅色时显示月亮；标题栏按钮颜色跟着换。</summary>
    private void UpdateThemeChrome()
    {
        ThemeBrushes.Current = ThemeRoot.ActualTheme;
        bool dark = ThemeRoot.ActualTheme == ElementTheme.Dark;
        ThemeGlyph.Glyph = dark ? "\uE706" : "\uE708";
        ThemeGlyph.Foreground = new SolidColorBrush(dark
            ? Windows.UI.Color.FromArgb(255, 250, 184, 46)
            : Windows.UI.Color.FromArgb(255, 115, 89, 230));
        string tip = dark ? "切换到浅色外观" : "切换到深色外观";
        ToolTipService.SetToolTip(ThemeButton, tip);
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(ThemeButton, tip);
        try
        {
            AppWindowTitleBar bar = AppWindow.GetFromWindowId(Win32Interop.GetWindowIdFromWindow(WindowHandle)).TitleBar;
            Windows.UI.Color fg = dark ? Colors.White : Colors.Black;
            bar.ButtonForegroundColor = fg;
            bar.ButtonHoverForegroundColor = fg;
            bar.ButtonPressedForegroundColor = fg;
            bar.ButtonInactiveForegroundColor = dark ? Windows.UI.Color.FromArgb(255, 150, 150, 150) : Windows.UI.Color.FromArgb(255, 120, 120, 120);
            bar.ButtonBackgroundColor = Colors.Transparent;
            bar.ButtonInactiveBackgroundColor = Colors.Transparent;
            bar.ButtonHoverBackgroundColor = dark ? Windows.UI.Color.FromArgb(24, 255, 255, 255) : Windows.UI.Color.FromArgb(20, 0, 0, 0);
            bar.ButtonPressedBackgroundColor = dark ? Windows.UI.Color.FromArgb(40, 255, 255, 255) : Windows.UI.Color.FromArgb(36, 0, 0, 0);
        }
        catch (Exception ex)
        {
            Trace.TraceWarning("更新标题栏按钮颜色失败：" + ex.Message);
        }
    }

    private async Task ShowGuideAsync(int? startStep = null)
    {
        if (_guideOpen) return;

        _guideOpen = true;
        try
        {
            // 启动时（安装后 --page guide、升级后自动弹出）窗口刚激活，界面还没加载，XamlRoot 为空：等加载完再开
            XamlRoot root = await LoadedXamlRootAsync();
            // 推理模式那一步借用“模型”页的视图模型：先读一遍模型和组合，不等读完就打开对话框
            var models = ViewModel.PageFor("models") as ModelsViewModel;
            if (models != null) _ = models.ActivateAsync(CancellationToken.None);
            var guide = new SetupGuideDialog(root, models, startStep);
            _guideState.MarkShown();
            await guide.ShowAsync();
            if (guide.OpenModels) SelectPage("models");
        }
        catch (Exception ex)
        {
            ErrorLog.Write(nameof(SetupGuideDialog), ex);
            ViewModel.Show(FeedbackSeverity.Error, "无法打开使用引导", ErrorLog.FirstLine(ex.Message));
        }
        finally
        {
            _guideOpen = false;
        }
    }

    private Task<XamlRoot> LoadedXamlRootAsync()
    {
        if (NavView.XamlRoot is { } ready) return Task.FromResult(ready);
        if (NavView.IsLoaded && Content?.XamlRoot is { } content) return Task.FromResult(content);
        var tcs = new TaskCompletionSource<XamlRoot>();
        void OnLoaded(object sender, RoutedEventArgs e)
        {
            NavView.Loaded -= OnLoaded;
            tcs.TrySetResult(NavView.XamlRoot);
        }
        NavView.Loaded += OnLoaded;
        return tcs.Task;
    }

    private void OnNavSelectionChanged(NavigationView sender, NavigationViewSelectionChangedEventArgs args)
    {
        if (args.SelectedItem is not NavigationViewItem item) return;
        _ = ViewModel.SelectSectionAsync(item.Tag?.ToString());
    }

    private void OnViewModelPropertyChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName != nameof(ShellViewModel.CurrentPage) || ViewModel.CurrentPage is not { } page) return;

        Type? pageType = page switch
        {
            AppearanceViewModel => typeof(AppearancePage),
            DynamicSettingsViewModel => typeof(DynamicSettingsPage),
            ModelsViewModel => typeof(ModelsPage),
            DictsViewModel => typeof(DictsPage),
            CandidateMappingViewModel => typeof(CandidateMappingPage),
            FormulaWorkshopViewModel => typeof(FormulaWorkshopPage),
            MigrationViewModel => typeof(MigrationPage),
            StatusViewModel => typeof(StatusPage),
            _ => null,
        };
        // 输入功能、快捷键、AI 与排序是同一个页面类型。Frame 自带的切换动画在同类型页面之间
        // 只淡入，在不同类型之间从下往上滑入，指定 EntranceNavigationTransitionInfo 也一样。
        // 所以关掉 Frame 的动画，每次切页都对新页面播同一个进场动画。
        if (pageType == null) return;
        if (ContentFrame.Navigate(pageType, page, new SuppressNavigationTransitionInfo()) &&
            ContentFrame.Content is UIElement content)
        {
            PlayEntrance(content);
        }
    }

    /// <summary>进场动画：从下方 140 px 滑入并淡入，曲线与系统的页面进场动画相近。</summary>
    private static void PlayEntrance(UIElement element)
    {
        ElementCompositionPreview.SetIsTranslationEnabled(element, true);
        Visual visual = ElementCompositionPreview.GetElementVisual(element);
        Compositor compositor = visual.Compositor;
        CubicBezierEasingFunction decelerate =
            compositor.CreateCubicBezierEasingFunction(new Vector2(0.1f, 0.9f), new Vector2(0.2f, 1.0f));

        Vector3KeyFrameAnimation slide = compositor.CreateVector3KeyFrameAnimation();
        slide.InsertKeyFrame(0f, new Vector3(0, 140, 0));
        slide.InsertKeyFrame(1f, Vector3.Zero, decelerate);
        slide.Duration = TimeSpan.FromMilliseconds(300);

        ScalarKeyFrameAnimation fade = compositor.CreateScalarKeyFrameAnimation();
        fade.InsertKeyFrame(0f, 0f);
        fade.InsertKeyFrame(1f, 1f, decelerate);
        fade.Duration = TimeSpan.FromMilliseconds(200);

        visual.StartAnimation("Translation", slide);
        visual.StartAnimation("Opacity", fade);
    }
}
