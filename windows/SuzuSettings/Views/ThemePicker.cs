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
/// 绘境的资源库：“我的主题”是自己存的，“主题包”是下载和导入的，不分静态、动态还是带 3D。
/// 点一个就把它整套复制到画布上，之后改的是画布，和这个主题无关，所以不标哪个选中。
/// </summary>
public sealed class ThemePicker : UserControl
{
    private sealed record Card(GalleryThemeItem Item, GalleryMiniPreview Preview, UIElement View);

    private const double CardWidth = 220;

    /// <summary>一组卡片，空着时显示一句说明。</summary>
    private sealed class Section
    {
        public readonly TextBlock Title = new() { FontSize = 12.5, FontWeight = Microsoft.UI.Text.FontWeights.SemiBold, VerticalAlignment = VerticalAlignment.Center };
        public readonly TextBlock Empty = new() { FontSize = 12, TextWrapping = TextWrapping.Wrap };
        public readonly GridView List = new() { SelectionMode = ListViewSelectionMode.None, IsItemClickEnabled = true };

        public Section(string title, string empty)
        {
            Title.Text = title;
            Empty.Text = empty;
            AutomationProperties.SetName(List, title);
            List.ContainerContentChanging += (_, e) => e.ItemContainer.HorizontalContentAlignment = HorizontalAlignment.Stretch;
            // 卡片随面板拉宽、平分整行，宽到离理想宽度太远才增减列数
            List.SizeChanged += (_, e) =>
            {
                if (List.ItemsPanelRoot is not ItemsWrapGrid grid || e.NewSize.Width <= 0) return;
                double columns = Math.Max(1, Math.Round(e.NewSize.Width / CardWidth));
                // 按屏幕像素取整再留 3 像素：实测只剩 1 像素时，最后一张仍会被挤到下一行
                double scale = List.XamlRoot?.RasterizationScale ?? 1;
                grid.ItemWidth = Math.Floor((e.NewSize.Width * scale - 3) / columns) / scale;
            };
        }
    }

    private readonly Section _mine = new("我的主题", "调好样式后保存，就会出现在这里。");
    private readonly Section _packs = new("主题包", "可以从方寸画廊下载，或导入 ZIP 主题包。");
    private readonly Border _divider = new() { Height = 1, Margin = new Thickness(0, 4, 0, 2) };
    private readonly List<Card> _cards = new();
    private GalleryViewModel? _gallery;
    private bool _open, _built, _applying;
    private int _generation;

    public ThemePicker()
    {
        var save = new Button { Content = "保存当前主题…", FontSize = 12, Padding = new Thickness(10, 4, 10, 4), MinHeight = 26, HorizontalAlignment = HorizontalAlignment.Right };
        save.Click += (_, _) => SaveRequested?.Invoke();
        var header = new Grid();
        header.Children.Add(_mine.Title);
        header.Children.Add(save);
        var root = new StackPanel { Spacing = 10 };
        foreach (UIElement e in new UIElement[] { header, _mine.Empty, _mine.List, _divider, _packs.Title, _packs.Empty, _packs.List }) root.Children.Add(e);
        Content = root;
        foreach (Section s in new[] { _mine, _packs })
        {
            s.List.ItemClick += (_, e) => Apply(e.ClickedItem);
            s.List.Visibility = s.Empty.Visibility = Visibility.Collapsed;
        }
        Loaded += (_, _) => ApplyBrushes();
        ActualThemeChanged += (_, _) =>
        {
            ApplyBrushes();
            if (_open) Rebuild(force: true);
        };
    }

    /// <summary>点了“保存当前主题”。</summary>
    public event Action? SaveRequested;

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
        _gallery = viewModel?.Gallery;
        if (_gallery != null)
        {
            _gallery.PropertyChanged += OnGalleryChanged;
            _gallery.CardsPrepared += OnCardsPrepared;
        }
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
        _gallery = null;
        _built = false;
        if (_cards.Count == 0) return;
        Clear();
        GalleryMiniPreview.ReleaseScenes();
    }

    private async Task LoadAsync()
    {
        if (_gallery is not { } g) return;
        await g.LoadLocalAsync();
        if (_open && g == _gallery) Rebuild();
    }

    private void Clear()
    {
        _cards.Clear();
        _mine.List.Items.Clear();
        _packs.List.Items.Clear();
    }

    private async void Apply(object clicked)
    {
        if (_applying || _gallery is not { } g || _cards.Find(c => ReferenceEquals(c.View, clicked)) is not { } card) return;
        _applying = true;
        try
        {
            await g.ApplyAsync(card.Item);
        }
        finally
        {
            _applying = false;
        }
    }

    private void OnGalleryChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (_open && (e.PropertyName is null or "" or nameof(GalleryViewModel.Entries))) Rebuild();
    }

    /// <summary>可能在任意线程。</summary>
    private void OnCardsPrepared() => DispatcherQueue.TryEnqueue(() =>
    {
        if (_open) ShowImages();
    });

    private void ShowImages()
    {
        if (_gallery?.Library is not { } lib) return;
        foreach (var (item, preview, _) in _cards)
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
            ErrorLog.Write("ThemePicker", ex);
        }
    }

    /// <summary>场景要引擎出图，逐张画，不占用切页的时间。</summary>
    private void RenderScene(int generation, int index)
    {
        DispatcherQueue.TryEnqueue(DispatcherQueuePriority.Low, () =>
        {
            if (generation != _generation || _gallery is not { } g || index >= _cards.Count) return;
            var (item, preview, _) = _cards[index];
            preview.ShowScene(item.Settings, item.Folder, g.UserDir, XamlRoot?.RasterizationScale ?? 1.0);
            RenderScene(generation, index + 1);
        });
    }

    private void ApplyBrushes()
    {
        ElementTheme theme = ThemeBrushes.ThemeOf(this);
        _divider.Background = ThemeBrushes.Get("StudioDividerBrush", theme);
        foreach (Section s in new[] { _mine, _packs })
        {
            s.Title.Foreground = ThemeBrushes.Get("TextFillColorSecondaryBrush", theme);
            s.Empty.Foreground = ThemeBrushes.Get("TextFillColorTertiaryBrush", theme);
        }
    }

    private static (string, string, DateTimeOffset) KeyOf(GalleryThemeItem item) => (item.Id, item.Meta.Name, item.Meta.UpdatedAt);

    private void Rebuild(bool force = false)
    {
        if (_gallery is not { Library: { } lib } g) return;
        // 自己存的在前，和两组的显示顺序一致
        List<GalleryThemeItem> items = lib.Items.OrderBy(i => i.Meta.Source != GalleryThemeSource.Custom).ToList();
        int generation = ++_generation;
        if (force || !_built || !_cards.Select(c => KeyOf(c.Item)).SequenceEqual(items.Select(KeyOf)))
        {
            ElementTheme theme = ThemeBrushes.ThemeOf(this);
            Clear();
            foreach (GalleryThemeItem item in items)
            {
                Section section = item.Meta.Source == GalleryThemeSource.Custom ? _mine : _packs;
                var preview = new GalleryMiniPreview { Width = 280 };
                preview.ApplySettings(item.Settings);
                Border card = MakeCard(item.Meta.Name, preview, theme);
                card.ContextFlyout = ThemeMenu.Create(this, g, item);
                _cards.Add(new(item, preview, card));
                section.List.Items.Add(card);
            }
            _built = true;
            foreach (Section s in new[] { _mine, _packs })
            {
                bool any = s.List.Items.Count > 0;
                s.List.Visibility = any ? Visibility.Visible : Visibility.Collapsed;
                s.Empty.Visibility = any ? Visibility.Collapsed : Visibility.Visible;
            }
            ShowImages();
            PrepareImages(g);
        }
        RenderScene(generation, 0);
    }

    private static Border MakeCard(string name, GalleryMiniPreview preview, ElementTheme theme)
    {
        var stack = new StackPanel { Spacing = 6 };
        stack.Children.Add(new Border
        {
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
