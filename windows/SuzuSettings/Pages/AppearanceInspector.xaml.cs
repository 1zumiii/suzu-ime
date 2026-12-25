using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using SuzuSettings.Models;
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
        ResetHost.Child = Element.ResetButton;
    }

    public AppearanceViewModel? ViewModel { get; private set; }

    /// <summary>选中的元素在 names（空格分隔的 <see cref="CanvasElement"/> 名称）里时显示。</summary>
    public static Visibility Show(CanvasElement selected, string names) =>
        Array.IndexOf(names.Split(' '), selected.ToString()) >= 0 ? Visibility.Visible : Visibility.Collapsed;

    public static Visibility ShowIf(CanvasElement selected, bool on, string names) => on ? Show(selected, names) : Visibility.Collapsed;

    /// <summary>候选框有独立控件排在前面，隔开一点。</summary>
    public static Thickness EditorMargin(CanvasElement selected) => new(0, selected == CanvasElement.Overall ? 11 : 0, 0, 0);

    /// <summary>页面导航进来时接上视图模型，离开时停掉 x:Bind 的监听（见 AppearancePage.OnNavigatedFrom）。</summary>
    public void Attach(AppearanceViewModel? viewModel)
    {
        ViewModel = viewModel;
        Bindings.Update();
        DecorForm.Attach(viewModel);
        Element.Attach(viewModel);
    }

    public void Detach()
    {
        Bindings.StopTracking();
        DecorForm.Detach();
        Element.Detach();
    }

    private void SceneMenu_Opening(object sender, object e)
    {
        var menu = (MenuFlyout)sender;
        menu.Items.Clear();
        if (ViewModel is not { } vm) return;
        foreach (MenuFlyoutItem item in SceneMenu.Items(this, vm, vm.SceneIndex)) menu.Items.Add(item);
    }

    private void Preset_Click(object sender, RoutedEventArgs e)
    {
        if (sender is FrameworkElement { Tag: AppearancePreset preset }) ViewModel?.ApplyPresetCommand.Execute(preset);
    }

    private void RemoveLight_Click(object sender, RoutedEventArgs e) => ViewModel?.RemoveAddedLight();
}
