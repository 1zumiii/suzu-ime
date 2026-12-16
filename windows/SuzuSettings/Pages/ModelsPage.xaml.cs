using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Navigation;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Pages;

public sealed partial class ModelsPage : Page
{
    private DispatcherQueueTimer? _pollTimer;
    private bool _polling;

    public ModelsPage()
    {
        InitializeComponent();
    }

    public ModelsViewModel? ViewModel { get; private set; }

    protected override void OnNavigatedTo(NavigationEventArgs e)
    {
        base.OnNavigatedTo(e);
        ViewModel = e.Parameter as ModelsViewModel;
        if (ViewModel != null) ViewModel.DownloadPrompt += OnDownloadPrompt;
        Bindings.Update();
        StartPolling();
    }

    // Frame 每次导航都会新建页面，而视图模型是同一个。离开时停掉 x:Bind 的监听，
    // 否则已卸载的旧页面仍会响应视图模型的变更（外观页因此出现过越界崩溃）。
    protected override void OnNavigatedFrom(NavigationEventArgs e)
    {
        StopPolling();
        if (ViewModel != null) ViewModel.DownloadPrompt -= OnDownloadPrompt;
        Bindings.StopTracking();
        base.OnNavigatedFrom(e);
    }

    /// <summary>组合推理的加载状态由输入法写入，页面打开时每秒看一次（同 Mac）。</summary>
    private void StartPolling()
    {
        if (ViewModel is not { HasPleroma: true }) return;
        _pollTimer = DispatcherQueue.CreateTimer();
        _pollTimer.Interval = TimeSpan.FromSeconds(1);
        _pollTimer.Tick += OnPollTick;
        _pollTimer.Start();
    }

    private void StopPolling()
    {
        if (_pollTimer == null) return;
        _pollTimer.Stop();
        _pollTimer.Tick -= OnPollTick;
        _pollTimer = null;
    }

    private async void OnPollTick(DispatcherQueueTimer sender, object args)
    {
        // 上一次还没回来（服务忙）时跳过，不叠请求
        if (_polling || ViewModel == null) return;
        _polling = true;
        try
        {
            await ViewModel.PollAsync();
        }
        finally
        {
            _polling = false;
        }
    }

    // 分段切换：用户点了哪段就切到哪种模式。x:Bind 回写选中状态时也会触发，
    // 那时值没变，ModeIndex 不会再次写入。
    private void OnSingleModeChecked(object sender, RoutedEventArgs e)
    {
        if (ViewModel != null) ViewModel.ModeIndex = ModelsViewModel.SingleMode;
    }

    private void OnSyzygyModeChecked(object sender, RoutedEventArgs e)
    {
        if (ViewModel != null) ViewModel.ModeIndex = ModelsViewModel.SyzygyMode;
    }

    /// <summary>在组合的下拉框里选了没下载的模型：提示下载。下载地址还没发布时只有“打开模型库文件夹”。</summary>
    private async void OnDownloadPrompt(PleromaModel model)
    {
        if (ViewModel is not { } vm) return;
        var dialog = new ContentDialog
        {
            XamlRoot = XamlRoot,
            RequestedTheme = ActualTheme,
            Title = "需要下载模型",
            Content = new TextBlock { Text = ModelsViewModel.DownloadPromptText(model), TextWrapping = TextWrapping.Wrap },
            PrimaryButtonText = "下载",
            IsPrimaryButtonEnabled = model.CanDownload,
            SecondaryButtonText = "打开模型库文件夹",
            CloseButtonText = "取消",
            DefaultButton = model.CanDownload ? ContentDialogButton.Primary : ContentDialogButton.Close,
        };
        ContentDialogResult result;
        try
        {
            result = await dialog.ShowAsync();
        }
        catch (System.Runtime.InteropServices.COMException)
        {
            return;   // 已有别的对话框开着
        }
        if (result == ContentDialogResult.Primary) await vm.DownloadLibraryModelAsync(model);
        else if (result == ContentDialogResult.Secondary) vm.OpenLibraryFolderCommand.Execute(null);
    }

    private async void OnManageClick(object sender, RoutedEventArgs e)
    {
        ViewModel?.ClearManagerMessage();
        try
        {
            ManagerDialog.RequestedTheme = ActualTheme;
            await ManagerDialog.ShowAsync();
        }
        catch (System.Runtime.InteropServices.COMException)
        {
            // 已有别的对话框开着时 ShowAsync 会抛异常，忽略这次点击
        }
    }
}
