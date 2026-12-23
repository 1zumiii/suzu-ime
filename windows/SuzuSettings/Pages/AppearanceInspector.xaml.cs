using System.ComponentModel;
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
    private static readonly SideSelectorBar.Item[] BorderSideItems =
    {
        new(0, "上边"), new(1, "右边"), new(2, "下边"), new(3, "左边"),
    };
    private bool _syncingBorderSide;

    public AppearanceInspector()
    {
        InitializeComponent();
        BorderSideBar.SetItems(BorderSideItems);
        BorderSideBar.SelectedChanged += (_, _) => SyncBorderSide();
        BorderSideSlider.RegisterPropertyChangedCallback(SliderRow.ValueProperty, (_, _) =>
        {
            if (_syncingBorderSide || ViewModel is not { } vm) return;
            switch (BorderSideBar.SelectedIndex)
            {
                case 0: vm.BorderTop = BorderSideSlider.Value; break;
                case 1: vm.BorderRight = BorderSideSlider.Value; break;
                case 2: vm.BorderBottom = BorderSideSlider.Value; break;
                default: vm.BorderLeft = BorderSideSlider.Value; break;
            }
        });
    }

    public AppearanceViewModel? ViewModel { get; private set; }

    /// <summary>选中的元素在 names（空格分隔的 <see cref="CanvasElement"/> 名称）里时显示。</summary>
    public static Visibility Show(CanvasElement selected, string names) =>
        Array.IndexOf(names.Split(' '), selected.ToString()) >= 0 ? Visibility.Visible : Visibility.Collapsed;

    /// <summary>候选框、底板和选中框有独立控件排在基础属性前面，隔开一点。</summary>
    public static Thickness EditorMargin(CanvasElement selected) => new(0, selected is CanvasElement.Overall or CanvasElement.Panel or CanvasElement.Highlight ? 11 : 0, 0, 0);

    /// <summary>选中的场景部件属于 names 里的种类时显示。</summary>
    public static Visibility ShowPart(ScenePartKind kind, string names) =>
        Array.IndexOf(names.Split(' '), kind.ToString()) >= 0 ? Visibility.Visible : Visibility.Collapsed;

    /// <summary>页面导航进来时接上视图模型，离开时停掉 x:Bind 的监听（见 AppearancePage.OnNavigatedFrom）。</summary>
    public void Attach(AppearanceViewModel? viewModel)
    {
        if (ViewModel != null) ViewModel.PropertyChanged -= OnViewModelChanged;
        ViewModel = viewModel;
        if (ViewModel != null) ViewModel.PropertyChanged += OnViewModelChanged;
        Bindings.Update();
        DecorForm.Attach(viewModel);
        Element.Attach(viewModel);
        SyncBorderSide();
    }

    public void Detach()
    {
        if (ViewModel != null) ViewModel.PropertyChanged -= OnViewModelChanged;
        Bindings.StopTracking();
        DecorForm.Detach();
        Element.Detach();
    }

    private void OnViewModelChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName is nameof(AppearanceViewModel.BorderTop) or nameof(AppearanceViewModel.BorderRight)
            or nameof(AppearanceViewModel.BorderBottom) or nameof(AppearanceViewModel.BorderLeft)
            or nameof(AppearanceViewModel.BorderPerSide) or null or "")
        {
            SyncBorderSide();
        }
    }

    private void SyncBorderSide()
    {
        if (ViewModel is not { } vm) return;
        double[] values = { vm.BorderTop, vm.BorderRight, vm.BorderBottom, vm.BorderLeft };
        _syncingBorderSide = true;
        int idx = BorderSideBar.SelectedIndex;
        BorderSideSlider.Title = BorderSideItems[idx].Name;
        BorderSideSlider.Value = values[idx];
        BorderSideBar.SyncStates(
            i => values[i] > 0,
            i => values[i] > 0 ? SliderValueFormat.Format(values[i], 0.5, "px", false) : "不画");
        _syncingBorderSide = false;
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

    private void AddScene_Click(object sender, RoutedEventArgs e) => ViewModel?.NewScene();

    private void RemoveScene_Click(object sender, RoutedEventArgs e) => ViewModel?.RemoveScene();

    private void Preset_Click(object sender, RoutedEventArgs e)
    {
        if (sender is FrameworkElement { Tag: AppearancePreset preset }) ViewModel?.ApplyPresetCommand.Execute(preset);
    }

    private void AddLight_Click(object sender, RoutedEventArgs e) => ViewModel?.AddMainLight();

    private void RemoveLight_Click(object sender, RoutedEventArgs e) => ViewModel?.RemoveAddedLight();

    private void ResetSceneColors_Click(object sender, RoutedEventArgs e) => ViewModel?.ResetSceneColors();
}
