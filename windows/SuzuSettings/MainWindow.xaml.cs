using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Pages;
using SuzuSettings.Services;
using Windows.Graphics;
using WinRT.Interop;

namespace SuzuSettings;

public sealed partial class MainWindow : Window, IPageHost
{
    public SettingsService Service { get; }
    public IntPtr WindowHandle { get; private set; }
    public ServerStatusInfo? CurrentStatus { get; private set; }

    private string _currentTag = "appearance";
    private bool _initialized;

    public MainWindow()
    {
        InitializeComponent();
        Service = new SettingsService(Program.CustomControlPipe);

        SystemBackdrop = new MicaBackdrop();
        ExtendsContentIntoTitleBar = true;
        SetTitleBar(AppTitleBar);

        ConfigureWindowSize();
        Activated += OnFirstActivated;
    }

    private void ConfigureWindowSize()
    {
        try
        {
            WindowHandle = WindowNative.GetWindowHandle(this);
            WindowId windowId = Win32Interop.GetWindowIdFromWindow(WindowHandle);
            AppWindow appWindow = AppWindow.GetFromWindowId(windowId);
            appWindow.Resize(new SizeInt32(980, 700));
        }
        catch { }
    }

    private async void OnFirstActivated(object sender, WindowActivatedEventArgs args)
    {
        if (_initialized) return;
        _initialized = true;
        await RefreshStatusAsync();
        NavView.SelectedItem = NavAppearance;
    }

    public void SetBusy(bool busy)
    {
        BusyRing.IsActive = busy;
        BusyRing.Visibility = busy ? Visibility.Visible : Visibility.Collapsed;
        RefreshBtn.IsEnabled = !busy;
    }

    public void ShowFeedback(InfoBarSeverity severity, string title, string message)
    {
        FeedbackBar.Severity = severity;
        FeedbackBar.Title = title;
        FeedbackBar.Message = message;
        FeedbackBar.IsOpen = true;
    }

    public async Task RefreshStatusAsync()
    {
        SetBusy(true);
        try
        {
            var (status, info) = await Service.GetStatusAsync();
            if (status != ControlStatus.Ok || info == null)
            {
                CurrentStatus = null;
                ConnectionBadgeText.Text = "服务未连接";
                ShowFeedback(
                    InfoBarSeverity.Warning,
                    "无法连接到 SuzuServer",
                    $"控制通道返回 {status}。请确认 SuzuServer 正在运行后点击右上角“刷新”。");
                return;
            }
            CurrentStatus = info;
            ConnectionBadgeText.Text = info.Role == "writer" ? "服务在线" : "只读会话";
        }
        finally { SetBusy(false); }
    }

    private void OnNavSelectionChanged(NavigationView sender, NavigationViewSelectionChangedEventArgs args)
    {
        if (args.SelectedItem is not NavigationViewItem item) return;
        _currentTag = item.Tag?.ToString() ?? "appearance";
        NavigateToSection(_currentTag);
    }

    private void NavigateToSection(string tag)
    {
        (PageTitleText.Text, PageSubtitleText.Text) = tag switch
        {
            "appearance" => ("外观", "调整候选栏的排版方向、字号与显示密度，上方卡片实时预览效果。"),
            "features" => ("输入功能", "开关输入时的辅助体验。保存后自动重新部署生效。"),
            "ai" => ("AI 与排序", "调整本地 AI 重排与个人习惯权重。保存后重新部署生效。"),
            "models" => ("模型管理", "管理本地量化排序模型与词表，安装前自动校验 SHA-256。"),
            "migration" => ("从小狼毫迁移", "只读复制 *.userdb.txt 用户词频快照并由 Rime 自动合并，不导入外部配置，绝不改动原目录。"),
            "status" => ("状态与诊断", "查看 SuzuServer 运行状态、数据目录与手动维护操作。"),
            _ => ("设置", ""),
        };

        switch (tag)
        {
            case "appearance":
                ContentFrame.Navigate(typeof(AppearancePage), this);
                break;
            case "features":
                ContentFrame.Navigate(typeof(DynamicSettingsPage), new DynamicSettingsNavArg(this, SafeOnly: true));
                break;
            case "ai":
                ContentFrame.Navigate(typeof(DynamicSettingsPage), new DynamicSettingsNavArg(this, SafeOnly: false));
                break;
            case "models":
                ContentFrame.Navigate(typeof(ModelsPage), this);
                break;
            case "migration":
                ContentFrame.Navigate(typeof(MigrationPage), this);
                break;
            case "status":
                ContentFrame.Navigate(typeof(StatusPage), this);
                break;
        }
    }

    private async void OnRefreshClicked(object sender, RoutedEventArgs e)
    {
        await RefreshStatusAsync();
        NavigateToSection(_currentTag);
    }
}
