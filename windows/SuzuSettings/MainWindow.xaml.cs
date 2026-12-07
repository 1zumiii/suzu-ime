using System.ComponentModel;
using System.Diagnostics;
using System.Runtime.InteropServices;
using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Animation;
using SuzuSettings.Models;
using SuzuSettings.Pages;
using SuzuSettings.ViewModels;
using Windows.Graphics;
using WinRT.Interop;

namespace SuzuSettings;

/// <summary>导航壳：只负责窗口外观、导航项与 Frame 的衔接，业务状态全部在 <see cref="ShellViewModel"/>。</summary>
public sealed partial class MainWindow : Window
{
    private bool _initialized;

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
        }
        catch (Exception ex)
        {
            ErrorLog.Write(nameof(MainWindow), ex);
            ViewModel.Show(FeedbackSeverity.Error, "操作未能完成", ErrorLog.FirstLine(ex.Message));
        }
    }

    /// <summary>选中 Tag 为 tag 的导航项；没有这一项返回 false。</summary>
    public bool SelectPage(string? tag)
    {
        if (string.IsNullOrEmpty(tag)) return false;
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
            MigrationViewModel => typeof(MigrationPage),
            StatusViewModel => typeof(StatusPage),
            _ => null,
        };
        // 所有页面用同一种进场动画。不指定时 Frame 会按情况换动画，
        // 切到同类型页面（输入功能 / AI 与排序）时看起来就不一致。
        if (pageType != null) ContentFrame.Navigate(pageType, page, new EntranceNavigationTransitionInfo());
    }
}
