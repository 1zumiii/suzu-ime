using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Navigation;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using SuzuSettings.Views;

namespace SuzuSettings.Pages;

/// <summary>方寸绘境：左边是可以点选的画布和场景结构，右边是选中元素的设置。</summary>
public sealed partial class AppearancePage : Page
{
    private const double DefaultInspector = 340, MinInspector = 280, MaxInspector = 640, MinCanvas = 360;
    private const double SideBySideWidth = 720;   // 比这窄时设置放到画布下面

    public AppearancePage()
    {
        InitializeComponent();
        ActualThemeChanged += (_, _) => SyncSystemTheme();
        Splitter.Moved += MoveSplit;
        Splitter.ResetRequested += () =>
        {
            s_split = null;
            ApplySplit(Root.ActualWidth, Root.ActualHeight);
        };
        SideSplitter.Moved += dx => SetInspector(InspectorColumn.ActualWidth - dx);
        SideSplitter.ResetRequested += () => SetInspector(DefaultInspector);
    }

    public AppearanceViewModel? ViewModel { get; private set; }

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
        Bindings.Update();
        Inspector.Attach(ViewModel);
        Stage.Attach(ViewModel);
        Studio.Attach(ViewModel);
    }

    // Frame 每次导航都会新建页面，而视图模型是同一个。离开时停掉 x:Bind 的监听，
    // 否则已卸载的旧页面仍会响应视图模型的变更（外观页因此出现过越界崩溃）。
    protected override void OnNavigatedFrom(NavigationEventArgs e)
    {
        if (ViewModel != null) ViewModel.PropertyChanged -= OnViewModelPropertyChanged;
        Studio.Detach();
        Stage.Detach();
        Inspector.Detach();
        Bindings.StopTracking();
        base.OnNavigatedFrom(e);
    }

    private void NextCandidate_Click(object sender, RoutedEventArgs e) => Stage.NextCandidate();

    private void OnViewModelPropertyChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName == nameof(AppearanceViewModel.SelectedElementIndex))
            InspectorScroller.ChangeView(null, 0, null, disableAnimation: true);
    }

    /// <summary>“跟随系统”时预览按设置程序当前的深浅色画。</summary>
    private void SyncSystemTheme()
    {
        if (ViewModel != null) ViewModel.SystemIsDark = ThemeBrushes.IsDark(this);
    }

    private void Root_SizeChanged(object sender, SizeChangedEventArgs e)
    {
        bool side = e.NewSize.Width >= SideBySideWidth;
        SideSplitter.Visibility = side ? Visibility.Visible : Visibility.Collapsed;
        InspectorColumn.Width = new GridLength(side ? InspectorWidth(e.NewSize.Width) : 0);
        InspectorRow.Height = side ? new GridLength(0) : new GridLength(5, GridUnitType.Star);
        InspectorCard.Margin = new Thickness(0, side ? 0 : 12, 0, 0);
        Grid.SetColumn(InspectorCard, side ? 2 : 0);
        Grid.SetRow(InspectorCard, side ? 0 : 3);
        Grid.SetRowSpan(InspectorCard, side ? 3 : 1);
        ApplySplit(e.NewSize.Width, e.NewSize.Height);
    }

    // 每次切到这一页都会新建页面，拖好的比例和宽度留到设置程序关闭。没拖过时画布按固定的宽高比，其余给下面的面板
    private static (double Canvas, double Studio)? s_split;
    private static double s_inspector = DefaultInspector;

    /// <summary>想要的宽度放不下时让给画布，窗口变宽后再恢复。</summary>
    private static double InspectorWidth(double total) =>
        Math.Clamp(s_inspector, MinInspector, Math.Max(MinInspector, Math.Min(MaxInspector, total - 12 - MinCanvas)));

    private void SetInspector(double width)
    {
        s_inspector = width;
        s_inspector = InspectorWidth(Root.ActualWidth);
        InspectorColumn.Width = new GridLength(s_inspector);
        ApplySplit(Root.ActualWidth, Root.ActualHeight);
    }

    /// <summary>拖分隔条：两块的高度此消彼长，仍用星号比例，窗口变高变矮时一起伸缩。</summary>
    private void MoveSplit(double dy)
    {
        double canvas = CanvasRow.ActualHeight, studio = StudioRow.ActualHeight, total = canvas + studio;
        if (total <= CanvasRow.MinHeight + StudioRow.MinHeight) return;
        canvas = Math.Clamp(canvas + dy, CanvasRow.MinHeight, total - StudioRow.MinHeight);
        // 换算成份数，窄窗口下属性栏那一行的高度不受影响
        double weight = InspectorRow.ActualHeight > 0 ? InspectorRow.Height.Value / InspectorRow.ActualHeight : 10 / total;
        s_split = (canvas * weight, (total - canvas) * weight);
        ApplySplit(Root.ActualWidth, Root.ActualHeight);
    }

    private void ApplySplit(double width, double height)
    {
        if (s_split is { } split)
        {
            CanvasRow.Height = new GridLength(split.Canvas, GridUnitType.Star);
            StudioRow.Height = new GridLength(split.Studio, GridUnitType.Star);
            return;
        }
        bool side = width >= SideBySideWidth;
        CanvasRow.Height = new GridLength(CanvasView.RestingHeight(side ? width - SideSplitter.Width - InspectorColumn.Width.Value : width, height, side));
        StudioRow.Height = new GridLength(5, GridUnitType.Star);
    }

    private void Zoom_Click(object sender, RoutedEventArgs e)
    {
        if (sender is not FrameworkElement { Tag: string tag }) return;
        double zoom = double.Parse(tag, System.Globalization.CultureInfo.InvariantCulture);
        if (zoom > 0) Stage.SetZoom(zoom);
        else Stage.FitView();
    }

    private void Stage_ZoomChanged(string label) => ZoomButton.Content = label;

    private void FitView_Invoked(KeyboardAccelerator sender, KeyboardAcceleratorInvokedEventArgs args)
    {
        Stage.FitView();
        args.Handled = true;
    }

    /// <summary>只影响画布底色，不改外观。</summary>
    private void Backdrop_Changed(object sender, SelectionChangedEventArgs e)
    {
        if (Stage != null) Stage.BackdropIndex = BackdropBox.SelectedIndex;
    }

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

    // ---------------------------------------------------------------- 主题

    private async void Mcp_Click(object sender, RoutedEventArgs e)
    {
        try
        {
            await McpDialog.ShowAsync(this, ViewModel?.UserDir ?? Services.ThemeKit.ThemeWorkshop.DefaultUserDir);
        }
        catch (Exception ex)
        {
            Models.ErrorLog.Write(nameof(AppearancePage), ex);
        }
    }

    private void ThemeMenu_Opening(object sender, object e)
    {
        RestoreItem.Visibility = ViewModel?.CanRestorePrevious == true ? Visibility.Visible : Visibility.Collapsed;
        SaveToGalleryItem.Visibility = ViewModel?.SaveToGallery != null ? Visibility.Visible : Visibility.Collapsed;
        OpenGalleryItem.Visibility = ViewModel?.OpenGallery != null ? Visibility.Visible : Visibility.Collapsed;
    }

    private async void SaveToGallery_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is { } vm) await SaveThemeAsync(vm, XamlRoot);
    }

    /// <summary>把画布上的样子存进“我的主题”。画布菜单和资源库共用。</summary>
    internal static async Task SaveThemeAsync(AppearanceViewModel vm, XamlRoot root)
    {
        if (vm.SaveToGallery is not { } save) return;
        string defaultName = vm.DefaultGallerySaveName?.Invoke() ?? "我的主题";
        await RunUiActionAsync(vm, async () =>
        {
            if (await GalleryDialogs.ShowSaveAsync(root, defaultName) is { } res) await save(res.Name, res.Author);
        }, "保存失败");
    }

    // 官方外观不再随程序内置，改从方寸画廊下载（同 Mac）
    private void OpenGallery_Click(object sender, RoutedEventArgs e) => ViewModel?.OpenGallery?.Invoke();

    private async void ImportTheme_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is not { } vm || WindowPickerService.Shared is not { } pickers) return;
        await RunUiActionAsync(vm, async () =>
        {
            if (await pickers.PickThemeOpenFileAsync() is not string path) return;
            // 收进“主题包”再套用，资源库里才找得到它
            if (vm.Gallery is { } gallery) await gallery.ImportFromEditorAsync(path);
            else await vm.ImportThemeAsync(path);
        }, "导入失败");
    }

    private async void ExportTheme_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is not { } vm || WindowPickerService.Shared is not { } pickers) return;
        await RunUiActionAsync(vm, async () =>
        {
            if (await pickers.PickThemeSaveFileAsync() is string path) await vm.ExportThemeAsync(path);
        }, "导出失败");
    }

    private async void ExportAnimation_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is not { } vm || WindowPickerService.Shared is not { } pickers) return;
        await RunUiActionAsync(vm, async () =>
        {
            if (await pickers.PickAnimationSaveFileAsync(vm.DefaultGallerySaveName?.Invoke() ?? "Suzu 主题") is string path) await vm.ExportAnimationAsync(path);
        }, "导出失败");
    }

    private async void RestoreTheme_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is not { } vm) return;
        await RunUiActionAsync(vm, () => vm.RestorePreviousAsync(), "恢复失败");
    }

    private static async Task RunUiActionAsync(AppearanceViewModel vm, Func<Task> action, string title)
    {
        try
        {
            await action();
        }
        catch (Exception ex)
        {
            System.Diagnostics.Trace.TraceError($"{title}：{ex}");
            vm.ReportError(title, ex.Message);
        }
    }
}
