using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Navigation;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Pages;

public sealed partial class DynamicSettingsPage : Page
{
    public DynamicSettingsPage()
    {
        InitializeComponent();
    }

    public DynamicSettingsViewModel? ViewModel { get; private set; }

    protected override void OnNavigatedTo(NavigationEventArgs e)
    {
        base.OnNavigatedTo(e);
        ViewModel = e.Parameter as DynamicSettingsViewModel;
        Bindings.Update();
    }

    // Frame 每次导航都会新建页面，而视图模型是同一个。离开时停掉 x:Bind 的监听，
    // 否则已卸载的旧页面仍会响应视图模型的变更（外观页因此出现过越界崩溃）。
    protected override void OnNavigatedFrom(NavigationEventArgs e)
    {
        Bindings.StopTracking();
        base.OnNavigatedFrom(e);
    }
}
