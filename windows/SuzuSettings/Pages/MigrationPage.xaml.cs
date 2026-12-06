using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Navigation;
using SuzuSettings.Services;
using Windows.Storage.Pickers;
using WinRT.Interop;

namespace SuzuSettings.Pages;

public sealed partial class MigrationPage : Page
{
    private IPageHost? _host;

    public MigrationPage()
    {
        InitializeComponent();
        SourceBox.Text = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "Rime");
    }

    protected override void OnNavigatedTo(NavigationEventArgs e)
    {
        base.OnNavigatedTo(e);
        _host = e.Parameter as IPageHost;
    }

    private async void OnBrowseClicked(object sender, RoutedEventArgs e)
    {
        if (_host == null) return;
        var picker = new FolderPicker();
        InitializeWithWindow.Initialize(picker, _host.WindowHandle);
        picker.FileTypeFilter.Add("*");
        var folder = await picker.PickSingleFolderAsync();
        if (folder != null) SourceBox.Text = folder.Path;
    }

    private async void OnPreviewClicked(object sender, RoutedEventArgs e)
    {
        if (_host == null) return;
        string src = SourceBox.Text.Trim();
        if (string.IsNullOrEmpty(src))
        {
            _host.ShowFeedback(InfoBarSeverity.Warning, "请先选择源目录", "请输入或浏览小狼毫用户数据目录（通常为 %APPDATA%\\Rime）。");
            return;
        }

        _host.SetBusy(true);
        try
        {
            MigrationPreviewInfo? info = await _host.Service.PreviewMigrationAsync(src);
            if (info == null)
            {
                PreviewCard.Visibility = Visibility.Collapsed;
                _host.ShowFeedback(InfoBarSeverity.Warning, "未扫描到可迁移目录", "请确认该目录存在且包含小狼毫用户数据。");
                return;
            }

            if (info.NeedsSyncExport)
            {
                PreviewSummaryText.Text =
                    $"检测到 {info.LiveUserdbDirs} 个正在使用的 .userdb 词库目录，但尚未找到 .userdb.txt 文本快照。请先在小狼毫右键菜单点击一次“用户资料同步”导出快照，再回来扫描迁移。";
                ExecuteBtn.IsEnabled = false;
                PreviewCard.Visibility = Visibility.Visible;
                _host.ShowFeedback(InfoBarSeverity.Warning, "请先在小狼毫执行一次用户资料同步", "为保护运行中的 LevelDB 不损坏，Suzu 只导入标准的 .userdb.txt 同步快照。");
                return;
            }

            double kb = info.TotalBytes / 1024.0;
            PreviewSummaryText.Text =
                $"共发现 {info.TotalFiles} 个用户词频快照文件（约 {kb:F1} KB），其中 {info.ConflictFiles} 个在 Suzu 同步目录已有同名文件。自定义配置文件（*.custom.yaml）将自动跳过。";
            ExecuteBtn.IsEnabled = info.TotalFiles > 0;
            PreviewCard.Visibility = Visibility.Visible;
            _host.ShowFeedback(
                InfoBarSeverity.Informational,
                "扫描完成",
                info.TotalFiles > 0 ? "点击“开始迁移并合并词频”即可安全导入。" : "该目录下未发现可导入的 *.userdb.txt 快照。");
        }
        finally { _host.SetBusy(false); }
    }

    private async void OnExecuteClicked(object sender, RoutedEventArgs e)
    {
        if (_host == null) return;
        string src = SourceBox.Text.Trim();
        if (string.IsNullOrEmpty(src)) return;

        _host.SetBusy(true);
        try
        {
            MigrationExecuteResult res = await _host.Service.ExecuteMigrationAsync(src, OverwriteToggle.IsOn);
            if (res.Ok)
            {
                _host.ShowFeedback(
                    InfoBarSeverity.Success,
                    "迁移已完成并触发词频合并",
                    $"已安全复制 {res.CopiedFiles} 个快照文件，去重跳过 {res.SkippedFiles} 个文件，Rime 正在后台合并词频。原小狼毫目录未做任何改动。");
            }
            else
            {
                _host.ShowFeedback(InfoBarSeverity.Error, "迁移未完成", res.ErrorMessage ?? "未知错误");
            }
        }
        finally { _host.SetBusy(false); }
    }
}
