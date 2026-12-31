using System.ComponentModel;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Navigation;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using SuzuSettings.Views;

namespace SuzuSettings.Pages;

public sealed partial class StatusPage : Page
{
    public StatusPage()
    {
        InitializeComponent();
        ActualThemeChanged += (_, _) => UpdateRouteVisuals();
        // 加载状态由输入法写入，页面打开时每秒看一次
        _poll.Tick += async (_, _) =>
        {
            if (_polling || ViewModel == null) return;
            _polling = true;
            try { await ViewModel.PollInferenceAsync(); }
            finally { _polling = false; }
        };
        Loaded += (_, _) => _poll.Start();
        Unloaded += (_, _) => _poll.Stop();
    }

    private readonly Microsoft.UI.Xaml.DispatcherTimer _poll = new() { Interval = TimeSpan.FromSeconds(1) };
    private bool _polling;

    public StatusViewModel? ViewModel { get; private set; }

    protected override void OnNavigatedTo(NavigationEventArgs e)
    {
        base.OnNavigatedTo(e);
        ViewModel = e.Parameter as StatusViewModel;
        Bindings.Update();
        if (ViewModel != null)
        {
            ViewModel.ConfirmImport = ConfirmImportAsync;
            ViewModel.PropertyChanged += OnViewModelPropertyChanged;
            UpdateRouteVisuals();
        }
    }

    private void OnViewModelPropertyChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName == nameof(StatusViewModel.CurrentRoutesSnapshot))
        {
            UpdateRouteVisuals();
        }
    }

    private void UpdateRouteVisuals()
    {
        if (ViewModel == null) return;
        NetworkRouteSnapshot snap = ViewModel.CurrentRoutesSnapshot;
        ApplyEndpointVisual(GitHubDot, GitHubStatus, snap.StatusOf(RouteEndpoint.GitHub));
        ApplyEndpointVisual(CloudflareDot, CloudflareStatus, snap.StatusOf(RouteEndpoint.Cloudflare));
        ApplyEndpointVisual(EdgeOneDot, EdgeOneStatus, snap.StatusOf(RouteEndpoint.EdgeOne));
        ApplyEndpointVisual(HuggingFaceDot, HuggingFaceStatus, snap.StatusOf(RouteEndpoint.HuggingFace));
        ApplyEndpointVisual(HfMirrorDot, HfMirrorStatus, snap.StatusOf(RouteEndpoint.HfMirror));
    }

    private static void ApplyEndpointVisual(Border dot, TextBlock label, RouteProbeStatus status)
    {
        string brushKey = status.Kind switch
        {
            RouteProbeKind.Reachable => status.LatencyMs < 400
                ? "SystemFillColorSuccessBrush"
                : "SystemFillColorCautionBrush",
            RouteProbeKind.Unreachable => "SystemFillColorCautionBrush",
            _ => "TextFillColorTertiaryBrush",
        };
        Brush brush = ThemeBrushes.Get(brushKey);
        dot.Background = brush;
        label.Foreground = status.Kind is RouteProbeKind.Reachable or RouteProbeKind.Unreachable
            ? brush
            : ThemeBrushes.Get("TextFillColorSecondaryBrush");
    }

    private Task<bool> ConfirmImportAsync() =>
        AppDialog.ConfirmAsync(this, "导入设置", "将覆盖本机的设置、候选映射和外观。", "导入");

    protected override void OnNavigatedFrom(NavigationEventArgs e)
    {
        Bindings.StopTracking();
        if (ViewModel != null) ViewModel.PropertyChanged -= OnViewModelPropertyChanged;
        base.OnNavigatedFrom(e);
    }
}
