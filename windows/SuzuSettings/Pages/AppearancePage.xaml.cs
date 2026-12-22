using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Navigation;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using SuzuSettings.Views;

namespace SuzuSettings.Pages;

/// <summary>方寸绘境：左边是可以点选的画布，右边是选中元素的设置。</summary>
public sealed partial class AppearancePage : Page
{
    private const double SideBySideWidth = 720;   // 比这窄时设置放到画布下面

    public AppearancePage()
    {
        InitializeComponent();
        ActualThemeChanged += (_, _) => SyncSystemTheme();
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
    }

    // Frame 每次导航都会新建页面，而视图模型是同一个。离开时停掉 x:Bind 的监听，
    // 否则已卸载的旧页面仍会响应视图模型的变更（外观页因此出现过越界崩溃）。
    protected override void OnNavigatedFrom(NavigationEventArgs e)
    {
        if (ViewModel != null) ViewModel.PropertyChanged -= OnViewModelPropertyChanged;
        Stage.Detach();
        Inspector.Detach();
        Bindings.StopTracking();
        base.OnNavigatedFrom(e);
    }

    private void OnViewModelPropertyChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName == nameof(AppearanceViewModel.SelectedElement))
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
        InspectorColumn.Width = new GridLength(side ? 340 : 0);
        CanvasRow.Height = new GridLength(side ? 1 : 2, GridUnitType.Star);
        InspectorRow.Height = side ? new GridLength(0) : new GridLength(3, GridUnitType.Star);
        Root.ColumnSpacing = side ? 12 : 0;
        Root.RowSpacing = side ? 0 : 12;
        Grid.SetColumn(InspectorCard, side ? 1 : 0);
        Grid.SetRow(InspectorCard, side ? 0 : 1);
    }

    private void Zoom_Changed(object sender, SelectionChangedEventArgs e)
    {
        if (Stage != null) Stage.Zoom = ZoomBox.SelectedIndex switch { 1 => 1.5, 2 => 2, _ => 1 };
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

    /// <summary>正在输入框里打字时，把快捷键留给输入框自己。</summary>
    private bool RunHistory(System.Windows.Input.ICommand? command)
    {
        if (command is null || FocusManager.GetFocusedElement(XamlRoot) is TextBox) return false;
        if (command.CanExecute(null)) command.Execute(null);
        return true;
    }

    // ---------------------------------------------------------------- 外观包

    private void ThemeMenu_Opening(object sender, object e)
    {
        RestoreItem.Visibility = ViewModel?.CanRestorePrevious == true ? Visibility.Visible : Visibility.Collapsed;
        SaveToGalleryItem.Visibility = ViewModel?.SaveToGallery != null ? Visibility.Visible : Visibility.Collapsed;
        OpenGalleryItem.Visibility = ViewModel?.OpenGallery != null ? Visibility.Visible : Visibility.Collapsed;
    }

    private async void SaveToGallery_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is not { SaveToGallery: { } save } vm) return;
        string defaultName = vm.DefaultGallerySaveName?.Invoke() ?? "我的外观";
        if (await GalleryDialogs.ShowSaveAsync(XamlRoot, defaultName) is { } res)
            await RunUiActionAsync(vm, () => save(res.Name, res.Author), "保存失败");
    }

    // 官方外观不再随程序内置，改从方寸画廊下载（同 Mac）
    private void OpenGallery_Click(object sender, RoutedEventArgs e) => ViewModel?.OpenGallery?.Invoke();

    private async void ImportTheme_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is not { } vm || WindowPickerService.Shared is not { } pickers) return;
        await RunUiActionAsync(vm, async () =>
        {
            if (await pickers.PickThemeOpenFileAsync() is string path) await vm.ImportThemeAsync(path);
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
