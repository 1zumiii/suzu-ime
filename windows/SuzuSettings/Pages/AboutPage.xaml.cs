using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Navigation;
using SuzuSettings.ViewModels;
using SuzuSettings.Views;

namespace SuzuSettings.Pages;

public sealed partial class AboutPage : Page
{
    public AboutPage()
    {
        InitializeComponent();
    }

    public AboutViewModel? ViewModel { get; private set; }

    protected override void OnNavigatedTo(NavigationEventArgs e)
    {
        base.OnNavigatedTo(e);
        ViewModel = e.Parameter as AboutViewModel;
        Bindings.Update();
        if (ViewModel != null)
        {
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
            Models.ErrorLog.Write(nameof(AboutPage), ex);
            ViewModel.OnUpdateDialogClosed();
        }
        finally
        {
            _updateDialogOpen = false;
        }
    }

    protected override void OnNavigatedFrom(NavigationEventArgs e)
    {
        Bindings.StopTracking();
        if (ViewModel != null) ViewModel.ShowUpdateDialog = null;
        base.OnNavigatedFrom(e);
    }
}
