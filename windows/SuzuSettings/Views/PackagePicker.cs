using System.ComponentModel;
using Microsoft.UI.Dispatching;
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
    private readonly GridView _list = new() { SelectionMode = ListViewSelectionMode.Single, SingleSelectionFollowsFocus = false, IsItemClickEnabled = true };
    private readonly Border _divider = new() { Height = 1, Margin = new Thickness(0, 4, 0, 2) };
    private readonly TextBlock _title = new() { Text = "外观包", FontSize = 12.5, FontWeight = Microsoft.UI.Text.FontWeights.SemiBold };
    private readonly List<(GalleryThemeItem Item, GalleryMiniPreview Preview)> _cards = new();
    private AppearanceViewModel? _vm;
    private GalleryViewModel? _gallery;
    private bool _open, _syncing, _applying, _syncQueued;
    private int _generation;

    public PackagePicker()
    {
        AutomationProperties.SetName(_list, "外观包");
        _list.ItemClick += (_, e) => Apply(_list.Items.IndexOf(e.ClickedItem));
        _list.SelectionChanged += (_, _) =>
        {
            if (!_syncing) Apply(_list.SelectedIndex);
        };
        _root.Children.Add(_divider);
        _root.Children.Add(_title);
        _root.Children.Add(_list);
        Content = _root;
        Loaded += (_, _) => ApplyBrushes();
        ActualThemeChanged += (_, _) =>
        {
            ApplyBrushes();
            if (_open) Rebuild(force: true);
        };
    }

    public bool IsOpen
    {
        get => _open;
        set
        {
            if (_open == value) return;
            _open = value;
            if (value) _ = LoadAsync();
            else _generation++;
        }
    }

    public void Attach(AppearanceViewModel? viewModel)
    {
        Detach();
        _vm = viewModel;
        _gallery = viewModel?.Gallery;
        if (_gallery != null)
        {
            _gallery.PropertyChanged += OnGalleryChanged;
            _gallery.CardsPrepared += OnCardsPrepared;
        }
        if (_vm != null) _vm.PropertyChanged += OnAppearanceChanged;
        if (_open) _ = LoadAsync();
    }

    public void Detach()
    {
        _generation++;
        if (_gallery != null)
        {
            _gallery.PropertyChanged -= OnGalleryChanged;
            _gallery.CardsPrepared -= OnCardsPrepared;
        }
        if (_vm != null) _vm.PropertyChanged -= OnAppearanceChanged;
        _gallery = null;
        _vm = null;
        if (_cards.Count == 0) return;
        _syncing = true;
        _cards.Clear();
        _list.Items.Clear();
        _syncing = false;
        GalleryMiniPreview.ReleaseScenes();
    }

    private async Task LoadAsync()
    {
        if (_gallery is not { } g) return;
        await g.LoadLocalAsync();
        if (_open && g == _gallery) Rebuild();
    }

    /// <summary>点击会同时引出 ItemClick 和 SelectionChanged，只套用一次。</summary>
    private async void Apply(int index)
    {
        if (_applying || _gallery is not { } g || index < 0 || index >= _cards.Count) return;
        _applying = true;
        try
        {
            GalleryThemeItem item = _cards[index].Item;
            g.SyncActive();
            if (!g.IsActive(item)) await g.ApplyAsync(item);
        }
        finally
        {
            _applying = false;
            SyncSelection();
        }
    }

    private void OnGalleryChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (_open && (e.PropertyName is null or "" or nameof(GalleryViewModel.Entries))) Rebuild();
    }

    /// <summary>拖滑块时通知很密，合并到空闲时对一次。</summary>
    private void OnAppearanceChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (!_open || _syncQueued) return;
        _syncQueued = DispatcherQueue.TryEnqueue(DispatcherQueuePriority.Low, () =>
        {
            _syncQueued = false;
            if (_applying) return;
            _gallery?.SyncActive();
            SyncSelection();
        });
    }

    /// <summary>可能在任意线程。</summary>
    private void OnCardsPrepared() => DispatcherQueue.TryEnqueue(() =>
    {
        if (_open) ShowImages();
    });

    private void SyncSelection()
    {
        if (_gallery is not { } g) return;
        _syncing = true;
        _list.SelectedIndex = _cards.FindIndex(c => g.IsActive(c.Item));
        _syncing = false;
    }

    private void ShowImages()
    {
        if (_gallery?.Library is not { } lib) return;
        foreach (var (item, preview) in _cards)
        {
            if (!lib.LoadCachedCard(item)) continue;
            GalleryPreviewMedia media = lib.Preview(item);
            preview.SetLocalImages(media.Background, media.Widget, media.FrameTop);
        }
    }

    private async void PrepareImages(GalleryViewModel g)
    {
        try
        {
            await g.PrepareCardsAsync(_cards.Select(c => c.Item).ToList());
        }
        catch (Exception ex) when (ThemeLibrary.IsLibraryError(ex))
        {
            ErrorLog.Write("PackagePicker", ex);
        }
    }

    /// <summary>场景要引擎出图，逐张画，不占用切页的时间。</summary>
    private void RenderScene(int generation, int index)
    {
        DispatcherQueue.TryEnqueue(DispatcherQueuePriority.Low, () =>
        {
            if (generation != _generation || _gallery is not { } g || index >= _cards.Count) return;
            var (item, preview) = _cards[index];
            preview.ShowScene(item.Settings, item.Folder, g.UserDir, XamlRoot?.RasterizationScale ?? 1.0);
            RenderScene(generation, index + 1);
        });
    }

    private void ApplyBrushes()
    {
        ElementTheme theme = ThemeBrushes.ThemeOf(this);
        _divider.Background = ThemeBrushes.Get("StudioDividerBrush", theme);
        _title.Foreground = ThemeBrushes.Get("TextFillColorSecondaryBrush", theme);
    }

    private static (string, string, DateTimeOffset) KeyOf(GalleryThemeItem item) => (item.Id, item.Meta.Name, item.Meta.UpdatedAt);

    private void Rebuild(bool force = false)
    {
        if (_gallery is not { } g) return;
        IReadOnlyList<GalleryThemeItem> items = g.Library?.Items ?? Array.Empty<GalleryThemeItem>();
        _root.Visibility = items.Count > 0 ? Visibility.Visible : Visibility.Collapsed;
        int generation = ++_generation;
        if (force || !_cards.Select(c => KeyOf(c.Item)).SequenceEqual(items.Select(KeyOf)))
        {
            ElementTheme theme = ThemeBrushes.ThemeOf(this);
            _syncing = true;
            _cards.Clear();
            _list.Items.Clear();
            foreach (GalleryThemeItem item in items)
            {
                var preview = new GalleryMiniPreview { Width = 280 };
                preview.ApplySettings(item.Settings);
                _cards.Add((item, preview));
                _list.Items.Add(MakeCard(item.Meta.Name, preview, theme));
            }
            _syncing = false;
            ShowImages();
            PrepareImages(g);
        }
        SyncSelection();
        RenderScene(generation, 0);
    }

    private static Border MakeCard(string name, GalleryMiniPreview preview, ElementTheme theme)
    {
        var stack = new StackPanel { Spacing = 6 };
        stack.Children.Add(new Border
        {
            Height = 64,
            CornerRadius = new CornerRadius(6),
            Background = ThemeBrushes.Get("StudioCanvasCardBrush", theme),
            Padding = new Thickness(4, 2, 4, 2),
            Child = new Viewbox { Stretch = Stretch.Uniform, Child = preview },
        });
        stack.Children.Add(new TextBlock
        {
            Text = name,
            FontSize = 12,
            HorizontalAlignment = HorizontalAlignment.Center,
            TextTrimming = TextTrimming.CharacterEllipsis,
        });
        var card = new Border
        {
            Width = 166,
            CornerRadius = new CornerRadius(8),
            BorderThickness = new Thickness(1),
            Background = ThemeBrushes.Get("StudioSceneCardBrush", theme),
            BorderBrush = ThemeBrushes.Get("StudioDividerBrush", theme),
            Padding = new Thickness(6, 6, 6, 8),
            Child = stack,
        };
        AutomationProperties.SetName(card, name);
        return card;
    }
}
