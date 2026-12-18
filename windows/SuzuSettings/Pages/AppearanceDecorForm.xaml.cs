using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using SuzuSettings.Views;

namespace SuzuSettings.Pages;

/// <summary>方寸绘境的“个性装饰”页，由 <see cref="AppearancePage"/> 放在共用预览下面。</summary>
public sealed partial class AppearanceDecorForm : UserControl
{
    public AppearanceDecorForm()
    {
        InitializeComponent();
    }

    public AppearanceViewModel? ViewModel { get; private set; }

    public void Attach(AppearanceViewModel? viewModel)
    {
        ViewModel = viewModel;
        Bindings.Update();
        FrameCard.Attach(viewModel);
    }

    public void Detach()
    {
        Bindings.StopTracking();
        FrameCard.Detach();
    }

    private void Swatch_ColorPicked(object? sender, string hex)
    {
        if (sender is ColorSwatchButton swatch) ViewModel?.SetColor(swatch.Key, hex);
    }

    private async void PickBackground_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is not { } vm || await PickImageAsync() is not string path) return;
        await vm.ImportBackgroundAsync(path);
    }

    private async void ClearBackground_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is { } vm) await vm.ClearBackgroundAsync();
    }

    private async void PickWidget_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is not { } vm || await PickImageAsync() is not string path) return;
        await vm.ImportWidgetAsync(path);
    }

    private async void ClearWidget_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is { } vm) await vm.ClearWidgetAsync();
    }

    private async void ExportWidgetSvg_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is not { } vm || WindowPickerService.Shared is not { } pickers) return;
        if (await pickers.PickSvgSaveFileAsync() is string path) vm.ExportWidgetSvg(path);
    }

    /// <summary>三组共用的图片选择器（边缘装饰卡片也用）。</summary>
    internal static Task<string?> PickImageAsync() =>
        WindowPickerService.Shared?.PickSkinImageAsync() ?? Task.FromResult<string?>(null);
}
