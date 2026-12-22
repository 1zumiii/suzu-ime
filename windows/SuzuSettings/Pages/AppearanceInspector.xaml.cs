using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using SuzuSettings.Models;
using SuzuSettings.ViewModels;
using SuzuSettings.Views;

namespace SuzuSettings.Pages;

/// <summary>绘境右侧的属性栏，由 <see cref="AppearancePage"/> 放在画布旁边。</summary>
public sealed partial class AppearanceInspector : UserControl
{
    public AppearanceInspector()
    {
        InitializeComponent();
    }

    public AppearanceViewModel? ViewModel { get; private set; }

    /// <summary>选中的元素在 names（空格分隔的 <see cref="CanvasElement"/> 名称）里时显示。</summary>
    public static Visibility Show(CanvasElement selected, string names) =>
        Array.IndexOf(names.Split(' '), selected.ToString()) >= 0 ? Visibility.Visible : Visibility.Collapsed;

    /// <summary>页面导航进来时接上视图模型，离开时停掉 x:Bind 的监听（见 AppearancePage.OnNavigatedFrom）。</summary>
    public void Attach(AppearanceViewModel? viewModel)
    {
        ViewModel = viewModel;
        Bindings.Update();
        DecorForm.Attach(viewModel);
    }

    public void Detach()
    {
        Bindings.StopTracking();
        DecorForm.Detach();
    }

    private void Swatch_ColorPicked(object? sender, string hex)
    {
        if (sender is ColorSwatchButton swatch) ViewModel?.SetColor(swatch.Key, hex);
    }

    private void Preset_Click(object sender, RoutedEventArgs e)
    {
        if (sender is FrameworkElement { Tag: AppearancePreset preset }) ViewModel?.ApplyPresetCommand.Execute(preset);
    }

    private void ResetSceneColors_Click(object sender, RoutedEventArgs e) => ViewModel?.ResetSceneColors();

    private void ResetAiBadgeColor_Click(object sender, RoutedEventArgs e) => ViewModel?.ResetAiBadgeColor();
}
