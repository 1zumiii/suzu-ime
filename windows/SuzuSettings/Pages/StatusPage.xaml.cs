using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Navigation;
using SuzuSettings.ViewModels;
using SuzuSettings.Views;

namespace SuzuSettings.Pages;

public sealed partial class StatusPage : Page
{
    public StatusPage()
    {
        InitializeComponent();
    }

    public StatusViewModel? ViewModel { get; private set; }

    protected override void OnNavigatedTo(NavigationEventArgs e)
    {
        base.OnNavigatedTo(e);
        ViewModel = e.Parameter as StatusViewModel;
        Bindings.Update();
        if (ViewModel != null)
        {
            ViewModel.ConfirmImport = ConfirmImportAsync;
            // 最后设：页面打开前记下的弹窗请求（手动检查、--preview-update）会在这里补弹
            ViewModel.ShowUpdateDialog = ShowUpdateDialogAsync;
        }
    }

    private bool _updateDialogOpen;

    private async Task ShowUpdateDialogAsync()
    {
        if (_updateDialogOpen || ViewModel == null) return;
        _updateDialogOpen = true;
        try
        {
            // 启动时（--preview-update）页面还没加载完，XamlRoot 为空：等加载完再开
            if (XamlRoot == null)
            {
                var loaded = new TaskCompletionSource();
                void OnLoaded(object s, Microsoft.UI.Xaml.RoutedEventArgs e) => loaded.TrySetResult();
                Loaded += OnLoaded;
                await loaded.Task;
                Loaded -= OnLoaded;
            }
            await AppDialog.ShowAsync(new UpdateDialog(XamlRoot!, ViewModel), queue: true);
        }
        catch (Exception ex)
        {
            // 例如使用引导还开着：同一时间只能有一个对话框，留着状态页的“查看更新”给用户再点
            Models.ErrorLog.Write(nameof(StatusPage), ex);
            ViewModel.OnUpdateDialogClosed();
        }
        finally
        {
            _updateDialogOpen = false;
        }
    }

    private Task<bool> ConfirmImportAsync() =>
        AppDialog.ConfirmAsync(this, "导入设置", "将覆盖本机的设置、候选映射和外观。", "导入");

    // Frame 每次导航都会新建页面，而视图模型是同一个。离开时停掉 x:Bind 的监听，
    // 否则已卸载的旧页面仍会响应视图模型的变更（外观页因此出现过越界崩溃）。
    protected override void OnNavigatedFrom(NavigationEventArgs e)
    {
        Bindings.StopTracking();
        if (ViewModel != null) ViewModel.ShowUpdateDialog = null;
        base.OnNavigatedFrom(e);
    }
}
