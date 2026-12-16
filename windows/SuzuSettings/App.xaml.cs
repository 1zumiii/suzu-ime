using System.Runtime.InteropServices;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Media;
using Windows.UI;
using Microsoft.Windows.AppLifecycle;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using WinRT.Interop;

namespace SuzuSettings;

public partial class App : Application
{
    internal static readonly Color SuzuAccent = Color.FromArgb(255, 142, 140, 216);
    private Window? _window;

    public App()
    {
        InitializeComponent();
        // 未处理的 XAML 异常会让进程崩溃，崩溃前先把堆栈记下来。
        UnhandledException += (_, e) => Models.ErrorLog.Write("Unhandled", e.Exception);
    }

    private void ApplyAccentPalette()
    {
        var accent = new SolidColorBrush(SuzuAccent);
        var hover = new SolidColorBrush(Color.FromArgb(255, 158, 156, 224));
        var pressed = new SolidColorBrush(Color.FromArgb(255, 133, 131, 203));
        var foreground = new SolidColorBrush(Color.FromArgb(255, 23, 21, 45));

        // WinUI 原生模板中有直接取控件资源的状态，同一套色值覆盖普通、悬停和按下。
        foreach (string theme in new[] { "Light", "Dark" })
        {
            var palette = (ResourceDictionary)Resources.ThemeDictionaries[theme];
            palette["AccentFillColorDefaultBrush"] = accent;
            palette["AccentFillColorSelectedTextBackgroundBrush"] = accent;
            palette["AccentFillColorSecondaryBrush"] = hover;
            palette["AccentFillColorTertiaryBrush"] = pressed;
            palette["TextOnAccentFillColorPrimaryBrush"] = foreground;
            palette["TextOnAccentFillColorSecondaryBrush"] = foreground;
            palette["PleromaModeSelectedBrush"] = accent;
            palette["PleromaModeSelectedTextBrush"] = foreground;
            palette["ToggleSwitchFillOn"] = palette["ToggleSwitchStrokeOn"] = palette["AccentButtonBackground"] = accent;
            palette["ToggleSwitchFillOnPointerOver"] = palette["ToggleSwitchStrokeOnPointerOver"] = palette["AccentButtonBackgroundPointerOver"] = hover;
            palette["ToggleSwitchFillOnPressed"] = palette["ToggleSwitchStrokeOnPressed"] = palette["AccentButtonBackgroundPressed"] = pressed;
            palette["ToggleSwitchKnobFillOn"] = palette["ToggleSwitchKnobFillOnPointerOver"] = palette["ToggleSwitchKnobFillOnPressed"] = foreground;
            palette["AccentButtonForeground"] = palette["AccentButtonForegroundPointerOver"] = palette["AccentButtonForegroundPressed"] = foreground;
            bool dark = theme == "Dark";
            palette["AccentTextFillColorPrimaryBrush"] = new SolidColorBrush(dark
                ? Color.FromArgb(255, 194, 191, 245) : Color.FromArgb(255, 81, 76, 151));
            palette["AccentTextFillColorSecondaryBrush"] = new SolidColorBrush(dark
                ? Color.FromArgb(255, 210, 208, 245) : Color.FromArgb(255, 69, 63, 132));
            palette["AccentTextFillColorTertiaryBrush"] = new SolidColorBrush(dark
                ? Color.FromArgb(255, 171, 168, 234) : Color.FromArgb(255, 92, 87, 163));
        }
    }

    protected override void OnLaunched(LaunchActivatedEventArgs args)
    {
        ApplyAccentPalette();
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
        string[] launchArgs = e.Data is Windows.ApplicationModel.Activation.ILaunchActivatedEventArgs launch
            ? launch.Arguments.Split(' ', StringSplitOptions.RemoveEmptyEntries)
            : Array.Empty<string>();
        string? page = Program.PageArg(launchArgs);
        bool previewUpdate = launchArgs.Contains(Program.PreviewUpdateArg);
        _window?.DispatcherQueue.TryEnqueue(() =>
        {
            BringToFront();
            if (previewUpdate) (_window as MainWindow)?.ShowUpdatePreview();
            else if (page != null) (_window as MainWindow)?.SelectPage(page);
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

    private static ShellViewModel CreateShell(WindowPickerService pickers)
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
                "mapping",
                "候选映射",
                "为常用拼音或词语添加自定义候选。",
                new CandidateMappingViewModel(shell, shell, shell)),
            new NavSection(
                "workshop",
                "造词工坊",
                "自定义构词方式，让 AI 理解你创造的语言。",
                new FormulaWorkshopViewModel(shell, shell, shell)
                {
                    PickImportFile = pickers.PickFormulaOpenFileAsync,
                    PickExportFile = pickers.PickFormulaSaveFileAsync,
                }),
            new NavSection(
                "dicts",
                "词库",
                "管理内置词库与自定义词库。",
                new DictsViewModel(new DictService(Program.CustomControlPipe), shell, shell)
                {
                    PickFile = pickers.PickDictFileAsync,
                    PackUpdateChanged = has => shell.HasDictUpdateBadge = has,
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
                "同步与迁移",
                "在局域网里的设备之间同步输入习惯，或从小狼毫导入用户词库。",
                new MigrationViewModel(service, shell, shell, pickers)
                {
                    Sync = new SyncViewModel(new SyncService(Program.CustomControlPipe)),
                }),
            new NavSection(
                "status",
                "状态与诊断",
                "查看运行状态、管理更新及维护数据。",
                new StatusViewModel(service, shell, shell, shell, launcher, updater)
                {
                    UpdateStateChanged = shell.RefreshUpdateBadge,
                    PickBackupSaveFile = pickers.PickBackupSaveFileAsync,
                    PickBackupOpenFile = pickers.PickBackupOpenFileAsync,
                }),
        });
        return shell;
    }
}
