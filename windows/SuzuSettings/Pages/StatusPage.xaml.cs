using System.Diagnostics;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Navigation;
using SuzuSettings.Services;

namespace SuzuSettings.Pages;

public sealed partial class StatusPage : Page
{
    private IPageHost? _host;

    public StatusPage()
    {
        InitializeComponent();
    }

    protected override void OnNavigatedTo(NavigationEventArgs e)
    {
        base.OnNavigatedTo(e);
        _host = e.Parameter as IPageHost;
        BindStatus(_host?.CurrentStatus);
    }

    public void BindStatus(ServerStatusInfo? info)
    {
        if (info == null) return;
        InstanceText.Text = info.InstanceId;
        RoleText.Text = info.Role == "writer" ? "主写入实例（可保存设置与词库）" : "只读实例（多会话隔离）";
        CoreText.Text = info.CoreReady ? "已就绪" : "未加载（等待核心库）";
        DeployText.Text = info.DeployLabel;
        AiText.Text = info.AiLabel;
        DirsText.Text =
            $"用户目录：{info.UserDir}\n模型目录：{info.ModelsDir}\n共享资源：{info.SharedDir}\n日志目录：{info.LogsDir}";
    }

    private async void OnDeployClicked(object sender, RoutedEventArgs e)
    {
        if (_host == null) return;
        _host.SetBusy(true);
        try
        {
            var (ok, error) = await _host.Service.TriggerDeployAsync();
            _host.ShowFeedback(
                ok ? InfoBarSeverity.Success : InfoBarSeverity.Error,
                ok ? "已触发重新部署" : "触发部署失败",
                ok ? "SuzuServer 正在后台重新编译方案与词库。" : (error ?? "未知错误"));
        }
        finally { _host.SetBusy(false); }
    }

    private async void OnSyncClicked(object sender, RoutedEventArgs e)
    {
        if (_host == null) return;
        _host.SetBusy(true);
        try
        {
            var (ok, error) = await _host.Service.TriggerSyncAsync();
            _host.ShowFeedback(
                ok ? InfoBarSeverity.Success : InfoBarSeverity.Error,
                ok ? "已开始同步用户词库" : "同步失败",
                ok ? "同步操作正在后台进行。" : (error ?? "未知错误"));
        }
        finally { _host.SetBusy(false); }
    }

    private void OnOpenUserDirClicked(object sender, RoutedEventArgs e) => OpenFolder(_host?.CurrentStatus?.UserDir);
    private void OnOpenLogsDirClicked(object sender, RoutedEventArgs e) => OpenFolder(_host?.CurrentStatus?.LogsDir);

    private void OpenFolder(string? path)
    {
        if (string.IsNullOrEmpty(path) || !Directory.Exists(path))
        {
            _host?.ShowFeedback(InfoBarSeverity.Warning, "目录暂不存在", "请先等待服务初始化完成。");
            return;
        }
        Process.Start(new ProcessStartInfo("explorer.exe", path) { UseShellExecute = true });
    }
}
