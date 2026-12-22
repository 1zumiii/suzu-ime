using Microsoft.UI.Xaml.Controls;
using SuzuSettings.ViewModels;
using SuzuSettings.Views;

namespace SuzuSettings.Pages;

/// <summary>方寸绘境的“基础样式”页，由 <see cref="AppearancePage"/> 放在共用预览下面。</summary>
public sealed partial class AppearanceBasicForm : UserControl
{
    public AppearanceBasicForm()
    {
        InitializeComponent();
    }

    public AppearanceViewModel? ViewModel { get; private set; }

    /// <summary>页面导航进来时接上视图模型，离开时停掉 x:Bind 的监听（见 AppearancePage.OnNavigatedFrom）。</summary>
    public void Attach(AppearanceViewModel? viewModel)
    {
        ViewModel = viewModel;
        Bindings.Update();
    }

    public void Detach() => Bindings.StopTracking();

    private void Swatch_ColorPicked(object? sender, string hex)
    {
        if (sender is ColorSwatchButton swatch) ViewModel?.SetColor(swatch.Key, hex);
    }

    private void ResetSceneColors_Click(object sender, Microsoft.UI.Xaml.RoutedEventArgs e) =>
        ViewModel?.ResetSceneColors();

    private void ResetAiBadgeColor_Click(object sender, Microsoft.UI.Xaml.RoutedEventArgs e) =>
        ViewModel?.ResetAiBadgeColor();
}
