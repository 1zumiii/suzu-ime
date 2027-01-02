using System.ComponentModel;
using System.Globalization;
using Microsoft.UI.Input;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Windows.Foundation;
using Windows.Graphics;

namespace SuzuSettings.Views;

/// <summary>绘境顶栏。与 Mac 的 StudioTopBar.swift 对应。</summary>
public sealed partial class StudioTopBar : UserControl
{
    // 比这窄就先收起这些，左边的主题名才不会被挤没
    private const double TriggersFrom = 1000, NextOnlyFrom = 820, LiveLabelFrom = 900;

    private AppearanceViewModel? _vm;
    private bool _queued, _regionsQueued;
    private List<RectInt32> _regions = new();
    private XamlRoot? _root;

    public StudioTopBar()
    {
        InitializeComponent();
        Bar.Arranged += QueueRegions;
        SizeChanged += (_, _) => Queue();
        ActualThemeChanged += (_, _) => Queue();
        Loaded += (_, _) =>
        {
            _root = XamlRoot;
            _root.Changed += OnRootChanged;
            MakeRoom();
            _regions.Clear();
            QueueRegions();
        };
        Unloaded += (_, _) =>
        {
            if (_root == null) return;
            _root.Changed -= OnRootChanged;
            Pointers(_root)?.ClearRegionRects(NonClientRegionKind.Passthrough);
            _root = null;
        };
    }

    public event Action? ExitRequested;

    /// <summary>画布上高亮换到下一个候选。</summary>
    public event Action? NextRequested;

    public void Attach(AppearanceViewModel? vm)
    {
        _vm = vm;
        Themes.Attach(vm);
        UndoButton.Command = vm?.UndoCommand;
        RedoButton.Command = vm?.RedoCommand;
        if (vm != null)
        {
            vm.PropertyChanged += OnChanged;
            if (vm.Gallery is { } g) g.PropertyChanged += OnChanged;
        }
        Sync();
    }

    public void Detach()
    {
        ThemeFlyout.Hide();
        Themes.Detach();
        if (_vm is not { } vm) return;
        vm.PropertyChanged -= OnChanged;
        if (vm.Gallery is { } g) g.PropertyChanged -= OnChanged;
        UndoButton.Command = RedoButton.Command = null;
        _vm = null;
    }

    private void OnChanged(object? sender, PropertyChangedEventArgs e) => Queue();

    private void Queue()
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
        ThemeLibrary? lib = vm.Gallery?.Library;
        bool scratch = lib?.ActiveThemeId == ThemeLibrary.ScratchId;
        string name = scratch ? "临时画布" : lib?.ActiveItem?.Meta.Name ?? (vm.SceneActive ? vm.SceneSummary : "当前外观");
        if (ThemeName.Text != name)
        {
            ThemeName.Text = name;
            AutomationProperties.SetName(ThemeButton, "主题：" + name);
        }
        SaveButton.Visibility = Shown(scratch);
        LiveLabel.Visibility = Shown(!scratch && ActualWidth >= LiveLabelFrom);

        bool free = vm.CanChangeTheme, playing = vm.ScenePlaying, triggers = ActualWidth >= (vm.SceneActive ? TriggersFrom : NextOnlyFrom);
        ThemeButton.IsEnabled = SaveButton.IsEnabled = ExportButton.IsEnabled = free;
        PlayGroup.Visibility = Shown(vm.SceneMoves);
        PlayLine.Visibility = Shown(triggers);
        TriggerGroup.Visibility = Shown(triggers);
        PopButton.Visibility = TypeButton.Visibility = PageButton.Visibility = Shown(vm.SceneActive);
        foreach (Button b in new[] { PlayButton, SpeedButton, PopButton, TypeButton, NextButton, PageButton }) b.IsEnabled = free;

        PlayText.Text = playing ? "播放中" : "已暂停";
        PlayIcon.Glyph = playing ? "\uE769" : "\uE768";
        ElementTheme theme = ThemeBrushes.ThemeOf(this);
        PlayButton.Foreground = ThemeBrushes.Get(playing ? "StudioAccentBrush" : "TextFillColorSecondaryBrush", theme);
        PlayButton.Background = ThemeBrushes.Get(playing ? "StudioAccentSoftBrush" : "StudioControlBrush", theme);
        PlayButton.BorderBrush = ThemeBrushes.Get(playing ? "StudioAccentLineBrush" : "StudioDividerBrush", theme);
        string tip = playing ? "暂停场景动画" : "播放场景动画";
        AutomationProperties.SetName(PlayButton, tip);
        ToolTipService.SetToolTip(PlayButton, tip);
        string speed = (vm.SceneSpeedPercent / 100).ToString("0.#", CultureInfo.InvariantCulture) + "×";
        if (SpeedButton.Content as string != speed)
        {
            SpeedButton.Content = speed;
            AutomationProperties.SetName(SpeedButton, "播放速度 " + speed);
        }
    }

    private static Visibility Shown(bool on) => on ? Visibility.Visible : Visibility.Collapsed;

    // ---------------------------------------------------------------- 和窗口按钮共用一行

    private void OnRootChanged(XamlRoot sender, XamlRootChangedEventArgs e)
    {
        MakeRoom();
        QueueRegions();
    }

    private static InputNonClientPointerSource? Pointers(XamlRoot root) =>
        root.ContentIslandEnvironment is { } env ? InputNonClientPointerSource.GetForWindowId(env.AppWindowId) : null;

    private void MakeRoom()
    {
        if (_root?.ContentIslandEnvironment is not { } env || AppWindow.GetFromWindowId(env.AppWindowId) is not { } window) return;
        Bar.RightInset = window.TitleBar.RightInset / _root.RasterizationScale + 10;
    }

    private void QueueRegions()
    {
        if (_regionsQueued) return;
        _regionsQueued = DispatcherQueue.TryEnqueue(() =>
        {
            _regionsQueued = false;
            SetRegions();
        });
    }

    /// <summary>整条顶栏都算标题栏，按钮所在的地方要单独登记，才点得到。</summary>
    private void SetRegions()
    {
        if (_root is not { } root) return;
        var rects = new List<RectInt32>();
        Collect(Bar);
        if (rects.SequenceEqual(_regions)) return;
        _regions = rects;
        Pointers(root)?.SetRegionRects(NonClientRegionKind.Passthrough, rects.ToArray());

        void Collect(DependencyObject node)
        {
            if (node is UIElement { Visibility: Visibility.Collapsed }) return;
            if (node is ButtonBase { ActualWidth: > 0 } b)
            {
                Rect r = b.TransformToVisual(null).TransformBounds(new Rect(0, 0, b.ActualWidth, b.ActualHeight));
                double k = root.RasterizationScale;
                rects.Add(new((int)Math.Floor(r.X * k), (int)Math.Floor(r.Y * k), (int)Math.Ceiling(r.Width * k), (int)Math.Ceiling(r.Height * k)));
                return;
            }
            for (int i = 0; i < VisualTreeHelper.GetChildrenCount(node); i++) Collect(VisualTreeHelper.GetChild(node, i));
        }
    }

    // ---------------------------------------------------------------- 按钮

    private void Back_Click(object sender, RoutedEventArgs e) => ExitRequested?.Invoke();

    private void Play_Click(object sender, RoutedEventArgs e) => _vm?.ToggleScenePlay();

    private void Speed_Click(object sender, RoutedEventArgs e)
    {
        if (sender is FrameworkElement { Tag: string tag }) _vm?.SetSceneSpeedPreset(double.Parse(tag, CultureInfo.InvariantCulture));
    }

    private void Trigger_Click(object sender, RoutedEventArgs e)
    {
        if (_vm is not { } vm || sender is not FrameworkElement { Tag: string tag }) return;
        vm.ShownState = null;   // 正停在某个状态时，先让它照切换条件走
        int action = int.Parse(tag, CultureInfo.InvariantCulture);
        if (action == 1) NextRequested?.Invoke();
        vm.PlayAction(action);
    }

    private async void Mcp_Click(object sender, RoutedEventArgs e)
    {
        try
        {
            await McpDialog.ShowAsync(this, _vm?.UserDir ?? Services.ThemeKit.ThemeWorkshop.DefaultUserDir);
        }
        catch (Exception ex)
        {
            Models.ErrorLog.Write(nameof(StudioTopBar), ex);
        }
    }

    private void ThemeFlyout_Opened(object sender, object e) => Themes.IsOpen = true;
    private void ThemeFlyout_Closed(object sender, object e) => Themes.IsOpen = false;
    private void Themes_Picked() => ThemeFlyout.Hide();
    private void Themes_SaveRequested() => Save_Click(this, new RoutedEventArgs());

    private void ExportMenu_Opening(object sender, object e)
    {
        RestoreItem.Visibility = RestoreLine.Visibility = Shown(_vm?.CanRestorePrevious == true);
        SaveItem.Visibility = Shown(_vm?.SaveToGallery != null);
        OpenGalleryItem.Visibility = Shown(_vm?.OpenGallery != null);
    }

    private void Gallery_Click(object sender, RoutedEventArgs e)
    {
        ThemeFlyout.Hide();
        _vm?.OpenGallery?.Invoke();
    }

    private async void Save_Click(object sender, RoutedEventArgs e)
    {
        ThemeFlyout.Hide();
        if (_vm is { } vm) await ThemeActions.SaveAsync(vm, XamlRoot);
    }

    private async void Import_Click(object sender, RoutedEventArgs e)
    {
        if (_vm is { } vm) await ThemeActions.ImportAsync(vm);
    }

    private async void Export_Click(object sender, RoutedEventArgs e)
    {
        if (_vm is { } vm) await ThemeActions.ExportAsync(vm);
    }

    private async void ExportAnimation_Click(object sender, RoutedEventArgs e)
    {
        if (_vm is { } vm) await ThemeActions.ExportAnimationAsync(vm);
    }

    private async void Restore_Click(object sender, RoutedEventArgs e)
    {
        if (_vm is { } vm) await ThemeActions.RestoreAsync(vm);
    }
}
