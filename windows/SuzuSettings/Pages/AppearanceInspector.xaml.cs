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

    private void Ambient_ColorPicked(object? sender, string hex) => ViewModel?.SetSceneAmbientColor(hex);

    private void Material_ColorPicked(object? sender, string hex)
    {
        if (sender is ColorSwatchButton swatch) ViewModel?.SetMaterialColor(swatch.Key, hex);
    }

    private void OutlineMiddle_ColorPicked(object? sender, string hex)
    {
        if (sender is ColorSwatchButton swatch) ViewModel?.SetOutlineMiddle(swatch.Key == "middle2" ? 1 : 0, hex);
    }

    private void AddOutlineMiddle_Click(object sender, RoutedEventArgs e) => ViewModel?.AddOutlineMiddle();

    private void RemoveOutlineMiddle_Click(object sender, RoutedEventArgs e) => ViewModel?.RemoveOutlineMiddle();

    private void SceneText_ColorPicked(object? sender, string hex)
    {
        if (sender is ColorSwatchButton swatch) ViewModel?.SetSceneTextColor(swatch.Key, hex);
    }

    private void CenterX_Click(object sender, RoutedEventArgs e) => ViewModel?.CenterPart(0);

    private void CenterY_Click(object sender, RoutedEventArgs e) => ViewModel?.CenterPart(1);

    private void PartColor_ColorPicked(object? sender, string hex) => ViewModel?.SetPartColor(hex);

    private void Outline_ColorPicked(object? sender, string hex)
    {
        if (sender is ColorSwatchButton swatch) ViewModel?.SetOutlineColor(swatch.Key == "to", hex);
    }

    // 焦点离开的当下就提交。TwoWay 绑定要等 LostFocus，那时可能已经选中了别的部件，名字会写错地方
    private void PartName_LosingFocus(UIElement sender, Microsoft.UI.Xaml.Input.LosingFocusEventArgs args)
    {
        if (ViewModel is { } vm && sender is TextBox box) vm.PartName = box.Text;
    }

    /// <summary>按回车即提交：把焦点移出输入框。</summary>
    private void Name_KeyDown(object sender, Microsoft.UI.Xaml.Input.KeyRoutedEventArgs e)
    {
        if (e.Key != Windows.System.VirtualKey.Enter) return;
        e.Handled = true;
        Microsoft.UI.Xaml.Input.FocusManager.TryMoveFocus(Microsoft.UI.Xaml.Input.FocusNavigationDirection.Next,
            new Microsoft.UI.Xaml.Input.FindNextElementOptions { SearchRoot = XamlRoot.Content });
    }

    private void DuplicatePart_Click(object sender, RoutedEventArgs e) => ViewModel?.DuplicatePart();

    private void DeletePart_Click(object sender, RoutedEventArgs e) => ViewModel?.DeletePart();

    private void SceneMenu_Opening(object sender, object e)
    {
        var menu = (MenuFlyout)sender;
        menu.Items.Clear();
        if (ViewModel is not { } vm) return;
        foreach (MenuFlyoutItem item in SceneMenu.Items(this, vm, vm.SceneIndex)) menu.Items.Add(item);
    }

    private void AddLight_Click(object sender, RoutedEventArgs e) => ViewModel?.AddMainLight();

    private void RemoveLight_Click(object sender, RoutedEventArgs e) => ViewModel?.RemoveAddedLight();

    private void ResetSceneColors_Click(object sender, RoutedEventArgs e) => ViewModel?.ResetSceneColors();

    private void ResetAiBadgeColor_Click(object sender, RoutedEventArgs e) => ViewModel?.ResetAiBadgeColor();

    private void ResetOffset_Click(object sender, RoutedEventArgs e) => ViewModel?.ResetOffset();

    private void ResetPager_Click(object sender, RoutedEventArgs e) => ViewModel?.ResetPager();
}
