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
/// 绘境的主题库，顶栏的快速切换也用它：“我的主题”是自己存的，“主题包”是下载和导入的，不分静态、动态还是带 3D。
/// 点开“我的主题”后改的就是它，自动保存；主题包只读，改动放在临时画布（固定第一格），另存才成为一张卡片。
/// </summary>
public sealed class ThemePicker : UserControl
{
    private sealed class Card
    {
        public required GalleryThemeItem Item { get; set; }
        public required GalleryMiniPreview Preview { get; init; }
        public required Border View { get; init; }
    }

    private const double WideCard = 220, CompactCard = 190;

    /// <summary>一组卡片，空着时显示一句说明。</summary>
    private sealed class Section
    {
        public readonly TextBlock Title = new() { FontSize = 12.5, FontWeight = Microsoft.UI.Text.FontWeights.SemiBold, VerticalAlignment = VerticalAlignment.Center };
        public readonly TextBlock Empty = new() { FontSize = 12, TextWrapping = TextWrapping.Wrap };
        public readonly GridView List = new() { SelectionMode = ListViewSelectionMode.None, IsItemClickEnabled = true };

        public double CardWidth = WideCard;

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

    private readonly Section _mine = new("我的主题", "");
    private readonly Section _packs = new("主题包", "可从方寸画廊下载主题包，或导入本地 ZIP 主题包。");
    private readonly TextBlock _readOnly = new() { Text = "主题包为只读，修改仅作用于临时画布。", FontSize = 12, VerticalAlignment = VerticalAlignment.Bottom, TextTrimming = TextTrimming.CharacterEllipsis };
    private readonly Border _divider = new() { Height = 1, Margin = new Thickness(0, 4, 0, 2) };
    private readonly List<Card> _cards = new();
    private GalleryViewModel? _gallery;
    private bool _open, _built, _applying;
    private int _generation;

    private readonly Grid _header = new();
    private bool _compact;

    /// <summary>顶栏弹层里用的样子：卡片小一号，不放另存按钮，也不显示空着的那一组。</summary>
    public bool Compact
    {
        get => _compact;
        set
        {
            _compact = value;
            _mine.CardWidth = _packs.CardWidth = value ? CompactCard : WideCard;
            _packs.Title.Text = value ? "主题包（只读）" : "主题包";
            _divider.Visibility = _readOnly.Visibility = value ? Visibility.Collapsed : Visibility.Visible;
            if (value) _header.Children.RemoveAt(1);
        }
    }

    public ThemePicker()
    {
        var save = new Button { Content = "另存为我的主题…", FontSize = 12, Padding = new Thickness(10, 4, 10, 4), MinHeight = 26, HorizontalAlignment = HorizontalAlignment.Right };
        save.Click += (_, _) => SaveRequested?.Invoke();
        _header.Children.Add(_mine.Title);
        _header.Children.Add(save);
        var packs = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
        packs.Children.Add(_packs.Title);
        packs.Children.Add(_readOnly);
        var root = new StackPanel { Spacing = 10 };
        foreach (UIElement e in new UIElement[] { _header, _mine.List, _divider, packs, _packs.Empty, _packs.List }) root.Children.Add(e);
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

    /// <summary>点了“另存为我的主题”。</summary>
    public event Action? SaveRequested;

    /// <summary>点了一张卡片，已经换上。</summary>
    public event Action? Picked;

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
        NativePreviewRenderer.Release();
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
            Picked?.Invoke();
        }
        finally
        {
            _applying = false;
        }
    }

    private void OnGalleryChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (!_open) return;
        if (e.PropertyName is null or "" or nameof(GalleryViewModel.Entries)) Rebuild();
        else if (e.PropertyName == nameof(GalleryViewModel.ActiveId)) ShowActive();
    }

    /// <summary>可能在任意线程。</summary>
    private void OnCardsPrepared() => DispatcherQueue.TryEnqueue(() =>
    {
        if (_open) ShowImages();
    });

    private void ShowImages()
    {
        if (_gallery?.Library is not { } lib) return;
        foreach (Card card in _cards)
        {
            if (!lib.LoadCachedCard(card.Item)) continue;
            GalleryPreviewMedia media = lib.Preview(card.Item);
            card.Preview.SetLocalImages(media.Background, media.Widget, media.FrameTop);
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

    /// <summary>卡片由引擎出图，逐张画，不占用切页的时间。</summary>
    private void RenderScene(int generation, int index)
    {
        DispatcherQueue.TryEnqueue(DispatcherQueuePriority.Low, () =>
        {
            if (generation != _generation || _gallery is not { } g || index >= _cards.Count) return;
            GalleryThemeItem item = _cards[index].Item;
            _cards[index].Preview.ShowRendered(item.Settings, item.Folder, g.UserDir, XamlRoot?.RasterizationScale ?? 1.0);
            RenderScene(generation, index + 1);
        });
    }

    private void ApplyBrushes()
    {
        ElementTheme theme = ThemeBrushes.ThemeOf(this);
        _divider.Background = ThemeBrushes.Get("StudioDividerBrush", theme);
        foreach (Section s in new[] { _mine, _packs })
        {
            s.Title.Foreground = _readOnly.Foreground = ThemeBrushes.Get("TextFillColorSecondaryBrush", theme);
            s.Empty.Foreground = ThemeBrushes.Get("TextFillColorTertiaryBrush", theme);
        }
    }

    private void Rebuild(bool force = false)
    {
        if (_gallery is not { Library: { } lib } g) return;
        // 临时画布固定第一格，然后是自己存的
        List<GalleryThemeItem> items = lib.Items.OrderBy(i => i.Meta.Source != GalleryThemeSource.Custom).ToList();
        if (lib.Scratch is { } scratch) items.Insert(0, scratch);
        int generation = ++_generation;
        if (force || !_built || !_cards.Select(c => (c.Item.Id, c.Item.Meta.Name)).SequenceEqual(items.Select(i => (i.Id, i.Meta.Name))))
        {
            ElementTheme theme = ThemeBrushes.ThemeOf(this);
            Clear();
            if (lib.Scratch == null && !_compact) _mine.List.Items.Add(MakeEmptyScratch(theme));
            foreach (GalleryThemeItem item in items)
            {
                Section section = item.Meta.Source == GalleryThemeSource.Custom ? _mine : _packs;
                var preview = new GalleryMiniPreview { Width = 280 };
                preview.ApplySettings(item.Settings);
                Border card = MakeCard(item.Meta.Name, preview, theme);
                card.ContextFlyout = ThemeMenu.Create(this, g, item, () => SaveRequested?.Invoke());
                _cards.Add(new() { Item = item, Preview = preview, View = card });
                section.List.Items.Add(card);
            }
            _built = true;
            bool any = _packs.List.Items.Count > 0;
            bool own = _mine.List.Items.Count > 0;
            _header.Visibility = _mine.List.Visibility = own ? Visibility.Visible : Visibility.Collapsed;
            _packs.List.Visibility = any ? Visibility.Visible : Visibility.Collapsed;
            _packs.Empty.Visibility = any || _compact ? Visibility.Collapsed : Visibility.Visible;
            _packs.Title.Visibility = any || !_compact ? Visibility.Visible : Visibility.Collapsed;
            ShowImages();
            PrepareImages(g);
        }
        else
        {
            // 自动保存只改内容：就地换，卡片不闪
            bool changed = false;
            for (int i = 0; i < items.Count; i++)
            {
                bool same = _cards[i].Item.Meta.UpdatedAt == items[i].Meta.UpdatedAt;
                _cards[i].Item = items[i];
                if (same) continue;
                changed = true;
                _cards[i].Preview.ApplySettings(items[i].Settings);
            }
            if (changed)
            {
                ShowImages();
                PrepareImages(g);
            }
        }
        ShowActive();
        RenderScene(generation, 0);
    }

    /// <summary>描出当前使用的那张。</summary>
    private void ShowActive()
    {
        ElementTheme theme = ThemeBrushes.ThemeOf(this);
        foreach (Card card in _cards)
        {
            bool active = card.Item.Id == _gallery?.ActiveId;
            card.View.BorderBrush = ThemeBrushes.Get(active ? "AccentFillColorDefaultBrush" : "StudioDividerBrush", theme);
            card.View.BorderThickness = new Thickness(active ? 2 : 1);
            card.View.Padding = active ? new Thickness(5, 5, 5, 7) : new Thickness(6, 6, 6, 8);   // 描边变粗，内容不动
            AutomationProperties.SetName(card.View, active ? card.Item.Meta.Name + "，当前使用" : card.Item.Meta.Name);
        }
    }

    private static Border MakeEmptyScratch(ElementTheme theme)
    {
        var frame = new Grid { MinHeight = 72 };
        frame.Children.Add(new Microsoft.UI.Xaml.Shapes.Rectangle
        {
            RadiusX = 6, RadiusY = 6, StrokeThickness = 1, StrokeDashArray = new DoubleCollection { 4, 3 },
            Stroke = ThemeBrushes.Get("TextFillColorTertiaryBrush", theme),
        });
        frame.Children.Add(new TextBlock
        {
            Text = "修改主题包后，临时画布将在此处显示。", FontSize = 12, TextWrapping = TextWrapping.Wrap, TextAlignment = TextAlignment.Center,
            HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(10, 6, 10, 6),
            Foreground = ThemeBrushes.Get("TextFillColorSecondaryBrush", theme),
        });
        var stack = new StackPanel { Spacing = 6 };
        stack.Children.Add(frame);
        stack.Children.Add(new TextBlock
        {
            Text = "临时画布", FontSize = 12, HorizontalAlignment = HorizontalAlignment.Center,
            Foreground = ThemeBrushes.Get("TextFillColorSecondaryBrush", theme),
        });
        return new Border { Padding = new Thickness(7, 7, 7, 9), Child = stack };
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
