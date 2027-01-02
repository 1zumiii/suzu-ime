using Microsoft.UI.Dispatching;
using Microsoft.UI.Input;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Navigation;
using SuzuSettings.Views;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Windows.UI.Core;
using VirtualKey = Windows.System.VirtualKey;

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

    // 蒙版上的“选择其他组合”：没下载的带下载图标，同预设下拉框
    private void OnOtherPresetsOpening(object? sender, object e)
    {
        if (sender is not MenuFlyout menu || ViewModel is not { } vm) return;
        menu.Items.Clear();
        foreach (PleromaPreset preset in vm.OtherPresets)
        {
            var item = new MenuFlyoutItem { Text = preset.Name };
            if (vm.MissingModels(preset).Count > 0) item.Icon = new FontIcon { Glyph = "\uE896" };
            item.Click += (_, _) => _ = vm.ChooseOtherPresetAsync(preset);
            menu.Items.Add(item);
        }
    }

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

    /// <summary>在组合的下拉框里选了没下载的模型：提示下载。下载地址还没发布时只有“打开模型库文件夹”。</summary>
    private async void OnDownloadPrompt(PleromaModel model)
    {
        if (ViewModel is not { } vm) return;
        var dialog = AppDialog.Create(this, "需要下载模型", ModelsViewModel.DownloadPromptText(model));
        dialog.PrimaryButtonText = "下载";
        dialog.IsPrimaryButtonEnabled = model.CanDownload;
        dialog.SecondaryButtonText = "打开模型库文件夹";
        dialog.CloseButtonText = "取消";
        dialog.DefaultButton = model.CanDownload ? ContentDialogButton.Primary : ContentDialogButton.Close;
        ContentDialogResult result;
        try
        {
            result = await AppDialog.ShowAsync(dialog);
        }
        catch (System.Runtime.InteropServices.COMException)
        {
            return;   // 已有别的对话框开着
        }
        if (result == ContentDialogResult.Primary) await vm.DownloadLibraryModelAsync(model);
        else if (result == ContentDialogResult.Secondary) vm.OpenLibraryFolderCommand.Execute(null);
    }

    // 语音输入的快捷键要分左右，XAML 只报不分左右的修饰键，由扫描码和扩展键标志分辨
    private static int SidedKey(KeyRoutedEventArgs e) => (int)e.Key switch
    {
        0x10 => e.KeyStatus.ScanCode == 0x36 ? 0xA1 : 0xA0,
        0x11 => e.KeyStatus.IsExtendedKey ? 0xA3 : 0xA2,
        0x12 => e.KeyStatus.IsExtendedKey ? 0xA5 : 0xA4,
        int vk => vk,
    };

    private void VoiceKey_PreviewKeyDown(object sender, KeyRoutedEventArgs e)
    {
        static bool Down(VirtualKey k) =>
            InputKeyboardSource.GetKeyStateForCurrentThread(k).HasFlag(CoreVirtualKeyStates.Down);
        e.Handled = ViewModel?.Voice?.HandleKey(SidedKey(e), Down(VirtualKey.Control), Down(VirtualKey.Menu), Down(VirtualKey.Shift),
            Down(VirtualKey.LeftWindows) || Down(VirtualKey.RightWindows)) == true;
    }

    private void VoiceKey_PreviewKeyUp(object sender, KeyRoutedEventArgs e) =>
        e.Handled = ViewModel?.Voice?.HandleKeyUp(SidedKey(e)) == true;

    private void VoiceKey_LostFocus(object sender, RoutedEventArgs e)
    {
        if (ViewModel?.Voice is { } voice) voice.IsRecording = false;
    }

    /// <summary>窄窗口时基础、协同、精排各占一行，免得模型名被截断。</summary>
    private void OnSlotsSizeChanged(object sender, SizeChangedEventArgs e)
    {
        bool narrow = e.NewSize.Width < 560;
        if (narrow == (Slots.RowSpacing > 0)) return;
        Slots.RowSpacing = narrow ? 8 : 0;
        foreach (FrameworkElement child in Slots.Children.OfType<FrameworkElement>())
        {
            if (child is Microsoft.UI.Xaml.Shapes.Rectangle line)
            {
                line.Visibility = narrow ? Visibility.Collapsed : Visibility.Visible;
                continue;
            }
            // 第 0、2、4 列各是一格
            if (child.Tag is not int column) child.Tag = column = Grid.GetColumn(child);
            Grid.SetRow(child, narrow ? column / 2 : 0);
            Grid.SetColumn(child, narrow ? 0 : column);
            Grid.SetColumnSpan(child, narrow ? 5 : 1);
        }
    }

    private async void OnManageClick(object sender, RoutedEventArgs e)
    {
        ViewModel?.ClearManagerMessage();
        try
        {
            ManagerDialog.RequestedTheme = ActualTheme;
            await AppDialog.ShowAsync(ManagerDialog);
        }
        catch (System.Runtime.InteropServices.COMException)
        {
            // 已有别的对话框开着时 ShowAsync 会抛异常，忽略这次点击
        }
    }
}
