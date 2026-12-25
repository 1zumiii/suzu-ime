using System.ComponentModel;
using System.Diagnostics;
using System.Numerics;
using Microsoft.UI.Composition;
using Microsoft.UI.Xaml.Hosting;
using Microsoft.UI.Xaml.Input;
using System.Runtime.InteropServices;
using Microsoft.UI.Dispatching;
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
    private bool _startupDismissed;
    private bool _guideOpen;
    private readonly SetupGuideState _guideState = new();
    private readonly SettingsThemeState _themeState = new();
    private readonly SyzygyThemeState _syzygyThemeState = new();

    public MainWindow(ShellViewModel viewModel)
    {
        ViewModel = viewModel;
        InitializeComponent();
        Bindings.Update();

        // WinUI 默认点击说明文字或空白不会移走 TextBox 的焦点。
        Content.AddHandler(UIElement.PointerPressedEvent,
            new PointerEventHandler(OnShellPointerPressed), true);

        SystemBackdrop = new MicaBackdrop();
        ExtendsContentIntoTitleBar = true;
        SetTitleBar(AppTitleBar);

        ViewModel.PropertyChanged += OnViewModelPropertyChanged;
        ConfigureWindowSize();
        InitTheme();
        StartStartupAnimation();
        SyzygyTheme.Changed += OnSyzygyChanged;
        SyzygyTheme.ModeReported += OnSyzygyModeReported;
        OnSyzygyChanged();
        Closed += (_, _) =>
        {
            SyzygyTheme.Changed -= OnSyzygyChanged;
            SyzygyTheme.ModeReported -= OnSyzygyModeReported;
            ViewModel.PropertyChanged -= OnViewModelPropertyChanged;
            _closed = true;
            _toastTimer?.Stop();
            // 关窗口不会触发 OnNavigatedFrom。换成空白页，让当前页停掉定时器和后台出图，
            // 否则晚到的回调会去改已销毁的控件，进程随之崩溃。
            ContentFrame.Navigate(typeof(Page), null, new SuppressNavigationTransitionInfo());
        };
        Activated += OnFirstActivated;
        Activated += (_, e) =>
        {
            if (e.WindowActivationState != WindowActivationState.Deactivated && ContentFrame.Content is Pages.GalleryPage { ViewModel: { } gallery })
                _ = gallery.ReloadIfChangedAsync();
        };
    }

    private void OnShellPointerPressed(object sender, PointerRoutedEventArgs e)
    {
        if (!e.GetCurrentPoint(null).Properties.IsLeftButtonPressed ||
            FocusManager.GetFocusedElement(Content.XamlRoot) is not
                (TextBox or NumberBox or PasswordBox or RichEditBox)) return;

        // NumberBox 的编辑区、步进按钮和文本选择手柄都属于编辑器。
        // 其他交互控件自己处理焦点，避免先转向页面再跳回控件。
        for (var node = e.OriginalSource as DependencyObject; node != null;
             node = VisualTreeHelper.GetParent(node))
        {
            if (node is TextBox or NumberBox or PasswordBox or RichEditBox ||
                node is Control { IsTabStop: true } and not ScrollViewer and not Page and not Frame)
                return;
            if (node == PageScroller || node == Content) break;
        }
        PageScroller.Focus(FocusState.Pointer);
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

            int width = (int)Math.Round(1320 * scale);
            int height = (int)Math.Round(946 * scale);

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
            if (Program.ShowUpdate)
            {
                ShowUpdateFromEntry();
                return;
            }
            // 升级后第一次打开：这一版引导还没弹过，直接打开推理模式那一步（全新安装由安装程序以 --page guide 打开整个引导）
            if (Program.StartPage != "guide" && _guideState.NeedsShow()) _ = ShowGuideAsync(SetupGuideViewModel.ModelStep);
        }
        catch (Exception ex)
        {
            ErrorLog.Write(nameof(MainWindow), ex);
            ViewModel.Show(FeedbackSeverity.Error, "操作未能完成", ErrorLog.FirstLine(ex.Message));
            DismissStartupOverlay();
        }
    }

    /// <summary>首屏加载动画：双轨道反向旋转 + 中心菱形呼吸。</summary>
    private void StartStartupAnimation()
    {
        try
        {
            void Spin(UIElement el, float size, float toDeg, double seconds)
            {
                Visual v = ElementCompositionPreview.GetElementVisual(el);
                v.CenterPoint = new Vector3(size / 2f, size / 2f, 0);
                ScalarKeyFrameAnimation anim = v.Compositor.CreateScalarKeyFrameAnimation();
                anim.InsertKeyFrame(0f, 0f);
                anim.InsertKeyFrame(1f, toDeg, v.Compositor.CreateLinearEasingFunction());
                anim.Duration = TimeSpan.FromSeconds(seconds);
                anim.IterationBehavior = AnimationIterationBehavior.Forever;
                v.StartAnimation("RotationAngleInDegrees", anim);
            }
            Spin(StartupOuterOrbit, 64f, 360f, 2.6);
            Spin(StartupInnerOrbit, 44f, -360f, 1.9);

            Visual dv = ElementCompositionPreview.GetElementVisual(StartupDiamond);
            ScalarKeyFrameAnimation pulse = dv.Compositor.CreateScalarKeyFrameAnimation();
            pulse.InsertKeyFrame(0f, 0.45f);
            pulse.InsertKeyFrame(0.5f, 1f);
            pulse.InsertKeyFrame(1f, 0.45f);
            pulse.Duration = TimeSpan.FromSeconds(1.4);
            pulse.IterationBehavior = AnimationIterationBehavior.Forever;
            dv.StartAnimation("Opacity", pulse);
        }
        catch { }
    }

    private void DismissStartupOverlay()
    {
        if (_startupDismissed) return;
        _startupDismissed = true;
        StartupOverlay.Opacity = 0;
        var timer = DispatcherQueue.CreateTimer();
        timer.Interval = TimeSpan.FromMilliseconds(260);
        timer.IsRepeating = false;
        timer.Tick += (_, _) =>
        {
            StartupOverlay.Visibility = Visibility.Collapsed;
            try
            {
                ElementCompositionPreview.GetElementVisual(StartupOuterOrbit).StopAnimation("RotationAngleInDegrees");
                ElementCompositionPreview.GetElementVisual(StartupInnerOrbit).StopAnimation("RotationAngleInDegrees");
                ElementCompositionPreview.GetElementVisual(StartupDiamond).StopAnimation("Opacity");
            }
            catch { }
        };
        timer.Start();
    }

    /// <summary>--preview-update：切到“关于”，用内置说明打开更新弹窗。</summary>
    public void ShowUpdatePreview()
    {
        SelectPage("about");
        (ViewModel.PageFor("about") as AboutViewModel)?.ShowUpdatePreview();
    }

    /// <summary>从侧栏更新胶囊或 --show-update 入口切到“关于”并直接弹出更新说明。</summary>
    public void ShowUpdateFromEntry()
    {
        SelectPage("about");
        if (ViewModel.PageFor("about") is AboutViewModel about)
        {
            about.BindUpdateState();
            about.ShowUpdateCommand.Execute(null);
        }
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
        // 打开窗口时那次同步直接换（Mac 也不播），使用中切换模式时播动画
        SwitchTheme(mode, animated: !initial);
    }

    private void OnSyzygyChanged() =>
        Backdrop.Visibility = SyzygyTheme.Active ? Visibility.Visible : Visibility.Collapsed;

    private void OnGuideClick(object sender, RoutedEventArgs e) => _ = ShowGuideAsync();

    private void OnUpdateBannerClick(object sender, RoutedEventArgs e) => ShowUpdateFromEntry();

    private FrameworkElement ThemeRoot => (FrameworkElement)Content;

    private void InitTheme()
    {
        ThemeRoot.RequestedTheme = ToElementTheme(_themeState.Load());
        ThemeRoot.ActualThemeChanged += (_, _) => UpdateThemeChrome();
        NavView.PaneOpening += (_, _) =>
        {
            GuideButton.Visibility = Visibility.Visible;
            UpdateBannerButton.Visibility = ViewModel.HasUpdateBadge ? Visibility.Visible : Visibility.Collapsed;
        };
        NavView.PaneClosing += (_, _) =>
        {
            GuideButton.Visibility = Visibility.Collapsed;
            UpdateBannerButton.Visibility = Visibility.Collapsed;
        };
        UpdateThemeChrome();
    }

    private void OnThemeToggleClick(object sender, RoutedEventArgs e)
    {
        string next = SettingsThemeState.Toggle(ThemeRoot.ActualTheme == ElementTheme.Dark);
        SwitchTheme(next, animated: true);
    }

    private DotWipe? _wipe;

    /// <summary>
    /// 换外观。动画为半色调擦除（见 <see cref="DotWipe"/>）：点阵从左到右长大盖住窗口，换外观后再从左到右消失。
    /// 系统关了动画效果、或窗口还没排版时直接换。
    /// </summary>
    private void SwitchTheme(string mode, bool animated)
    {
        _themeState.Save(mode);
        _wipe?.Cancel();
        _wipe = null;
        var root = (FrameworkElement)Content;
        bool animate = animated && new Windows.UI.ViewManagement.UISettings().AnimationsEnabled
            && root.ActualWidth > 0 && root.ActualHeight > 0;
        if (!animate)
        {
            ThemeRoot.RequestedTheme = ToElementTheme(mode);
            return;
        }
        // 盖住窗口用的是目标外观的底色
        var fill = mode == SettingsThemeState.Dark
            ? Windows.UI.Color.FromArgb(255, 28, 26, 38)
            : Windows.UI.Color.FromArgb(255, 246, 244, 239);
        double scale = root.XamlRoot?.RasterizationScale ?? 1.0;
        _wipe = DotWipe.Start(WipeLayer, root.ActualWidth, root.ActualHeight, scale, fill,
            () => ThemeRoot.RequestedTheme = ToElementTheme(mode));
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
            : Windows.UI.Color.FromArgb(255, 79, 128, 207));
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
            // 推理模式、输入方案借用“模型”页和“输入功能”页的视图模型：先读一遍，不等读完就打开对话框
            var models = ViewModel.PageFor("models") as ModelsViewModel;
            if (models != null) _ = models.ActivateAsync(CancellationToken.None);
            var input = ViewModel.PageFor("features") as DynamicSettingsViewModel;
            if (input != null) _ = input.ActivateAsync(CancellationToken.None);
            var guide = new SetupGuideDialog(root, models, input, startStep);
            _guideState.MarkShown();
            await AppDialog.ShowAsync(guide, queue: true);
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
        // 切页后整窗点不动时，最后几行能看出切到哪页、当时有没有对话框开着
        Models.DiagnosticsLog.Write("nav", $"{item.Tag}｜{Services.PopupGuard.Describe(this)}");
        Services.ClickWatch.Page = item.Tag?.ToString() ?? "";
        _ = ViewModel.SelectSectionAsync(item.Tag?.ToString());
    }

    private DispatcherQueueTimer? _toastTimer;
    private bool _closed;

    /// <summary>
    /// 浮动通知：淡入并从下方滑上来，停留 2.5 秒起、每多 20 个字加 1 秒、最多 6 秒后淡出（同 Mac AppToast）。
    /// 新通知直接替换旧的并重新计时。
    /// </summary>
    private void ShowToast()
    {
        string text = ViewModel.ToastText;
        if (_closed || string.IsNullOrEmpty(text)) return;
        ToastLabel.Text = text;
        (string glyph, string brushKey)? icon = ViewModel.ToastSeverity switch
        {
            FeedbackSeverity.Success => ("\uE930", "SystemFillColorSuccessBrush"),
            FeedbackSeverity.Warning => ("\uE7BA", "SystemFillColorCautionBrush"),
            FeedbackSeverity.Error => ("\uE7BA", "SystemFillColorCriticalBrush"),
            _ => null,
        };
        if (icon is { } i)
        {
            ToastIcon.Glyph = i.glyph;
            ToastIcon.Foreground = (Microsoft.UI.Xaml.Media.Brush)Application.Current.Resources[i.brushKey];
            ToastIcon.Visibility = Visibility.Visible;
        }
        else
        {
            ToastIcon.Visibility = Visibility.Collapsed;
        }

        bool hasAction = ViewModel.ToastAction != null;
        ToastButton.Content = ViewModel.ToastActionText;
        ToastButton.Visibility = hasAction ? Visibility.Visible : Visibility.Collapsed;
        ToastHost.IsHitTestVisible = hasAction;

        bool wasHidden = ToastHost.Visibility != Visibility.Visible || ToastHost.Opacity == 0;
        ToastHost.Visibility = Visibility.Visible;
        if (wasHidden) ToastHost.Translation = new System.Numerics.Vector3(0, 16, 32);
        DispatcherQueue.TryEnqueue(() =>
        {
            ToastHost.Opacity = 1;
            ToastHost.Translation = new System.Numerics.Vector3(0, 0, 32);
        });

        _toastTimer ??= DispatcherQueue.CreateTimer();
        _toastTimer.Stop();
        _toastTimer.IsRepeating = false;
        _toastTimer.Interval = TimeSpan.FromSeconds(hasAction ? 6 : Math.Min(6, 2.5 + text.Length / 20.0));
        _toastTimer.Tick -= OnToastTimeout;
        _toastTimer.Tick += OnToastTimeout;
        _toastTimer.Start();
    }

    private async void ToastButton_Click(object sender, RoutedEventArgs e)
    {
        Func<Task>? action = ViewModel.ToastAction;
        _toastTimer?.Stop();
        HideToast();
        if (action == null) return;
        try
        {
            await action();
        }
        catch (Exception ex)
        {
            ViewModel.Show(FeedbackSeverity.Error, "操作未能完成", ErrorLog.FirstLine(ex.Message));
        }
    }

    private void OnToastTimeout(DispatcherQueueTimer sender, object args) => HideToast();

    private void HideToast()
    {
        ToastHost.IsHitTestVisible = false;
        ToastButton.Visibility = Visibility.Collapsed;   // 淡出后不留在 Tab 顺序里
        ToastHost.Opacity = 0;
        ToastHost.Translation = new System.Numerics.Vector3(0, 10, 32);
    }

    private void OnViewModelPropertyChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName == nameof(ShellViewModel.ToastSerial))
        {
            DispatcherQueue.TryEnqueue(ShowToast);
            return;
        }
        if (e.PropertyName != nameof(ShellViewModel.CurrentPage) || ViewModel.CurrentPage is not { } page) return;

        Type? pageType = page switch
        {
            AppearanceViewModel => typeof(AppearancePage),
            GalleryViewModel => typeof(GalleryPage),
            DynamicSettingsViewModel => typeof(DynamicSettingsPage),
            ModelsViewModel => typeof(ModelsPage),
            DictsViewModel => typeof(DictsPage),
            PersonalWordsViewModel => typeof(PersonalWordsPage),
            FormulaWorkshopViewModel => typeof(FormulaWorkshopPage),
            MigrationViewModel => typeof(MigrationPage),
            StatusViewModel => typeof(StatusPage),
            AboutViewModel => typeof(AboutPage),
            _ => null,
        };
        // 输入功能、快捷键、AI 与排序是同一个页面类型。Frame 自带的切换动画在同类型页面之间
        // 只淡入，在不同类型之间从下往上滑入，指定 EntranceNavigationTransitionInfo 也一样。
        // 所以关掉 Frame 的动画，每次切页都对新页面播同一个进场动画。
        if (pageType == null) return;
        bool selfScroll = pageType == typeof(AppearancePage);
        PageScroller.VerticalScrollMode = selfScroll ? ScrollMode.Disabled : ScrollMode.Enabled;
        PageScroller.VerticalScrollBarVisibility = selfScroll ? ScrollBarVisibility.Disabled : ScrollBarVisibility.Auto;
        ContentGrid.MaxWidth = selfScroll ? 1680 : 1000;   // 绘境左边是画布、右边是属性栏，用足宽度
        ContentGrid.Padding = selfScroll ? new Thickness(24, 12, 24, 14) : new Thickness(36, 20, 36, 40);
        ContentGrid.RowSpacing = selfScroll ? 8 : 12;
        PageTitleBlock.FontSize = selfScroll ? 22 : 26;
        PageHeaderGrid.Margin = selfScroll ? new Thickness(0, 0, 0, 0) : new Thickness(0, 0, 0, 4);
        if (!selfScroll) PageScroller.ChangeView(null, 0, null, disableAnimation: true);
        if (ContentFrame.Navigate(pageType, page, new SuppressNavigationTransitionInfo()) &&
            ContentFrame.Content is UIElement content)
        {
            DismissStartupOverlay();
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
