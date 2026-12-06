using System.Runtime.InteropServices;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.Windows.AppLifecycle;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using WinRT.Interop;

namespace SuzuSettings;

public partial class App : Application
{
    private Window? _window;

    public App()
    {
        InitializeComponent();
        // 未处理的 XAML 异常会让进程崩溃，崩溃前先把堆栈记下来。
        UnhandledException += (_, e) => Models.ErrorLog.Write("Unhandled", e.Exception);
    }

    protected override void OnLaunched(LaunchActivatedEventArgs args)
    {
        // 组合根：服务与视图模型都在这里手工装配，没有 DI 容器。
        var pickers = new WindowPickerService();
        ShellViewModel shell = CreateShell(pickers);

        var window = new MainWindow(shell);
        pickers.WindowHandle = WindowNative.GetWindowHandle(window);

        _window = window;
        _window.Activate();

        // 用户再次点托盘或开始菜单时，后启动的实例会把激活转到这里（见 Program）。
        AppInstance.GetCurrent().Activated += OnRedirectedActivation;
    }

    private void OnRedirectedActivation(object? sender, AppActivationArguments e)
    {
        // Activated 在后台线程触发，回到界面线程再动窗口。
        _window?.DispatcherQueue.TryEnqueue(BringToFront);
    }

    private void BringToFront()
    {
        if (_window == null) return;
        IntPtr hwnd = WindowNative.GetWindowHandle(_window);
        if (_window.AppWindow.Presenter is OverlappedPresenter { State: OverlappedPresenterState.Minimized } p)
        {
            p.Restore();
        }
        _window.Activate();
        SetForegroundWindow(hwnd);
    }

    [DllImport("user32.dll")]
    private static extern bool SetForegroundWindow(IntPtr hWnd);

    private static ShellViewModel CreateShell(IPickerService pickers)
    {
        ISettingsService service = new SettingsService(Program.CustomControlPipe);
        var shell = new ShellViewModel(service);
        var launcher = new ExplorerFolderLauncher();
        var downloader = new ModelDownloadService();

        shell.RegisterSections(new[]
        {
            new NavSection(
                "appearance",
                "外观",
                "调整候选栏的排版方向、字号与显示密度，上方卡片实时预览效果。",
                new AppearanceViewModel(service, shell, shell)),
            new NavSection(
                "features",
                "输入功能",
                "开关输入时的辅助体验。保存后自动重新部署生效。",
                new DynamicSettingsViewModel(service, shell, shell, shell, safeOnly: true)),
            new NavSection(
                "ai",
                "AI 与排序",
                "调整本地 AI 重排与个人习惯权重。保存后重新部署生效。",
                new DynamicSettingsViewModel(service, shell, shell, shell, safeOnly: false)),
            new NavSection(
                "models",
                "模型管理",
                "在线下载或本地导入 AI 排序模型与万象语法模型，安装前自动校验完整性。",
                new ModelsViewModel(service, shell, shell, pickers, shell, downloader)),
            new NavSection(
                "migration",
                "从小狼毫迁移",
                "只读复制 *.userdb.txt 用户词频快照并由 Rime 自动合并，不导入外部配置，绝不改动原目录。",
                new MigrationViewModel(service, shell, shell, pickers)),
            new NavSection(
                "status",
                "状态与诊断",
                "查看 SuzuServer 运行状态、数据目录与手动维护操作。",
                new StatusViewModel(service, shell, shell, shell, launcher)),
        });
        return shell;
    }
}
