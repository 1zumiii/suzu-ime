using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using SuzuSettings.Views;

namespace SuzuSettings.Pages;

/// <summary>绘境画布下面的面板，由 <see cref="AppearancePage"/> 放置。</summary>
public sealed partial class AppearanceStudioPanel : UserControl
{
    public AppearanceStudioPanel()
    {
        InitializeComponent();
    }

    public AppearanceViewModel? ViewModel { get; private set; }

    public static double Dim(bool shown) => shown ? 1 : 0.5;
    public static double TrackDotOpacity(bool active) => active ? 1 : 0.18;
    public static string Eye(bool shown) => shown ? "\uE7B3" : "\uED1A";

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
        ShowSelection();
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

    private void ShowStates() => StatesTab.IsChecked = true;

    /// <summary>在画布上点选后，把对应的一行滚到看得见的地方。</summary>
    private void OnViewModelChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName is not (nameof(AppearanceViewModel.SelectedChildIndex) or nameof(AppearanceViewModel.SelectedParts))) return;
        ShowSelection();
        if (e.PropertyName == nameof(AppearanceViewModel.SelectedChildIndex) && ViewModel is { SelectedChildIndex: >= 0 } vm)
            ChildList.ScrollIntoView(vm.GroupItems[vm.SelectedChildIndex]);
    }

    /// <summary>正在互相同步选中的行，这时列表报来的变化不是用户点的。</summary>
    private bool _syncing;

    /// <summary>让图层列表亮着的行和视图模型一致。</summary>
    private void ShowSelection()
    {
        if (_syncing || ViewModel is not { } vm) return;
        List<StructureItem> want = vm.GroupItems.Where(i => !i.IsDivider && (i.Target == vm.Selected || vm.SelectedParts.Contains(i.Part))).ToList();
        if (want.Count == ChildList.SelectedItems.Count && want.All(ChildList.SelectedItems.Contains)) return;
        _syncing = true;
        try
        {
            ChildList.SelectedItems.Clear();
            foreach (StructureItem item in want) ChildList.SelectedItems.Add(item);
        }
        finally { _syncing = false; }
    }

    /// <summary>单击选一个，按住 Shift 选一段，按住 Ctrl 逐个加减。</summary>
    private void Layer_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_syncing || ViewModel is not { } vm) return;
        List<StructureItem> rows = ChildList.SelectedItems.OfType<StructureItem>().Where(i => !i.IsDivider).ToList();
        if (rows.Count > 0)
        {
            StructureItem latest = e.AddedItems.OfType<StructureItem>().LastOrDefault(i => !i.IsDivider) ?? rows[^1];
            _syncing = true;
            try { vm.SelectLayers(rows.Select(i => i.Target), latest.Target); }
            finally { _syncing = false; }
        }
        DispatcherQueue.TryEnqueue(ShowSelection);   // 列表报完这次变化才能再改它
    }

    private void Tab_Checked(object sender, RoutedEventArgs e)
    {
        if (MotionView is null) return;   // 初始化期间
        StructureView.Visibility = sender == StructureTab ? Visibility.Visible : Visibility.Collapsed;
        LibraryView.Visibility = sender == LibraryTab ? Visibility.Visible : Visibility.Collapsed;
        MotionView.Visibility = sender == MotionTab ? Visibility.Visible : Visibility.Collapsed;
        States.Visibility = sender == StatesTab ? Visibility.Visible : Visibility.Collapsed;
        States.IsOpen = ReferenceEquals(sender, StatesTab);
        Themes.IsOpen = ReferenceEquals(sender, LibraryTab);
    }

    private void Eye_Click(object sender, RoutedEventArgs e)
    {
        if (sender is FrameworkElement { Tag: StructureItem item }) item.Toggle();
    }

    /// <summary>选着子元素时，它所在的组本来就亮着，再点这个组不会触发选中变化，所以单独处理。</summary>
    private void Group_Click(object sender, ItemClickEventArgs e)
    {
        if (e.ClickedItem is StructureItem item) ViewModel?.Select(item.Target);
    }

    /// <summary>右键（或菜单键）先选中这一行，再弹出它的菜单；它在选中的几行里时，菜单对这几行都有效。</summary>
    private void Layer_ContextRequested(UIElement sender, ContextRequestedEventArgs e)
    {
        object? row = e.OriginalSource is ListViewItem container ? container.Content : (e.OriginalSource as FrameworkElement)?.DataContext;
        if (ViewModel is not { } vm || row is not StructureItem item) return;
        e.Handled = true;
        if (vm.SelectedParts.Count < 2 || !vm.SelectedParts.Contains(item.Part)) vm.Select(item.Target);
        if (LayerMenu.Create(vm, item.Target) is not { } menu) return;
        if (e.TryGetPosition(sender, out Windows.Foundation.Point at)) menu.ShowAt(sender, at);
        else menu.ShowAt((FrameworkElement)e.OriginalSource);
    }

    /// <summary>标出候选框的那一行不能选，也不响应点击。</summary>
    private void Layer_ContainerChanging(ListViewBase sender, ContainerContentChangingEventArgs args)
    {
        if (args.Item is StructureItem item) args.ItemContainer.IsEnabled = !item.IsDivider;
    }

    private void Layer_DragStarting(object sender, DragItemsStartingEventArgs e)
    {
        if (e.Items.Count != 1 || e.Items[0] is not StructureItem { CanDrag: true }) e.Cancel = true;   // 一次只挪一层
    }

    /// <summary>列表已经挪好了位置，等它收尾再改场景：改完会换掉整个列表。</summary>
    private void Layer_DragCompleted(ListViewBase sender, DragItemsCompletedEventArgs e)
    {
        if (e.Items.FirstOrDefault() is StructureItem item) DispatcherQueue.TryEnqueue(() => ViewModel?.DropLayer(item));
    }

    private async void Themes_SaveRequested()
    {
        if (ViewModel is { } vm) await AppearancePage.SaveThemeAsync(vm, XamlRoot);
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

    private void AddPart_Click(object sender, RoutedEventArgs e)
    {
        if (sender is FrameworkElement { Tag: string kind }) ViewModel?.AddPart(Enum.Parse<ScenePartKind>(kind));
    }

    private void AddModel_Click(object sender, RoutedEventArgs e)
    {
        if (sender is MenuFlyoutItem { Tag: string file } item) ViewModel?.AddModel(file, item.Text);
    }

    private async void ImportSprite_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is not { } vm) return;
        try
        {
            if (await AppearanceDecorForm.PickImageAsync() is string path) await vm.ImportSpriteAsync(path);
        }
        catch (Exception ex)
        {
            System.Diagnostics.Trace.TraceError($"导入贴图失败：{ex}");
            vm.ReportError("贴图没有导入", ex.Message);
        }
    }

    private async void ImportModel_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is not { } vm || WindowPickerService.Shared is not { } pickers) return;
        try
        {
            if (await pickers.PickModelAsync() is string path) await vm.ImportModelAsync(path, NativePreviewRenderer.CheckModel);
        }
        catch (Exception ex)
        {
            System.Diagnostics.Trace.TraceError($"导入模型失败：{ex}");
            vm.ReportError("模型没有导入", ex.Message);
        }
    }

    private async void Add_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is not { } vm || sender is not FrameworkElement { Tag: string tag }) return;
        try
        {
            if (await AppearanceDecorForm.PickImageAsync() is string path)
                await vm.AddImageAsync(Enum.Parse<CanvasElement>(tag), path);
        }
        catch (Exception ex)
        {
            System.Diagnostics.Trace.TraceError($"添加图片失败：{ex}");
            vm.ReportError("添加失败", ex.Message);
        }
    }
}
