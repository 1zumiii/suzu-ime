using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Navigation;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using SuzuSettings.Views;

namespace SuzuSettings.Pages;

/// <summary>
/// 方寸绘境，占满整个窗口：顶栏，左边大纲，中间画布和可收起的抽屉，右边选中元素的设置。
/// 各区的大小和收起规则见 <see cref="StudioLayout"/>。
/// </summary>
public sealed partial class AppearancePage : Page
{
    private const double StackedStage = 0.56;   // 上下排时画布那一块占多高

    private readonly StudioLayout _layout = StudioLayout.Shared;
    private StudioPanes _panes;
    private double _from;

    public AppearancePage()
    {
        InitializeComponent();
        ActualThemeChanged += (_, _) =>
        {
            SyncSystemTheme();
            ShowBackdrop();
        };
        TopBar.NextRequested += Stage.NextCandidate;
        Studio.OpenChanged += Arrange;
        Overlay.Toggled += ShowOverlays;
        ShowOverlays();
        Wire(OutlinerSplitter, () => _panes.Outliner, 1, (v) => _layout.Outliner = Math.Clamp(v, StudioLayout.MinOutliner, StudioLayout.MaxOutliner), StudioLayout.DefaultOutliner);
        Wire(InspectorSplitter, () => _panes.Inspector, -1, (v) => _layout.Inspector = Math.Clamp(v, StudioLayout.MinInspector, StudioLayout.MaxInspector), StudioLayout.DefaultInspector);
        Wire(DrawerSplitter, () => _panes.Drawer, -1, (v) => _layout.Drawer = Math.Clamp(v, StudioLayout.MinDrawer, StudioLayout.MaxDrawer), StudioLayout.DefaultDrawer);
        ShowBackdrop();
    }

    private void Wire(PaneSplitter splitter, Func<double> now, int sign, Action<double> set, double standard)
    {
        splitter.Started += () => _from = now();
        splitter.Moved += by =>
        {
            set(_from + by * sign);
            Arrange();
        };
        splitter.Ended += _layout.Save;
        splitter.ResetRequested += () =>
        {
            set(standard);
            _layout.Save();
            Arrange();
        };
    }

    public AppearanceViewModel? ViewModel { get; private set; }

    /// <summary>点了顶栏的“设置”。</summary>
    public event Action? ExitRequested
    {
        add => TopBar.ExitRequested += value;
        remove => TopBar.ExitRequested -= value;
    }

    /// <summary>点空白处时，焦点从输入框移到这里。</summary>
    public Control Rest => Stage;

    protected override void OnNavigatedTo(NavigationEventArgs e)
    {
        base.OnNavigatedTo(e);
        ViewModel = e.Parameter as AppearanceViewModel;
        if (ViewModel != null)
        {
            ViewModel.SetInstalledFonts(SystemFonts.List());
            ViewModel.PropertyChanged += OnViewModelPropertyChanged;
            SyncSystemTheme();
        }
        TopBar.Attach(ViewModel);
        Outliner.Attach(ViewModel);
        InspectorTitle.Attach(ViewModel);
        Inspector.Attach(ViewModel);
        Stage.Attach(ViewModel);
        Overlay.Attach(ViewModel);
        Studio.Attach(ViewModel);
    }

    // Frame 每次导航都会新建页面，而视图模型是同一个。离开时停掉各部分的监听，
    // 否则已卸载的旧页面仍会响应视图模型的变更（外观页因此出现过越界崩溃）。
    protected override void OnNavigatedFrom(NavigationEventArgs e)
    {
        if (ViewModel != null) ViewModel.PropertyChanged -= OnViewModelPropertyChanged;
        TopBar.Detach();
        Outliner.Detach();
        Studio.Detach();
        Stage.Detach();
        Overlay.Detach();
        InspectorTitle.Detach();
        Inspector.Detach();
        base.OnNavigatedFrom(e);
    }

    private void OnViewModelPropertyChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName is nameof(AppearanceViewModel.SelectedElementIndex) or nameof(AppearanceViewModel.InspectorPage)) InspectorScroller.ChangeView(null, 0, null, disableAnimation: true);
    }

    /// <summary>“跟随系统”时预览按设置程序当前的深浅色画。</summary>
    private void SyncSystemTheme()
    {
        if (ViewModel != null) ViewModel.SystemIsDark = ThemeBrushes.IsDark(this);
    }

    // ---------------------------------------------------------------- 布局

    private void Body_SizeChanged(object sender, SizeChangedEventArgs e) => Arrange();

    private void Arrange()
    {
        double width = Body.ActualWidth, height = Body.ActualHeight;
        if (!(width > 0 && height > 0)) return;
        // 上下排时抽屉只能用画布那一块的高度
        StudioPanes p = _panes = _layout.Arrange(width, _layout.Arrange(width, height).Side ? height : height * StackedStage);
        bool outliner = p.Outliner > 0;
        OutlinerColumn.Width = new GridLength(p.Outliner);
        Outliner.Visibility = OutlinerSplitter.Visibility = Shown(outliner);
        InspectorTitle.PicksLayer = !outliner;

        InspectorSplitter.Visibility = Shown(p.Side);
        InspectorColumn.Width = new GridLength(p.Side ? p.Inspector : 0);
        MainRow.Height = new GridLength(p.Side ? 1 : StackedStage, GridUnitType.Star);
        InspectorRow.Height = new GridLength(p.Side ? 0 : 1 - StackedStage, GridUnitType.Star);
        Grid.SetColumn(InspectorPane, p.Side ? 4 : 0);
        Grid.SetColumnSpan(InspectorPane, p.Side ? 1 : 5);
        Grid.SetRow(InspectorPane, p.Side ? 0 : 1);
        InspectorPane.BorderThickness = new Thickness(0, p.Side ? 0 : 1, 0, 0);

        Studio.Height = StudioLayout.DrawerBar + p.Drawer;
        DrawerSplitter.IsEnabled = DrawerSplitter.IsHitTestVisible = _layout.DrawerOpen;
    }

    private static Visibility Shown(bool on) => on ? Visibility.Visible : Visibility.Collapsed;

    // ---------------------------------------------------------------- 画布

    private void Zoom_Click(object sender, RoutedEventArgs e)
    {
        if (sender is not FrameworkElement { Tag: string tag }) return;
        double zoom = double.Parse(tag, System.Globalization.CultureInfo.InvariantCulture);
        if (zoom > 0) Stage.SetZoom(zoom);
        else Stage.FitView();
    }

    private void ShowOverlays() => Stage.SetOverlays(_layout.ShowGuides, _layout.PinLights);

    private void ViewTools_SizeChanged(object sender, SizeChangedEventArgs e) => Overlay.RightRoom = e.NewSize.Width + 10;

    private void Stage_ZoomChanged(string label) => ZoomText.Text = label;

    private void FitView_Invoked(KeyboardAccelerator sender, KeyboardAcceleratorInvokedEventArgs args)
    {
        Stage.FitView();
        args.Handled = true;
    }

    /// <summary>只影响画布底色，不改外观。</summary>
    private void Backdrop_Click(object sender, RoutedEventArgs e)
    {
        if (sender is not FrameworkElement { Tag: string tag }) return;
        _layout.Backdrop = int.Parse(tag);
        _layout.Save();
        ShowBackdrop();
    }

    /// <summary>画布上的按钮跟着画布的底色走，不跟窗口。</summary>
    private void ShowBackdrop()
    {
        Stage.BackdropIndex = _layout.Backdrop;
        StageTools.RequestedTheme = Stage.OnDark ? ElementTheme.Dark : ElementTheme.Light;
        foreach (RadioMenuFlyoutItem item in BackdropMenu.Items.OfType<RadioMenuFlyoutItem>()) item.IsChecked = (string)item.Tag == _layout.Backdrop.ToString();
    }

    // ---------------------------------------------------------------- 快捷键

    private void Undo_Invoked(KeyboardAccelerator sender, KeyboardAcceleratorInvokedEventArgs args) =>
        args.Handled = RunHistory(ViewModel?.UndoCommand);

    private void Redo_Invoked(KeyboardAccelerator sender, KeyboardAcceleratorInvokedEventArgs args) =>
        args.Handled = RunHistory(ViewModel?.RedoCommand);

    private void Duplicate_Invoked(KeyboardAccelerator sender, KeyboardAcceleratorInvokedEventArgs args) =>
        args.Handled = RunPart(vm => vm.DuplicatePart());

    private void Delete_Invoked(KeyboardAccelerator sender, KeyboardAcceleratorInvokedEventArgs args) =>
        args.Handled = RunPart(vm => vm.DeletePart());

    private bool RunPart(Action<AppearanceViewModel> action)
    {
        if (Typing || ViewModel is not { SelectedElement: CanvasElement.ScenePart } vm) return false;
        action(vm);
        return true;
    }

    /// <summary>正在输入框里打字时，把快捷键留给输入框自己。</summary>
    private bool Typing => FocusManager.GetFocusedElement(XamlRoot) is TextBox;

    private bool RunHistory(System.Windows.Input.ICommand? command)
    {
        if (command is null || Typing) return false;
        if (command.CanExecute(null)) command.Execute(null);
        return true;
    }
}
