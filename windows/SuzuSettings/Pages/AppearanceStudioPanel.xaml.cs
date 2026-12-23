using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Pages;

/// <summary>绘境画布下面的面板，由 <see cref="AppearancePage"/> 放置。</summary>
public sealed partial class AppearanceStudioPanel : UserControl
{
    public AppearanceStudioPanel()
    {
        InitializeComponent();
    }

    public AppearanceViewModel? ViewModel { get; private set; }

    public static Thickness Indent(int level) => new(level * 20, 0, 0, 0);
    public static string Chevron(bool expanded) => expanded ? "\uE70D" : "\uE76C";
    public static double Dim(bool shown) => shown ? 1 : 0.5;
    public static double TrackDotOpacity(bool active) => active ? 1 : 0.18;
    public static string Eye(bool shown) => shown ? "\uE7B3" : "\uED1A";

    public void Attach(AppearanceViewModel? viewModel)
    {
        ViewModel = viewModel;
        Bindings.Update();
        Scenes.Attach(viewModel);
        Packages.Attach(viewModel);
        if (viewModel != null) viewModel.PropertyChanged += OnViewModelChanged;
    }

    public void Detach()
    {
        if (ViewModel != null) ViewModel.PropertyChanged -= OnViewModelChanged;
        Scenes.Detach();
        Packages.Detach();
        Bindings.StopTracking();
    }

    /// <summary>在画布上点选后，把对应的一行滚到看得见的地方。</summary>
    private void OnViewModelChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName == nameof(AppearanceViewModel.SelectedElementIndex) && ViewModel is { } vm)
            StructureView.ScrollIntoView(vm.Structure[vm.SelectedElementIndex]);
    }

    private void Tab_Checked(object sender, RoutedEventArgs e)
    {
        if (MotionView is null) return;   // 初始化期间
        StructureView.Visibility = sender == StructureTab ? Visibility.Visible : Visibility.Collapsed;
        LibraryView.Visibility = sender == LibraryTab ? Visibility.Visible : Visibility.Collapsed;
        MotionView.Visibility = sender == MotionTab ? Visibility.Visible : Visibility.Collapsed;
        bool libraryOpen = sender == LibraryTab;
        Scenes.IsOpen = libraryOpen;
        Packages.IsOpen = libraryOpen;
    }

    private void Eye_Click(object sender, RoutedEventArgs e)
    {
        if (sender is FrameworkElement { Tag: StructureItem item }) item.Toggle();
    }

    private void Expand_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is { } vm) vm.SceneExpanded = !vm.SceneExpanded;
    }

    private void Preset_Click(object sender, RoutedEventArgs e)
    {
        if (sender is FrameworkElement { Tag: AppearancePreset preset }) ViewModel?.ApplyPresetCommand.Execute(preset);
    }

    /// <summary>新建后转到结构标签，接着往里加东西。</summary>
    private void NewScene_Click(object sender, RoutedEventArgs e)
    {
        ViewModel?.NewScene();
        StructureTab.IsChecked = true;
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
