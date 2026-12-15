using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Navigation;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Pages;

/// <summary>候选映射页（含固定映射与造词工坊）。业务逻辑都在 <see cref="CandidateMappingViewModel"/>。</summary>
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

    private void OnFixedTabClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel != null) ViewModel.IsWorkshopTab = false;
    }

    private async void OnWorkshopTabClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel == null) return;
        ViewModel.IsWorkshopTab = true;
        await ViewModel.ValidateFormulaAsync();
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

    private async void OnAddAAYouBBClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel == null) return;
        ViewModel.AppendInverseRule("AA又BB", restoreContext: true);
        await ViewModel.ValidateFormulaAsync();
    }

    private async void OnAddAABBClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel == null) return;
        ViewModel.AppendInverseRule("AABB", restoreContext: true);
        await ViewModel.ValidateFormulaAsync();
    }

    private async void OnAddAliasSampleClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel == null) return;
        ViewModel.AppendAliasRule("谷谷歌歌", "gu gu ga ga");
        await ViewModel.ValidateFormulaAsync();
    }

    private async void OnValidateFormulaClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel != null) await ViewModel.ValidateFormulaAsync();
    }

    private async void OnReloadFormulaClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel != null) await ViewModel.ReloadFormulaAsync();
    }

    private async void OnClearFormulaClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel == null) return;
        ViewModel.ClearFormulaYaml();
        await ViewModel.ValidateFormulaAsync();
    }

    private async void OnSaveFormulaClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel == null) return;
        await ViewModel.ValidateFormulaAsync();
        if (ViewModel.HasFormulaWarnings && ViewModel.FormulaValid)
        {
            var dlg = new ContentDialog
            {
                Title = "确认保存规则",
                Content = "当前规则存在多音字或重码提示。请确认各条目的读音无误后再保存。",
                PrimaryButtonText = "确认并保存",
                CloseButtonText = "取消",
                DefaultButton = ContentDialogButton.Primary,
                XamlRoot = this.XamlRoot,
            };
            if (await dlg.ShowAsync() != ContentDialogResult.Primary) return;
        }
        await ViewModel.SaveFormulaAsync();
    }
}
