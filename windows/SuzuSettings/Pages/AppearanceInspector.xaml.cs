using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using SuzuSettings.Services;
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

    /// <summary>选中的场景部件属于 names 里的种类时显示。</summary>
    public static Visibility ShowPart(ScenePartKind kind, string names) =>
        Array.IndexOf(names.Split(' '), kind.ToString()) >= 0 ? Visibility.Visible : Visibility.Collapsed;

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

    private void PartColor_ColorPicked(object? sender, string hex) => ViewModel?.SetPartColor(hex);

    private async void DeleteScene_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is not { } vm) return;
        if (await AppDialog.ConfirmAsync(this, "删除场景",
                $"将删除“{vm.SceneName}”，无法撤销。画廊里用到它的外观会按普通样式显示。", "删除", danger: true))
        {
            await vm.DeleteSceneAsync();
        }
    }

    private void ResetSceneColors_Click(object sender, RoutedEventArgs e) => ViewModel?.ResetSceneColors();

    private void ResetAiBadgeColor_Click(object sender, RoutedEventArgs e) => ViewModel?.ResetAiBadgeColor();
}
