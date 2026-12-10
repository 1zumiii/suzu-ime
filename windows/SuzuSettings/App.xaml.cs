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
        string? page = e.Data is Windows.ApplicationModel.Activation.ILaunchActivatedEventArgs launch
            ? Program.PageArg(launch.Arguments.Split(' ', StringSplitOptions.RemoveEmptyEntries))
            : null;
        _window?.DispatcherQueue.TryEnqueue(() =>
        {
            BringToFront();
            if (page != null) (_window as MainWindow)?.SelectPage(page);
        });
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

    // input-core 设置表（settings.cpp）里快捷键字段的分组名
    private const string ShortcutsGroup = "快捷键";

    private static ShellViewModel CreateShell(IPickerService pickers)
    {
        ISettingsService service = new SettingsService(Program.CustomControlPipe);
        var updater = new GitHubUpdater();
        var shell = new ShellViewModel(service) { Updater = updater };
        var launcher = new ExplorerFolderLauncher();
        var downloader = new ModelDownloadService();
        // 三个设置页共用一份快照，打开窗口时就开始读，切页时直接显示
        var snapshots = new SettingsSnapshotStore(service);
        _ = snapshots.RefreshAsync();

        shell.RegisterSections(new[]
        {
            new NavSection(
                "appearance",
                "外观",
                "调整候选栏的排列、字号和配色。改动即时生效。",
                new AppearanceViewModel(service, shell, shell)),
            new NavSection(
                "features",
                "输入功能",
                "管理输入辅助功能，设置自动保存。",
                new DynamicSettingsViewModel(service, shell, shell, shell, safeOnly: true, excludeGroup: ShortcutsGroup, snapshots: snapshots)),
            new NavSection(
                "shortcuts",
                "快捷键",
                "改候选操作的快捷键，查看其他按键和输入工具。改动自动保存，几秒后生效。",
                new DynamicSettingsViewModel(service, shell, shell, shell, safeOnly: true, onlyGroup: ShortcutsGroup, snapshots: snapshots)
                {
                    ReferenceGroups = Models.ShortcutReference.Groups,
                }),
            new NavSection(
                "dicts",
                "词库",
                "管理内置词库与自定义词库。",
                new DictsViewModel(new DictService(Program.CustomControlPipe), shell, shell)
                {
                    PickFile = pickers.PickDictFileAsync,
                }),
            new NavSection(
                "ai",
                "AI 与排序",
                "调整候选排序和生成参数。改动自动保存，几秒后生效。",
                new DynamicSettingsViewModel(service, shell, shell, shell, safeOnly: false, snapshots: snapshots)),
            new NavSection(
                "models",
                "模型",
                "管理本地 AI 推理模式与语法模型。",
                new ModelsViewModel(service, shell, shell, pickers, shell, downloader,
                    new PleromaService(Program.CustomControlPipe), launcher)),
            new NavSection(
                "migration",
                "数据迁移",
                "从小狼毫导入用户词库，保留原有输入习惯。",
                new MigrationViewModel(service, shell, shell, pickers)),
            new NavSection(
                "status",
                "状态与诊断",
                "查看运行状态、管理更新及维护数据。",
                new StatusViewModel(service, shell, shell, shell, launcher, updater)
                {
                    UpdateStateChanged = shell.RefreshUpdateBadge,
                }),
        });
        return shell;
    }
}
