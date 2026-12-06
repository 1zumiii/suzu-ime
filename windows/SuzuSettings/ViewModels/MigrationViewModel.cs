using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>从小狼毫迁移：只迁移 *.userdb.txt 词频快照，界面不提供配置迁移。</summary>
public sealed partial class MigrationViewModel : PageViewModelBase
{
    private readonly ISettingsService _service;
    private readonly IPickerService _pickers;

    public MigrationViewModel(ISettingsService service, IFeedbackService feedback, IBusyService busy, IPickerService pickers)
        : base(feedback, busy)
    {
        _service = service;
        _pickers = pickers;
        _sourceDir = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "Rime");
    }

    [ObservableProperty]
    private string _sourceDir;

    [ObservableProperty]
    private bool _isPreviewVisible;

    [ObservableProperty]
    private string _previewSummary = "";

    /// <summary>“开始迁移”按钮是否可用；扫描结果没有可迁移文件、或需要先导出快照时为 false。</summary>
    [ObservableProperty]
    private bool _canStartMigration = true;

    [ObservableProperty]
    private bool _overwriteExisting;

    protected override Task OnActivateAsync(CancellationToken cancellationToken) => Task.CompletedTask;

    [RelayCommand]
    private Task BrowseAsync() =>
        GuardedAsync(async () =>
        {
            string? folder = await _pickers.PickFolderAsync();
            if (folder != null) SourceDir = folder;
        });

    [RelayCommand]
    private Task PreviewAsync() =>
        GuardedAsync(async () =>
        {
            string src = SourceDir.Trim();
            if (string.IsNullOrEmpty(src))
            {
                Feedback.Show(FeedbackSeverity.Warning, "请先选择源目录", "请输入或浏览小狼毫用户数据目录（通常为 %APPDATA%\\Rime）。");
                return;
            }

            using (Busy.Begin())
            {
                MigrationPreviewInfo? info = await _service.PreviewMigrationAsync(src);
                if (info == null)
                {
                    IsPreviewVisible = false;
                    Feedback.Show(FeedbackSeverity.Warning, "未扫描到可迁移目录", "请确认该目录存在且包含小狼毫用户数据。");
                    return;
                }

                if (info.NeedsSyncExport)
                {
                    PreviewSummary =
                        $"检测到 {info.LiveUserdbDirs} 个正在使用的 .userdb 词库目录，但尚未找到 .userdb.txt 文本快照。请先在小狼毫右键菜单点击一次“用户资料同步”导出快照，再回来扫描迁移。";
                    CanStartMigration = false;
                    IsPreviewVisible = true;
                    Feedback.Show(FeedbackSeverity.Warning, "请先在小狼毫执行一次用户资料同步", "为保护运行中的 LevelDB 不损坏，Suzu 只导入标准的 .userdb.txt 同步快照。");
                    return;
                }

                double kb = info.TotalBytes / 1024.0;
                PreviewSummary =
                    $"共发现 {info.TotalFiles} 个用户词频快照文件（约 {kb:F1} KB），其中 {info.ConflictFiles} 个在 Suzu 同步目录已有同名文件。自定义配置文件（*.custom.yaml）将自动跳过。";
                CanStartMigration = info.TotalFiles > 0;
                IsPreviewVisible = true;
                Feedback.Show(
                    FeedbackSeverity.Informational,
                    "扫描完成",
                    info.TotalFiles > 0 ? "点击“开始迁移并合并词频”即可安全导入。" : "该目录下未发现可导入的 *.userdb.txt 快照。");
            }
        });

    [RelayCommand]
    private Task ExecuteAsync()
    {
        string src = SourceDir.Trim();
        if (string.IsNullOrEmpty(src)) return Task.CompletedTask;

        return BusyAsync(async () =>
        {
            MigrationExecuteResult res = await _service.ExecuteMigrationAsync(src, OverwriteExisting);
            if (res.Ok)
            {
                Feedback.Show(
                    FeedbackSeverity.Success,
                    "迁移已完成并触发词频合并",
                    $"已安全复制 {res.CopiedFiles} 个快照文件，去重跳过 {res.SkippedFiles} 个文件。Rime 正在后台合并词频，接下来约 1 秒内可能短暂没有候选，原小狼毫目录未做任何改动。");
            }
            else
            {
                Feedback.Show(FeedbackSeverity.Error, "迁移未完成", res.ErrorMessage ?? "未知错误");
            }
        });
    }
}
