using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>“同步与迁移”页：上面是设备同步（<see cref="Sync"/>），下面是从小狼毫迁移（只迁移 *.userdb.txt 词频快照，不迁移配置）。</summary>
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

    /// <summary>设备同步；没有时页面只显示迁移。</summary>
    public SyncViewModel? Sync { get; init; }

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
                Feedback.Show(FeedbackSeverity.Warning, "请先选择目录", "填写或浏览小狼毫的数据目录，通常是 %APPDATA%\\Rime。");
                return;
            }

            using (Busy.Begin())
            {
                MigrationPreviewInfo? info = await _service.PreviewMigrationAsync(src);
                if (info == null)
                {
                    IsPreviewVisible = false;
                    Feedback.Show(FeedbackSeverity.Warning, "没有找到小狼毫数据", "确认这个目录里有小狼毫的用户文件。");
                    return;
                }

                if (info.NeedsSyncExport)
                {
                    PreviewSummary =
                        $"小狼毫有 {info.LiveUserdbDirs} 个词库还没有导出。在小狼毫菜单里点一次“用户资料同步”，再回来扫描。";
                    CanStartMigration = false;
                    IsPreviewVisible = true;
                    Feedback.Show(FeedbackSeverity.Warning, "需要先在小狼毫同步一次", "Suzu 只读取小狼毫“用户资料同步”导出的词库。");
                    return;
                }

                double kb = info.TotalBytes / 1024.0;
                PreviewSummary =
                    $"找到 {info.TotalFiles} 个词库（约 {kb:F1} KB），其中 {info.ConflictFiles} 个在 Suzu 中已有同名词库。";
                CanStartMigration = info.TotalFiles > 0;
                IsPreviewVisible = true;
                Feedback.Show(
                    FeedbackSeverity.Informational,
                    "查找完成",
                    info.TotalFiles > 0 ? "点“导入”把词库合并到 Suzu。" : "这个文件夹里没有可导入的词库。");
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
                    "导入完成",
                    $"已导入 {res.CopiedFiles} 个词库，跳过 {res.SkippedFiles} 个。合并期间约一秒内候选可能暂时为空。");
            }
            else
            {
                Feedback.Show(FeedbackSeverity.Error, "导入没有完成", res.ErrorMessage ?? "未知错误");
            }
        });
    }
}
