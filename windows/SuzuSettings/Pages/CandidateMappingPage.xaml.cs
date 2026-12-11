using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Navigation;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Pages;

/// <summary>候选映射页。业务逻辑都在 <see cref="CandidateMappingViewModel"/>。</summary>
public sealed partial class CandidateMappingPage : Page
{
    public CandidateMappingPage()
    {
        InitializeComponent();
    }

    public CandidateMappingViewModel? ViewModel { get; private set; }

    protected override void OnNavigatedTo(NavigationEventArgs e)
    {
        base.OnNavigatedTo(e);
        ViewModel = e.Parameter as CandidateMappingViewModel;
        Bindings.Update();
    }

    protected override void OnNavigatedFrom(NavigationEventArgs e)
    {
        Bindings.StopTracking();
        base.OnNavigatedFrom(e);
    }

    private void OnAddClick(object sender, RoutedEventArgs e) => ViewModel?.AddRow();

    private async void OnReloadClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel != null) await ViewModel.ReloadAsync();
    }

    private async void OnSaveClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel != null) await ViewModel.SaveAsync();
    }
}
