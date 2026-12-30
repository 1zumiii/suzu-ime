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

    // 主题色与卡片底色的画刷交给 SyzygyTheme：平时 Suzu 淡紫，Syzygy 模式下换成 Mac 的 Syzygy 紫
    private void ApplyAccentPalette() => SyzygyTheme.Install(Resources);

    protected override void OnLaunched(LaunchActivatedEventArgs args)
    {
        ApplyAccentPalette();
        // 组合根：服务与视图模型都在这里手工装配，没有 DI 容器。
        var pickers = new WindowPickerService();
        WindowPickerService.Shared = pickers;
        ShellViewModel shell = CreateShell(pickers);

        var window = new MainWindow(shell);
        pickers.WindowHandle = WindowNative.GetWindowHandle(window);

        _window = window;
        window.Closed += (_, _) => _window = null;   // 关闭途中又被激活时不再动它
        FlushOnClose(window);
        _window.Activate();
        // 界面卡住 5 秒时记日志并写转储，见 HangWatchdog。
        HangWatchdog.Start(window.DispatcherQueue);
        PopupGuard.Start(window);
        ClickWatch.Start(window, pickers.WindowHandle);
        _ = InitSyzygyThemeAsync();
        // 新用户第一次打开设置：装上默认外观（流溢）
        if (s_gallery != null) _ = s_gallery.InstallDefaultThemeIfPendingAsync();

        // 用户再次点托盘或开始菜单时，后启动的实例会把激活转到这里（见 Program）。
        AppInstance.GetCurrent().Activated += OnRedirectedActivation;
    }

    /// <summary>刚改的外观和主题停手后才写，关窗口时可能还没写：先收起窗口，写完再关。</summary>
    private static void FlushOnClose(Window window)
    {
        bool flushing = false, done = false;
        window.AppWindow.Closing += async (sender, e) =>
        {
            if (done || s_gallery is not { HasUnsavedCard: true } gallery) return;
            e.Cancel = true;
            if (flushing) return;
            flushing = true;
            try
            {
                sender.Hide();
                await Task.WhenAny(gallery.FlushAsync(), Task.Delay(TimeSpan.FromSeconds(5)));
            }
            catch (Exception ex)
            {
                Models.ErrorLog.Write("FlushOnClose", ex);
            }
            done = true;
            window.Close();
        };
    }

    // 照 Mac：模型页选了 Syzygy（联合推理）时换主题。启动时按已保存的选择定一次，之后跟着模型页的模式选择走
    private static async Task InitSyzygyThemeAsync()
    {
        try
        {
            PleromaSelection? sel = await new PleromaService(Program.CustomControlPipe).ReadAsync();
            if (sel != null && !s_syzygyDecided) SyzygyTheme.Report(sel is { Enabled: true, Mode: "fused" }, initial: true);
        }
        catch (Exception ex)
        {
            Models.ErrorLog.Write("SyzygyTheme", ex);
        }
    }

    // 模型页已经给出过模式（读到选择或用户切换过）时，以它为准，启动时那次读取晚到也不覆盖
    private static bool s_syzygyDecided;
    private static GalleryViewModel? s_gallery;

    private void OnRedirectedActivation(object? sender, AppActivationArguments e)
    {
        // Activated 在后台线程触发，回到界面线程再动窗口。
        string[] launchArgs = e.Data is Windows.ApplicationModel.Activation.ILaunchActivatedEventArgs launch
            ? launch.Arguments.Split(' ', StringSplitOptions.RemoveEmptyEntries)
            : Array.Empty<string>();
        string? page = Program.PageArg(launchArgs);
        bool previewUpdate = launchArgs.Contains(Program.PreviewUpdateArg);
        bool showUpdate = launchArgs.Contains(Program.ShowUpdateArg);
        _window?.DispatcherQueue.TryEnqueue(() =>
        {
            BringToFront();
            if (previewUpdate) (_window as MainWindow)?.ShowUpdatePreview();
            else if (showUpdate) (_window as MainWindow)?.ShowUpdateFromEntry();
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

    // input-core 设置表（settings_fields.h）里放在“快捷键”页的分组
    private static readonly string[] ShortcutsGroups = { "快捷键", "输入工具" };

    private static ModelsViewModel WatchSyzygy(ModelsViewModel models)
    {
        models.PropertyChanged += (_, e) =>
        {
            if (e.PropertyName != nameof(ModelsViewModel.IsSyzygy)) return;
            s_syzygyDecided = true;
            SyzygyTheme.Report(models.IsSyzygy, initial: false);
        };
        return models;
    }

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

        var appearance = new AppearanceViewModel(service, shell, shell);
        var gallery = new GalleryViewModel(
            appearance,
            new OnlineGallery(OnlineGallery.CreateClient(UpdateService.InstalledVersion()), UpdateService.InstalledVersion()),
            shell,
            shell);
        appearance.SaveToGallery = gallery.SaveCurrentToGalleryFromEditorAsync;
        appearance.DefaultGallerySaveName = () => gallery.DefaultSaveName;
        s_gallery = gallery;
        appearance.OpenGallery = () => (((App)Current)._window as MainWindow)?.SelectPage("gallery");

        shell.RegisterSections(new[]
        {
            new NavSection(
                "appearance",
                "方寸绘境",
                "从字体到光影，定义你的每一寸输入空间。",
                appearance),
            new NavSection(
                "gallery",
                "方寸画廊",
                "",
                gallery),
            new NavSection(
                "features",
                "输入功能",
                "",
                new DynamicSettingsViewModel(service, shell, shell, shell, safeOnly: true, excludeGroups: ShortcutsGroups, snapshots: snapshots,
                    excludePath: PersonalWordsViewModel.SwitchPath)
                {
                    English = new InputPrefs(),
                }),
            new NavSection(
                "shortcuts",
                "快捷键",
                "改动几秒后生效。",
                new DynamicSettingsViewModel(service, shell, shell, shell, safeOnly: true, onlyGroups: ShortcutsGroups, snapshots: snapshots)
                {
                    ReferenceGroups = Models.ShortcutReference.Groups,
                }),
            new NavSection(
                "mapping",
                "个人词汇系统",
                "",
                new PersonalWordsViewModel(shell, shell,
                    new DynamicSettingsViewModel(service, shell, shell, shell, safeOnly: true, snapshots: snapshots,
                        onlyPath: PersonalWordsViewModel.SwitchPath),
                    new LearnedWordsViewModel(new LearnedWordsService(Program.CustomControlPipe)),
                    new CandidateMappingViewModel(shell, shell, shell)))
            {
                TitleNote = "Mneme",
            },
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
                "",
                new DictsViewModel(new DictService(Program.CustomControlPipe), shell, shell)
                {
                    PickFile = pickers.PickDictFileAsync,
                    PackUpdateChanged = has => shell.HasDictUpdateBadge = has,
                }),
            new NavSection(
                "ai",
                "AI 与排序",
                "改动几秒后生效。",
                new DynamicSettingsViewModel(service, shell, shell, shell, safeOnly: false, snapshots: snapshots)),
            new NavSection(
                "models",
                "模型",
                "",
                WatchSyzygy(new ModelsViewModel(service, shell, shell, pickers, shell, downloader,
                    new PleromaService(Program.CustomControlPipe), launcher))),
            new NavSection(
                "migration",
                "同步与迁移",
                "",
                new MigrationViewModel(service, shell, shell, pickers)
                {
                    Sync = new SyncViewModel(new SyncService(Program.CustomControlPipe)),
                    Offline = new OfflineViewModel(new Services.Offline.OfflineActions(Services.Offline.OfflineActions.DefaultUserDir,
                        new Services.Offline.OfflineCore(Program.CustomControlPipe), new Services.Offline.CredentialSecrets()), shell),
                }),
            new NavSection(
                "status",
                "高级与诊断",
                "",
                new StatusViewModel(service, shell, shell, shell, launcher)
                {
                    PickBackupSaveFile = pickers.PickBackupSaveFileAsync,
                    PickBackupOpenFile = pickers.PickBackupOpenFileAsync,
                    PickDiagnosticsSaveFile = pickers.PickDiagnosticsSaveFileAsync,
                }),
            new NavSection(
                "about",
                "关于",
                "",
                new AboutViewModel(shell, shell, updater)
                {
                    UpdateStateChanged = shell.RefreshUpdateBadge,
                }),
        });
        return shell;
    }
}
