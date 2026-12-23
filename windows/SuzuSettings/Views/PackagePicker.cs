using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Views;

/// <summary>
/// 绘境资源库里已安装的方寸画廊外观包（对齐 Mac 的 GalleryPackagesSection）：
/// 每张卡片与 <see cref="ScenePicker"/> 同尺寸，点击直接套用。
/// </summary>
public sealed class PackagePicker : UserControl
{
    private readonly StackPanel _root = new() { Spacing = 10, Visibility = Visibility.Collapsed };
    private readonly GridView _list = new() { SelectionMode = ListViewSelectionMode.Single };
    private readonly List<GalleryThemeItem> _items = new();
    private AppearanceViewModel? _vm;
    private GalleryViewModel? _gallery;
    private bool _open;
    private bool _syncing;
    private CancellationTokenSource? _loadCts;

    public PackagePicker()
    {
        AutomationProperties.SetName(_list, "外观包");
        _list.SelectionChanged += async (_, _) =>
        {
            if (_syncing || _gallery is not { } g) return;
            int idx = _list.SelectedIndex;
            if (idx < 0 || idx >= _items.Count) return;
            GalleryThemeItem item = _items[idx];
            if (g.IsActive(item)) return;
            await g.ApplyAsync(item);
            SyncSelection();
        };

        var divider = new Border { Height = 1, Margin = new Thickness(0, 4, 0, 2) };
        var title = new TextBlock { Text = "外观包", FontSize = 12.5, FontWeight = Microsoft.UI.Text.FontWeights.SemiBold };
        _root.Children.Add(divider);
        _root.Children.Add(title);
        _root.Children.Add(_list);
        Content = _root;

        ActualThemeChanged += (_, _) =>
        {
            divider.Background = ThemeBrushes.Get("StudioDividerBrush", ThemeBrushes.ThemeOf(this));
            title.Foreground = ThemeBrushes.Get("TextFillColorSecondaryBrush", ThemeBrushes.ThemeOf(this));
            if (_open) Rebuild();
        };
        Loaded += (_, _) =>
        {
            divider.Background = ThemeBrushes.Get("StudioDividerBrush", ThemeBrushes.ThemeOf(this));
            title.Foreground = ThemeBrushes.Get("TextFillColorSecondaryBrush", ThemeBrushes.ThemeOf(this));
        };
    }

    public bool IsOpen
    {
        get => _open;
        set
        {
            if (_open == value) return;
            _open = value;
            if (value) _ = LoadAndRebuildAsync();
            else CancelLoad();
        }
    }

    public void Attach(AppearanceViewModel? viewModel)
    {
        Detach();
        _vm = viewModel;
        _gallery = viewModel?.Gallery;
        if (_gallery != null) _gallery.PropertyChanged += OnGalleryChanged;
        if (_vm != null) _vm.PropertyChanged += OnAppearanceChanged;
        if (_open) _ = LoadAndRebuildAsync();
    }

    public void Detach()
    {
        CancelLoad();
        if (_gallery != null) _gallery.PropertyChanged -= OnGalleryChanged;
        if (_vm != null) _vm.PropertyChanged -= OnAppearanceChanged;
        _gallery = null;
        _vm = null;
    }

    private void CancelLoad()
    {
        _loadCts?.Cancel();
        _loadCts?.Dispose();
        _loadCts = null;
    }

    private void OnGalleryChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (!_open) return;
        if (e.PropertyName is nameof(GalleryViewModel.Entries) or null or "") Rebuild();
    }

    private void OnAppearanceChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (!_open) return;
        if (e.PropertyName is nameof(AppearanceViewModel.SceneIndex) or null or "") SyncSelection();
    }

    private async Task LoadAndRebuildAsync()
    {
        if (_gallery is not { } g) return;
        CancelLoad();
        var cts = _loadCts = new CancellationTokenSource();
        try
        {
            if (g.Library == null) await g.ActivateAsync(cts.Token);
            if (!cts.IsCancellationRequested && _open) Rebuild();
        }
        catch (OperationCanceledException)
        {
        }
    }

    private void SyncSelection()
    {
        if (_gallery is not { } g) return;
        _syncing = true;
        int activeIdx = _items.FindIndex(g.IsActive);
        _list.SelectedIndex = activeIdx;
        _syncing = false;
    }

    private void Rebuild()
    {
        if (_gallery is not { Library: { } lib } g)
        {
            _root.Visibility = Visibility.Collapsed;
            return;
        }
        IReadOnlyList<GalleryThemeItem> items = lib.Items;
        if (items.Count == 0)
        {
            _root.Visibility = Visibility.Collapsed;
            return;
        }
        _root.Visibility = Visibility.Visible;

        ElementTheme theme = ThemeBrushes.ThemeOf(this);
        Brush cardBg = ThemeBrushes.Get("StudioSceneCardBrush", theme);
        Brush cardBorder = ThemeBrushes.Get("StudioDividerBrush", theme);
        Brush thumbBg = ThemeBrushes.Get("StudioCanvasCardBrush", theme);
        double scale = XamlRoot?.RasterizationScale ?? 1.0;

        _syncing = true;
        _items.Clear();
        _list.Items.Clear();

        foreach (GalleryThemeItem item in items)
        {
            _items.Add(item);
            GalleryPreviewMedia media = lib.Preview(item);
            var preview = new GalleryMiniPreview { Width = 280 };
            preview.ApplySettings(item.Settings);
            bool isScene = preview.ShowScene(item.Settings, item.Folder, g.UserDir, scale);
            if (!isScene) preview.SetLocalImages(media.Background, media.Widget, media.FrameTop);

            var thumbBox = new Border
            {
                Height = 64,
                CornerRadius = new CornerRadius(6),
                Background = thumbBg,
                Padding = new Thickness(4, 2, 4, 2),
                Child = new Viewbox { Stretch = Stretch.Uniform, Child = preview },
            };
            var stack = new StackPanel { Spacing = 6 };
            stack.Children.Add(thumbBox);
            stack.Children.Add(new TextBlock
            {
                Text = item.Meta.Name,
                FontSize = 12,
                HorizontalAlignment = HorizontalAlignment.Center,
                TextTrimming = TextTrimming.CharacterEllipsis,
            });
            var card = new Border
            {
                Width = 166,
                CornerRadius = new CornerRadius(8),
                BorderThickness = new Thickness(1),
                Background = cardBg,
                BorderBrush = cardBorder,
                Padding = new Thickness(6, 6, 6, 8),
                Child = stack,
            };
            AutomationProperties.SetName(card, item.Meta.Name);
            _list.Items.Add(card);
        }
        _syncing = false;
        SyncSelection();
    }
}
