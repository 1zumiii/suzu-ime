using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Views;

/// <summary>浮在画布上的开关、选中部件的操作条和状态。与 Mac 的 StudioView.swift 对应。</summary>
public sealed partial class StageOverlay : UserControl
{
    private const double Gap = 8, HintFrom = 620;   // 画布窄于 HintFrom 时不写操作提示

    private readonly StudioLayout _layout = StudioLayout.Shared;
    private AppearanceViewModel? _vm;
    private double _rightRoom;
    private bool _queued;

    public StageOverlay()
    {
        InitializeComponent();
        GuidesToggle.IsChecked = _layout.ShowGuides;
        LightsToggle.IsChecked = _layout.PinLights;
    }

    /// <summary>左上的开关变了，新的值已写进 <see cref="StudioLayout"/>。</summary>
    public event Action? Toggled;

    /// <summary>右上角的缩放按钮占了多宽，操作条放不下时排到下一行。</summary>
    public double RightRoom
    {
        get => _rightRoom;
        set
        {
            _rightRoom = value;
            Arrange();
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
        LightsToggle.Visibility = Shown(vm.SceneActive);
        (ModeRun.Text, StatusRun.Text) = vm.StageStatus;

        bool part = vm.PartKind != ScenePartKind.None && vm.SceneEditable, one = vm.SelectedParts.Count < 2;
        QuickBar.Visibility = Shown(part);
        if (!part) return;
        CopyButton.Visibility = Shown(one);
        UpButton.Visibility = DownButton.Visibility = Shown(one && vm.PartKind != ScenePartKind.Light);   // 灯光没有前后
        UpButton.IsEnabled = vm.CanMoveLayer(vm.SelectedPart, LayerMove.Forward);
        DownButton.IsEnabled = vm.CanMoveLayer(vm.SelectedPart, LayerMove.Backward);
        HideButton.Content = AllHidden(vm) ? "显示" : "隐藏";
    }

    private static bool AllHidden(AppearanceViewModel vm) => vm.SelectedParts.Count > 1
        ? vm.Structure.Where(i => vm.SelectedParts.Contains(i.Part)).All(i => !i.Shown) : !vm.PartShown;

    private static Visibility Shown(bool on) => on ? Visibility.Visible : Visibility.Collapsed;

    private void Self_SizeChanged(object sender, SizeChangedEventArgs e) => Arrange();

    private void Arrange()
    {
        double room = ActualWidth / 2 - QuickBar.ActualWidth / 2 - Gap;
        bool fits = room >= Toggles.ActualWidth + 10 && room >= RightRoom;
        QuickBar.Margin = new Thickness(10, fits ? 10 : 44, 10, 0);
        Hint.Visibility = Shown(ActualWidth >= HintFrom);
    }

    private void Toggle_Click(object sender, RoutedEventArgs e)
    {
        _layout.ShowGuides = GuidesToggle.IsChecked == true;
        _layout.PinLights = LightsToggle.IsChecked == true;
        _layout.Save();
        Toggled?.Invoke();
    }

    private void Copy_Click(object sender, RoutedEventArgs e) => _vm?.DuplicatePart();
    private void Up_Click(object sender, RoutedEventArgs e) => _vm?.MoveLayer(_vm.SelectedPart, LayerMove.Forward);
    private void Down_Click(object sender, RoutedEventArgs e) => _vm?.MoveLayer(_vm.SelectedPart, LayerMove.Backward);
    private void Delete_Click(object sender, RoutedEventArgs e) => _vm?.DeletePart();

    private void Hide_Click(object sender, RoutedEventArgs e)
    {
        if (_vm is not { } vm) return;
        if (vm.SelectedParts.Count > 1) vm.ShowSelectedParts(AllHidden(vm));
        else vm.PartShown = !vm.PartShown;
    }
}
