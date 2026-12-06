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
}
