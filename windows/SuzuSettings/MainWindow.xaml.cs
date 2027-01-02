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

    /// <summary>从绘境返回时去哪一页：进绘境之前的那页，一打开就是绘境时去画廊（同 Mac）。</summary>
    private string _lastPage = "gallery";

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
        // 启动就进绘境时不先露一下导航栏
        if (Program.StartPage == "appearance") NavView.Visibility = Visibility.Collapsed;
        Closed += (_, _) =>
        {
            ViewModel.PropertyChanged -= OnViewModelPropertyChanged;
            _closed = true;
            _toastTimer?.Stop();
            // 关窗口不会触发 OnNavigatedFrom。换成空白页，让当前页停掉定时器和后台出图，
            // 否则晚到的回调会去改已销毁的控件，进程随之崩溃。
            Leave(ContentFrame);
            _aperture?.Finish(runChange: false);
            Leave(StudioFrame);
        };
        Activated += OnFirstActivated;
        Activated += (_, e) =>
        {
            if (e.WindowActivationState != WindowActivationState.Deactivated && ContentFrame.Content is Pages.GalleryPage { ViewModel: { } gallery })
                _ = gallery.ReloadIfChangedAsync();
        };
    }

    private void OnShellPointerPressed(object sender, PointerRoutedEventArgs e) =>
        EditorFocus.LeaveOnBlank(e, Content, StudioFrame.Content is AppearancePage studio ? studio.Rest : PageScroller);

    public ShellViewModel ViewModel { get; }

    /// <summary>“模型与推理”页头上的开关用。</summary>
    public ModelsViewModel? Models => ViewModel.PageFor("models") as ModelsViewModel;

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
            if (appWindow.Presenter is OverlappedPresenter presenter)
            {
                presenter.PreferredMinimumWidth = (int)Math.Round(720 * scale);
                presenter.PreferredMinimumHeight = (int)Math.Round(520 * scale);
            }

            int width = (int)Math.Round(1320 * scale);
            int height = (int)Math.Round(850 * scale);   // 与 Mac 的 1180 × 760 同比例

            DisplayArea? displayArea = DisplayArea.GetFromWindowId(windowId, DisplayAreaFallback.Primary);
            if (displayArea != null)
            {
                RectInt32 wa = displayArea.WorkArea;
                double fit = Math.Min(1, Math.Min(wa.Width * 0.9 / width, wa.Height * 0.9 / height));   // 放不下时按比例缩
                width = (int)(width * fit);
                height = (int)(height * fit);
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
            if (!SelectPage(Program.StartPage)) NavGallery.IsChecked = true;   // 平时先进画廊，同 Mac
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
            // 升级后第一次打开：介绍一次新功能（全新安装由安装程序以 --page guide 打开整个引导，走完就算看过）
            if (Program.StartPage != "guide" && _guideState.NeedsShow()) _ = ShowSpotlightAsync();
        }
        catch (Exception ex)
        {
            ErrorLog.Write(nameof(MainWindow), ex);
            ViewModel.Show(FeedbackSeverity.Error, "操作未能完成", ErrorLog.FirstLine(ex.Message));
            if (StudioHost.Visibility == Visibility.Collapsed) NavView.Visibility = Visibility.Visible;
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

    private DispatcherQueueTimer? _overlayTimer;

    private void DismissStartupOverlay()
    {
        if (_startupDismissed) return;
        _startupDismissed = true;
        StartupOverlay.Opacity = 0;
        // 存进字段：只放局部变量会被回收，Tick 不来，动画就一直在透明的遮罩里转
        DispatcherQueueTimer timer = _overlayTimer = DispatcherQueue.CreateTimer();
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
        SelectPageNow("about");
        (ViewModel.PageFor("about") as AboutViewModel)?.ShowUpdatePreview();
    }

    /// <summary>从侧栏更新胶囊或 --show-update 入口切到“关于”并直接弹出更新说明。</summary>
    public void ShowUpdateFromEntry()
    {
        SelectPageNow("about");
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
            if (!NavRows.Any(r => r.IsChecked == true)) NavGallery.IsChecked = true;
            _ = ShowGuideAsync();
            return true;
        }
        if (NavRows.FirstOrDefault(r => r.Tag?.ToString() == tag) is not { } row) return false;
        row.IsChecked = true;
        return true;
    }

    private void SelectPageNow(string tag)
    {
        _plain = true;
        SelectPage(tag);
        _plain = false;
    }

    private NavRow[] NavRows => new[]
    {
        NavAppearance, NavGallery, NavFeatures, NavShortcuts, NavMapping, NavWorkshop, NavDicts, NavAi, NavModels, NavMigration, NavStatus, NavAbout,
    };

    private void OnManageModelsClick(object sender, RoutedEventArgs e) => SelectPage("models");

    private void OnOpenStudioClick(object sender, RoutedEventArgs e) => SelectPage("appearance");

    private void OnGallerySourceClick(object sender, RoutedEventArgs e) => (ContentFrame.Content as GalleryPage)?.ChooseSource();

    private void OnGuideClick(object sender, RoutedEventArgs e) => _ = ShowGuideAsync();

    private void OnUpdateBannerClick(object sender, RoutedEventArgs e) => ShowUpdateFromEntry();

    private FrameworkElement ThemeRoot => (FrameworkElement)Content;

    private void InitTheme()
    {
        ThemeRoot.RequestedTheme = ToElementTheme(_themeState.Load() ?? SettingsThemeState.Dark);
        ThemeRoot.ActualThemeChanged += (_, _) => UpdateThemeChrome();
        UpdateThemeChrome();
    }

    private void OnThemeToggleClick(object sender, RoutedEventArgs e)
    {
        string next = SettingsThemeState.Toggle(ThemeRoot.ActualTheme == ElementTheme.Dark);
        SwitchTheme(next);
    }

    private DotWipe? _wipe;

    /// <summary>
    /// 换外观。动画为半色调擦除（见 <see cref="DotWipe"/>）：点阵从左到右长大盖住窗口，换外观后再从左到右消失。
    /// 系统关了动画效果、或窗口还没排版时直接换。
    /// </summary>
    private void SwitchTheme(string mode)
    {
        _themeState.Save(mode);
        _wipe?.Cancel();
        _wipe = null;
        var root = (FrameworkElement)Content;
        bool animate = new Windows.UI.ViewManagement.UISettings().AnimationsEnabled
            && root.ActualWidth > 0 && root.ActualHeight > 0;
        if (!animate)
        {
            ApplyTheme(mode);
            return;
        }
        // 盖住窗口用的是目标外观的底色
        var fill = mode == SettingsThemeState.Dark
            ? Windows.UI.Color.FromArgb(255, 28, 26, 38)
            : Windows.UI.Color.FromArgb(255, 246, 244, 239);
        double scale = root.XamlRoot?.RasterizationScale ?? 1.0;
        _wipe = DotWipe.Start(WipeLayer, root.ActualWidth, root.ActualHeight, scale, fill,
            () => ApplyTheme(mode));
    }

    /// <summary>先记下新外观再切换：各页收到通知就会重建内容，那时要读到新的。</summary>
    private void ApplyTheme(string mode)
    {
        ElementTheme theme = ToElementTheme(mode);
        if (theme != ElementTheme.Default) ThemeBrushes.Current = theme;
        ThemeRoot.RequestedTheme = theme;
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

    private async Task ShowSpotlightAsync()
    {
        if (_guideOpen) return;
        _guideOpen = true;
        try
        {
            XamlRoot root = await LoadedXamlRootAsync();
            var dialog = new FeatureSpotlightDialog(root, FeatureSpotlight.Current);
            _guideState.MarkShown();
            if (await AppDialog.ShowAsync(dialog, queue: true) != ContentDialogResult.Primary) return;
            SelectPage(FeatureSpotlight.Current.Page);
            if (ViewModel.PageFor(FeatureSpotlight.Current.Page) is not ModelsViewModel models) return;
            await models.ActivateAsync(CancellationToken.None);
            models.ShowHenosis();
        }
        catch (Exception ex)
        {
            ErrorLog.Write(nameof(FeatureSpotlightDialog), ex);
        }
        finally
        {
            _guideOpen = false;
        }
    }

    private async Task ShowGuideAsync()
    {
        if (_guideOpen) return;

        _guideOpen = true;
        try
        {
            // 启动时（安装后 --page guide）窗口刚激活，界面还没加载，XamlRoot 为空：等加载完再开
            XamlRoot root = await LoadedXamlRootAsync();
            // 推理模式、输入方案借用“模型与推理”页和“输入功能”页的视图模型：先读一遍，不等读完就打开对话框
            var models = ViewModel.PageFor("models") as ModelsViewModel;
            if (models != null) _ = models.ActivateAsync(CancellationToken.None);
            var input = ViewModel.PageFor("features") as DynamicSettingsViewModel;
            if (input != null) _ = input.ActivateAsync(CancellationToken.None);
            var guide = new SetupGuideDialog(root, models, input);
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
        // 用窗口的根，不用导航栏：绘境里导航栏是收起的
        if (ThemeRoot.XamlRoot is { } ready) return Task.FromResult(ready);
        var tcs = new TaskCompletionSource<XamlRoot>();
        void OnLoaded(object sender, RoutedEventArgs e)
        {
            ThemeRoot.Loaded -= OnLoaded;
            tcs.TrySetResult(ThemeRoot.XamlRoot);
        }
        ThemeRoot.Loaded += OnLoaded;
        return tcs.Task;
    }

    private void OnNavChecked(object sender, RoutedEventArgs e)
    {
        if (sender is not NavRow item) return;
        // 过场途中又换了一页：马上收起，还没换的那一页不再打开
        _aperture?.Finish(runChange: false);
        _aperture = null;
        bool studio = item == NavAppearance;
        bool crossing = studio != (ViewModel.CurrentPage is AppearanceViewModel);
        if (!crossing || _plain || ViewModel.CurrentPage is null || !new Windows.UI.ViewManagement.UISettings().AnimationsEnabled)
        {
            OpenSection(item);
            return;
        }
        _wipe?.Cancel();
        _wipe = null;
        _aperture = ApertureWipe.Start(ApertureLayer, ThemeRoot.ActualTheme == ElementTheme.Dark, back: !studio, () => OpenSection(item, entrance: false));
    }

    private ApertureWipe? _aperture;
    private bool _plain;             // 换页后马上要用新页面，不放过场
    private bool _entrance = true;   // 新页面要不要播进场动画

    private void OpenSection(NavRow item, bool entrance = true)
    {
        PageGlyph.Glyph = item.Glyph;
        // 切页后整窗点不动时，最后几行能看出切到哪页、当时有没有对话框开着
        DiagnosticsLog.Write("nav", $"{item.Tag}｜{Services.PopupGuard.Describe(this)}");
        Services.ClickWatch.Page = item.Tag?.ToString() ?? "";
        if (item != NavAppearance) _lastPage = item.Tag?.ToString() ?? _lastPage;
        _entrance = entrance;
        _ = ViewModel.SelectSectionAsync(item.Tag?.ToString());
        _entrance = true;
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
        bool studio = pageType == typeof(AppearancePage);
        (Frame to, Frame from) = studio ? (StudioFrame, ContentFrame) : (ContentFrame, StudioFrame);
        Leave(from);
        ShowStudio(studio);
        if (!studio) PageScroller.ChangeView(null, 0, null, disableAnimation: true);
        if (to.Navigate(pageType, page, new SuppressNavigationTransitionInfo()) && to.Content is UIElement content)
        {
            if (content is AppearancePage opened) opened.ExitRequested += () => SelectPage(_lastPage);
            DismissStartupOverlay();
            if (_entrance) PlayEntrance(content, studio ? 0 : 140);
        }
    }

    /// <summary>换成空白页，让原来那页走 OnNavigatedFrom，停掉监听、定时器和出图。</summary>
    private static void Leave(Frame frame)
    {
        if (frame.Content is not null && frame.Content.GetType() != typeof(Page)) frame.Navigate(typeof(Page), null, new SuppressNavigationTransitionInfo());
    }

    /// <summary>
    /// 绘境占满窗口，导航栏、页头和标题文字都收起。标题栏本身留在原处：拖窗口的范围由它定，
    /// 绘境顶栏的按钮另外登记成可点的区域（见 <see cref="StudioTopBar"/>）。
    /// </summary>
    private void ShowStudio(bool on)
    {
        StudioHost.Visibility = on ? Visibility.Visible : Visibility.Collapsed;
        NavView.Visibility = TitleText.Visibility = TitleBadge.Visibility = on ? Visibility.Collapsed : Visibility.Visible;
    }

    /// <summary>进场动画：从下方 rise 像素处滑入并淡入，曲线与系统的页面进场动画相近。</summary>
    private static void PlayEntrance(UIElement element, float rise)
    {
        ElementCompositionPreview.SetIsTranslationEnabled(element, true);
        Visual visual = ElementCompositionPreview.GetElementVisual(element);
        Compositor compositor = visual.Compositor;
        CubicBezierEasingFunction decelerate =
            compositor.CreateCubicBezierEasingFunction(new Vector2(0.1f, 0.9f), new Vector2(0.2f, 1.0f));

        Vector3KeyFrameAnimation slide = compositor.CreateVector3KeyFrameAnimation();
        slide.InsertKeyFrame(0f, new Vector3(0, rise, 0));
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
