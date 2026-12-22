using System.ComponentModel;
using System.Runtime.InteropServices.WindowsRuntime;
using System.Text.Json;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using Microsoft.UI.Xaml.Navigation;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using SuzuSettings.Views;
using Windows.UI;

namespace SuzuSettings.Pages;

/// <summary>方寸绘境：共用的实时预览，下面是“基础样式”“个性装饰”两页表单。</summary>
public sealed partial class AppearancePage : Page
{
    public AppearancePage()
    {
        InitializeComponent();
        ActualThemeChanged += (_, _) =>
        {
            SyncSystemTheme();
            ApplyBackdrop();
        };
        FrontLayer.WidgetMoved += (left, width, boxWidth, yUp) => ViewModel?.MoveWidget(left, width, boxWidth, yUp);
    }

    public AppearanceViewModel? ViewModel { get; private set; }
    private bool _nativePreviewQueued;
    private WriteableBitmap? _nativeBitmap;
    private Microsoft.UI.Dispatching.DispatcherQueueTimer? _previewAnimTimer;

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
        BasicForm.Attach(ViewModel);
        DecorForm.Attach(ViewModel);
        QueueNativePreview();
        UpdatePreviewAnimTimer();
    }

    // Frame 每次导航都会新建页面，而视图模型是同一个。离开时停掉 x:Bind 的监听，
    // 否则已卸载的旧页面仍会响应视图模型的变更（外观页因此出现过越界崩溃）。
    protected override void OnNavigatedFrom(NavigationEventArgs e)
    {
        StopPreviewAnimTimer();
        NativePreviewRenderer.Release();
        if (ViewModel != null)
        {
            ViewModel.PropertyChanged -= OnViewModelPropertyChanged;
        }
        Bindings.StopTracking();
        BasicForm.Detach();
        DecorForm.Detach();
        base.OnNavigatedFrom(e);
    }

    private void OnViewModelPropertyChanged(object? sender, PropertyChangedEventArgs e)
    {
        QueueNativePreview();
        UpdatePreviewAnimTimer();
    }

    /// <summary>上一帧预览的底板是否在动（场景里有运动，或实验光场），由原生渲染器给出。</summary>
    private bool _previewAnimated;

    private void UpdatePreviewAnimTimer()
    {
        bool shouldAnimate = NativePreviewRenderer.IsAvailable && ViewModel is not null &&
            (_previewAnimated ||
             (ViewModel.DecorationsEnabled && ViewModel.ToSettings().Extras.Flag("background_scroll")));
        if (!shouldAnimate)
        {
            StopPreviewAnimTimer();
            return;
        }
        if (_previewAnimTimer is null)
        {
            _previewAnimTimer = DispatcherQueue.CreateTimer();
            _previewAnimTimer.Interval = TimeSpan.FromMilliseconds(33);
            _previewAnimTimer.IsRepeating = true;
            _previewAnimTimer.Tick += (_, _) => RefreshNativePreview();
        }
        if (!_previewAnimTimer.IsRunning)
        {
            _previewAnimTimer.Start();
        }
    }

    private void StopPreviewAnimTimer()
    {
        if (_previewAnimTimer is not null)
        {
            _previewAnimTimer.Stop();
        }
    }

    private void QueueNativePreview()
    {
        if (!NativePreviewRenderer.IsAvailable || ViewModel is null || _nativePreviewQueued) return;
        _nativePreviewQueued = true;
        DispatcherQueue.TryEnqueue(() =>
        {
            _nativePreviewQueued = false;
            RefreshNativePreview();
        });
    }

    private void RefreshNativePreview()
    {
        if (ViewModel is not { } vm || !NativePreviewRenderer.IsAvailable)
        {
            NativePreviewHost.Visibility = Visibility.Collapsed;
            FallbackPreviewHost.Visibility = Visibility.Visible;
            return;
        }
        double scale = XamlRoot?.RasterizationScale ?? 1.0;
        if (scale <= 0.0) scale = 1.0;
        uint dpi = (uint)Math.Max(96, Math.Round(96.0 * scale));
        string json = JsonSerializer.Serialize(AppearanceFormat.ToFlat(vm.ToSettings()));
        if (!NativePreviewRenderer.TryRender(json, vm.UserDir, dpi, vm.SystemIsDark, vm.EffectivePageSize, out var frame) ||
            frame is null)
        {
            NativePreviewHost.Visibility = Visibility.Collapsed;
            FallbackPreviewHost.Visibility = Visibility.Visible;
            return;
        }

        if (_nativeBitmap is null || _nativeBitmap.PixelWidth != frame.FullWidth || _nativeBitmap.PixelHeight != frame.FullHeight)
        {
            _nativeBitmap = new WriteableBitmap(frame.FullWidth, frame.FullHeight);
            NativePreviewImage.Source = _nativeBitmap;
        }
        using (Stream stream = _nativeBitmap.PixelBuffer.AsStream())
        {
            stream.Write(frame.PbgraPixels, 0, frame.PbgraPixels.Length);
        }
        _nativeBitmap.Invalidate();
        NativePreviewImage.Width = frame.FullWidth / scale;
        NativePreviewImage.Height = frame.FullHeight / scale;
        NativePreviewHost.Visibility = Visibility.Visible;
        FallbackPreviewHost.Visibility = Visibility.Collapsed;
        vm.SceneFailed = frame.SceneFailed;
        if (_previewAnimated != frame.Animated)
        {
            _previewAnimated = frame.Animated;
            UpdatePreviewAnimTimer();
        }
    }

    /// <summary>“跟随系统”时预览按设置程序当前的深浅色画。</summary>
    private void SyncSystemTheme()
    {
        if (ViewModel != null) ViewModel.SystemIsDark = ThemeBrushes.IsDark(this);
    }

    // ---------------------------------------------------------------- 预览

    /// <summary>装饰层按候选框的实际大小重画（背景图在边框内侧，边缘装饰和挂件以候选框外缘为准）。</summary>
    private void Panel_SizeChanged(object sender, SizeChangedEventArgs e)
    {
        Thickness b = PanelBorder.BorderThickness;
        BackLayer.SetBox(Math.Max(0, e.NewSize.Width - b.Left - b.Right), Math.Max(0, e.NewSize.Height - b.Top - b.Bottom));
        FrontLayer.SetBox(e.NewSize.Width, e.NewSize.Height);
    }

    /// <summary>预览背景：跟随系统、浅色、深色（Mac 的 PreviewBackdrop），只影响预览区底色。</summary>
    private void Backdrop_Changed(object sender, SelectionChangedEventArgs e) => ApplyBackdrop();

    private void ApplyBackdrop()
    {
        if (Backdrop == null || BackdropBox == null) return;
        Backdrop.Background = BackdropBox.SelectedIndex switch
        {
            1 => new SolidColorBrush(Color.FromArgb(0xFF, 0xE8, 0xE5, 0xDD)),
            2 => new SolidColorBrush(Color.FromArgb(0xFF, 0x24, 0x24, 0x24)),
            _ => ThemeBrushes.IsDark(this)
                ? (Brush)Application.Current.Resources["LayerOnMicaBaseAltFillColorDefaultBrush"]
                : new SolidColorBrush(Color.FromArgb(0xFF, 0xE8, 0xE5, 0xDD)),
        };
    }

    /// <summary>有自定义描边时按四边粗细画，否则只在系统默认阴影下画 1 px 配色边框（与候选框相同）。</summary>
    public static Thickness BorderFor(PanelLook look) =>
        look.HasBorder ? new Thickness(look.Left, look.Top, look.Right, look.Bottom)
        : look.PaletteBorder ? new Thickness(1) : new Thickness(0);

    public static Brush BorderBrushFor(PanelLook look, string paletteBorder) =>
        UiConverters.HexBrush(look.HasBorder ? look.BorderColor : paletteBorder);

    /// <summary>选中候选的阴影：四周外扩 outset，再按偏移移动（向右、向下为正）。</summary>
    public static Thickness ShadowMargin(double outset, double x, double y) =>
        new(-outset + x, -outset + y, -outset - x, -outset - y);

    public static Visibility HasText(string text) =>
        string.IsNullOrEmpty(text) ? Visibility.Collapsed : Visibility.Visible;

    // ---------------------------------------------------------------- 两页

    private void BasicTab_Checked(object sender, RoutedEventArgs e)
    {
        if (ViewModel != null) ViewModel.ShowDecorationPage = false;
    }

    private void DecorTab_Checked(object sender, RoutedEventArgs e)
    {
        if (ViewModel != null) ViewModel.ShowDecorationPage = true;
    }

    private void Preset_Click(object sender, RoutedEventArgs e)
    {
        if (sender is FrameworkElement { Tag: AppearancePreset preset })
        {
            ViewModel?.ApplyPresetCommand.Execute(preset);
        }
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
