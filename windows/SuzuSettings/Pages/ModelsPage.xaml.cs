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

    /// <summary>组合卡片的预设大标题：点开列出可用的预设，当前的打勾（同 Mac 的预设菜单）。</summary>
    private void OnPresetClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel is not { } vm) return;
        var menu = new MenuFlyout { Placement = Microsoft.UI.Xaml.Controls.Primitives.FlyoutPlacementMode.BottomEdgeAlignedLeft };
        // 名录里的全部预设：两个模型都在的可直接切换，当前的打勾；缺模型的标出要下载的模型，选它时提示下载
        foreach (PleromaPreset p in vm.AllPresets)
        {
            PleromaPreset preset = p;
            IReadOnlyList<PleromaModel> missing = vm.MissingModels(p);
            MenuFlyoutItem item = missing.Count == 0
                ? new ToggleMenuFlyoutItem { Text = p.Name, IsChecked = p.Name == vm.PresetTitle }
                : new MenuFlyoutItem
                {
                    Text = $"{p.Name}（需下载 {string.Join("、", missing.Select(m => m.Title))}）",
                    Icon = new FontIcon { Glyph = "\uE896" },
                };
            item.Click += (_, _) => vm.ChoosePreset(preset);
            menu.Items.Add(item);
        }
        if (menu.Items.Count == 0)
        {
            menu.Items.Add(new MenuFlyoutItem { Text = "模型库里还没有组合预设", IsEnabled = false });
        }
        menu.ShowAt((FrameworkElement)sender);
    }

    /// <summary>
    /// 控制条上的“基础模型”“协同模型”胶囊：点开列出模型，当前的打勾。
    /// 没下载的带下载图标，选它时提示下载（Windows 端与 Mac 不同的一处，见 ModelsViewModel.Pleroma.cs 文件头）。
    /// </summary>
    private void OnModelSlotClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel is not { } vm || sender is not FrameworkElement el) return;
        bool isA = (el.Tag as string) == "A";
        int current = isA ? vm.IndexA : vm.IndexB;
        string currentId = current >= 0 && current < vm.ModelChoices.Count ? vm.ModelChoices[current].Id : "";
        var menu = new MenuFlyout { Placement = Microsoft.UI.Xaml.Controls.Primitives.FlyoutPlacementMode.BottomEdgeAlignedLeft };
        foreach (PleromaModel m in isA ? vm.BaseModelChoices : vm.ModelChoices)
        {
            PleromaModel model = m;
            MenuFlyoutItem item = m.Available
                ? new ToggleMenuFlyoutItem { Text = m.Title, IsChecked = m.Id == currentId }
                : new MenuFlyoutItem { Text = $"{m.Title}（未下载）", Icon = new FontIcon { Glyph = "\uE896" } };
            item.Click += (_, _) => vm.SelectModel(isA, model);
            menu.Items.Add(item);
        }
        if (menu.Items.Count > 0) menu.ShowAt(el);
    }

    /// <summary>在组合的下拉框里选了没下载的模型：提示下载。下载地址还没发布时只有“打开模型库文件夹”。</summary>
    private async void OnDownloadPrompt(PleromaModel model)
    {
        if (ViewModel is not { } vm) return;
        var dialog = new ContentDialog
        {
            XamlRoot = XamlRoot,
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
            await ManagerDialog.ShowAsync();
        }
        catch (System.Runtime.InteropServices.COMException)
        {
            // 已有别的对话框开着时 ShowAsync 会抛异常，忽略这次点击
        }
    }
}
