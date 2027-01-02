using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using SuzuSettings.Views;

namespace SuzuSettings.Pages;

/// <summary>绘境画布下面的抽屉，由 <see cref="AppearancePage"/> 放置并定高度。</summary>
public sealed partial class AppearanceStudioPanel : UserControl
{
    private readonly StudioLayout _layout = StudioLayout.Shared;
    private bool _queued;

    public AppearanceStudioPanel()
    {
        InitializeComponent();
        ActualThemeChanged += (_, _) => ShowTabs();
        SizeChanged += (_, e) => OpenText.Visibility = Shown(e.NewSize.Width >= 400);   // 窄的时候只留箭头，不压住标签
    }

    public AppearanceViewModel? ViewModel { get; private set; }

    /// <summary>展开或收起了，高度要跟着变。</summary>
    public event Action? OpenChanged;

    public static double TrackDotOpacity(bool active) => active ? 1 : 0.18;

    public void Attach(AppearanceViewModel? viewModel)
    {
        ViewModel = viewModel;
        if (viewModel != null) viewModel.PickImage = AppearanceDecorForm.PickImageAsync;
        Bindings.Update();
        Themes.Attach(viewModel);
        States.Attach(viewModel);
        if (viewModel != null)
        {
            viewModel.PropertyChanged += OnViewModelChanged;
            viewModel.StateMachineRequested += ShowStates;
        }
        ShowTabs();
    }

    public void Detach()
    {
        if (ViewModel != null)
        {
            ViewModel.PropertyChanged -= OnViewModelChanged;
            ViewModel.StateMachineRequested -= ShowStates;
        }
        Themes.Detach();
        States.Detach();
        Bindings.StopTracking();
    }

    private void OnViewModelChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (_queued) return;
        _queued = DispatcherQueue.TryEnqueue(() =>
        {
            _queued = false;
            ShowCounts();
        });
    }

    private void ShowStates() => Open(true, "states");

    /// <summary>点正开着的标签收起抽屉，点别的换过去。</summary>
    private void Tab_Click(object sender, RoutedEventArgs e)
    {
        if (sender is FrameworkElement { Tag: string tab }) Open(!_layout.DrawerOpen || _layout.DrawerTab != tab, tab);
    }

    private void Open_Click(object sender, RoutedEventArgs e) => Open(!_layout.DrawerOpen, _layout.DrawerTab);

    private void Open(bool open, string tab)
    {
        bool turned = open != _layout.DrawerOpen;
        (_layout.DrawerOpen, _layout.DrawerTab) = (open, tab);
        _layout.Save();
        ShowTabs();
        if (turned) OpenChanged?.Invoke();
    }

    private void ShowTabs()
    {
        ElementTheme theme = ThemeBrushes.ThemeOf(this);
        bool open = _layout.DrawerOpen;
        bool On(string tab) => open && _layout.DrawerTab == tab;
        foreach (Button b in new[] { StatesTab, MotionTab, LibraryTab })
        {
            bool on = On((string)b.Tag);
            b.Foreground = ThemeBrushes.Get(on ? "StudioAccentBrush" : "TextFillColorSecondaryBrush", theme);
            b.Background = on ? ThemeBrushes.Get("StudioAccentSoftBrush", theme) : new SolidColorBrush(Microsoft.UI.Colors.Transparent);
            AutomationProperties.SetItemStatus(b, on ? "已展开" : "");
        }
        LibraryView.Visibility = Shown(On("library"));
        MotionView.Visibility = Shown(On("motion"));
        States.Visibility = Shown(On("states"));
        States.IsOpen = On("states");
        Themes.IsOpen = On("library");
        TabBar.BorderThickness = new Thickness(0, 0, 0, open ? 1 : 0);
        OpenIcon.Glyph = open ? "\uE70D" : "\uE70E";
        OpenText.Text = open ? "收起面板" : "展开面板";
        AutomationProperties.SetName(OpenButton, OpenText.Text);
        ShowCounts();
    }

    private void ShowCounts()
    {
        if (ViewModel is not { } vm) return;
        int states = vm.StateParts.Where(p => p.Item.Target == vm.Selected).Sum(p => p.States), moving = vm.MotionTracks.Count(t => t.IsActive);
        StatesCount.Text = states.ToString();
        MotionCount.Text = moving.ToString();
        StatesBadge.Visibility = Shown(states > 0);
        MotionBadge.Visibility = Shown(moving > 0);
        AutomationProperties.SetName(StatesTab, states > 0 ? $"状态机，{states} 个状态" : "状态机");
        AutomationProperties.SetName(MotionTab, moving > 0 ? $"动画总览，{moving} 条播放中" : "动画总览");
        AutomationProperties.SetName(LibraryTab, "主题库");
    }

    private static Visibility Shown(bool on) => on ? Visibility.Visible : Visibility.Collapsed;

    private async void Themes_SaveRequested()
    {
        if (ViewModel is { } vm) await ThemeActions.SaveAsync(vm, XamlRoot);
    }

    private void PlayToggle_Click(object sender, RoutedEventArgs e) => ViewModel?.ToggleScenePlay();

    private void SpeedPreset_Click(object sender, RoutedEventArgs e)
    {
        if (sender is FrameworkElement { Tag: string tag } &&
            double.TryParse(tag, System.Globalization.CultureInfo.InvariantCulture, out double pct))
        {
            ViewModel?.SetSceneSpeedPreset(pct);
        }
    }

    private void TrackSelect_Click(object sender, RoutedEventArgs e)
    {
        if (sender is FrameworkElement { Tag: MotionTrack track }) ViewModel?.Select(track.Target);
    }

    private void TrackStop_Click(object sender, RoutedEventArgs e)
    {
        if (sender is FrameworkElement { Tag: MotionTrack track }) track.Stop();
    }

    private void TrackReverse_Click(object sender, RoutedEventArgs e)
    {
        if (sender is FrameworkElement { Tag: MotionTrack track }) track.Reverse();
    }
}
