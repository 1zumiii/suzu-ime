using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Windows.System;

namespace SuzuSettings.Views;

/// <summary>属性栏的标题。大纲收起来时，名称换成选图层的下拉框。</summary>
public sealed partial class InspectorHeader : UserControl
{
    private readonly Segments _states = new() { HorizontalAlignment = HorizontalAlignment.Stretch }, _tabs = new(tabs: true);
    private AppearanceViewModel? _vm;
    private string _title = "";
    private bool _picksLayer, _syncing, _queued;

    public InspectorHeader()
    {
        InitializeComponent();
        StateHost.Child = _states;
        TabHost.Child = _tabs;
        _states.Picked += i => { if (_vm != null) _vm.StateIndex = i; };
        _tabs.Picked += i => { if (_vm != null) _vm.InspectorPage = i; };
        ActualThemeChanged += (_, _) => Sync();
    }

    /// <summary>没有大纲可点，在这里选图层。</summary>
    public bool PicksLayer
    {
        get => _picksLayer;
        set
        {
            if (_picksLayer == value) return;
            _picksLayer = value;
            Sync();
        }
    }

    public void Attach(AppearanceViewModel? vm)
    {
        Detach();
        _vm = vm;
        if (vm == null) return;
        vm.PropertyChanged += OnChanged;
        Sync();
    }

    public void Detach()
    {
        if (_vm != null) _vm.PropertyChanged -= OnChanged;
        _vm = null;
    }

    private void OnChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (_queued) return;
        _queued = DispatcherQueue.TryEnqueue(() =>
        {
            _queued = false;
            Sync();
        });
    }

    private void Sync()
    {
        if (_vm is not { } vm) return;
        _syncing = true;
        StructureItem? layer = vm.SelectedLayer;
        bool part = vm.PartKind != ScenePartKind.None;
        Icon.Glyph = layer?.Glyph ?? "\uE8B0";

        Titles.Visibility = Shown(!_picksLayer);
        LayerPicker.Visibility = Shown(_picksLayer);
        bool rename = part && vm.SceneEditable;
        TitleBox.Visibility = Shown(rename);
        TitleText.Visibility = Shown(!rename);
        TitleText.Text = layer?.Name ?? "未选中";
        string name = rename ? vm.PartName : "";
        if (name != _title || TitleBox.FocusState == FocusState.Unfocused) TitleBox.Text = _title = name;   // 正在输入时不回填
        Breadcrumb.Text = vm.InspectorBreadcrumb;
        if (_picksLayer)
        {
            if (!ReferenceEquals(LayerPicker.ItemsSource, vm.ElementNames)) LayerPicker.ItemsSource = vm.ElementNames;
            LayerPicker.SelectedIndex = vm.SelectedElementIndex;
        }

        EyeButton.Visibility = Shown(layer?.CanHide == true);
        if (layer is { CanHide: true })
        {
            EyeIcon.Glyph = layer.Shown ? "\uE7B3" : "\uED1A";
            EyeIcon.Foreground = ThemeBrushes.Get(layer.Shown ? "TextFillColorSecondaryBrush" : "StudioAccentBrush", ThemeBrushes.ThemeOf(this));
            EyeButton.IsEnabled = part ? vm.SceneEditable : vm.CanChangeTheme;
            StudioCard.Tell(EyeButton, layer.EyeName);
        }
        ResetButton.IsEnabled = vm.CanChangeTheme && vm.ElementChanged;

        IReadOnlyList<string> states = vm.StateNames;
        StateHost.Visibility = Shown(states.Count > 0);
        if (states.Count > 0) _states.Show(states, vm.StateIndex);
        TabHost.Visibility = Shown(vm.InspectorTabs != null);
        if (vm.InspectorTabs is { } t) _tabs.Show(new[] { t.First, t.Second }, vm.InspectorPage, t.FirstCount, t.SecondCount);
        _syncing = false;
    }

    private static Visibility Shown(bool on) => on ? Visibility.Visible : Visibility.Collapsed;

    private void Eye_Click(object sender, RoutedEventArgs e) => _vm?.SelectedLayer?.Toggle();

    private void Reset_Click(object sender, RoutedEventArgs e) => _vm?.ResetElement();

    private void LayerPicker_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (!_syncing && _vm != null && LayerPicker.SelectedIndex >= 0) _vm.SelectedElementIndex = LayerPicker.SelectedIndex;
    }

    // 焦点离开的当下就提交，等 LostFocus 时可能已经选中了别的部件，名字会写错地方
    private void TitleBox_LosingFocus(UIElement sender, LosingFocusEventArgs args) => Rename();

    private void TitleBox_KeyDown(object sender, KeyRoutedEventArgs e)
    {
        if (e.Key == VirtualKey.Enter) Rename();
        else if (e.Key == VirtualKey.Escape) TitleBox.Text = _title;
        else return;
        TitleBox.SelectAll();
        e.Handled = true;
    }

    private void Rename()
    {
        if (_vm is not { } vm || vm.PartKind == ScenePartKind.None || TitleBox.Text == _title) return;
        vm.PartName = TitleBox.Text;
        TitleBox.Text = _title = vm.PartName;
    }
}
