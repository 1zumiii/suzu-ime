using System.ComponentModel;
using System.Diagnostics;
using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Navigation;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using SuzuSettings.Views;
using Windows.ApplicationModel.DataTransfer;
using Windows.Storage;
using Windows.System;

namespace SuzuSettings.Pages;

/// <summary>方寸画廊页：本地与在线外观统一浏览、筛选、拖拽排序、导入导出与更新。</summary>
public sealed partial class GalleryPage : Page
{
    private static readonly (GalleryFilter Filter, string Label)[] Filters =
    {
        (GalleryFilter.All, "全部"),
        (GalleryFilter.Official, "官方"),
        (GalleryFilter.Favorites, "收藏"),
        (GalleryFilter.Imported, "导入"),
        (GalleryFilter.Custom, "自制"),
    };

    private readonly Dictionary<string, (byte[]? Bg, byte[]? Widget, byte[]? Top)> _onlinePreviewCache = new();
    private string? _draggingId;
    private bool _navigated;

    // 本地卡片按滚动位置分批准备（缩略图和官方标识），备好一批才显示一批（同 Mac GalleryView 的 GalleryPager）
    private const int BatchSize = 16;
    private int _want = BatchSize;
    private int _shown;
    private string? _prepKey;
    private int _displayedCount;
    private bool _hasMore;

    public GalleryPage()
    {
        InitializeComponent();
        ActualThemeChanged += (_, _) => { if (_navigated) Render(); };
        // ItemsRepeater 只实例化视野附近的卡片：离已显示的末尾还有几张时就预先准备下一批（Mac 卡片的 onAppear）
        CardGrid.ElementPrepared += (_, e) =>
        {
            if (!_hasMore || e.Index < _displayedCount - 4) return;
            int want = _shown + BatchSize;
            if (want <= _want) return;
            _want = want;
            DispatcherQueue.TryEnqueue(Render);
        };
    }

    private void ResetPager()
    {
        _want = BatchSize;
        _shown = 0;
        _prepKey = null;
    }

    private void OnCardsPrepared()
    {
        if (_navigated) DispatcherQueue.TryEnqueue(Render);
    }

    private void OnSyzygyChanged()
    {
        if (_navigated) DispatcherQueue.TryEnqueue(Render);
    }

    private bool IsDark => ActualTheme == ElementTheme.Dark;

    private SolidColorBrush AccentBrush => new(IsDark
        ? (SyzygyTheme.Active ? Windows.UI.Color.FromArgb(0xFF, 0x9B, 0x7B, 0xF7) : Windows.UI.Color.FromArgb(0xFF, 0x88, 0x64, 0xF0))
        : (SyzygyTheme.Active ? Windows.UI.Color.FromArgb(0xFF, 0x73, 0x4F, 0xD9) : Windows.UI.Color.FromArgb(0xFF, 0x7B, 0x57, 0xD8)));

    private SolidColorBrush TextPrimaryBrush => new(IsDark
        ? Windows.UI.Color.FromArgb(0xF2, 0xF4, 0xF4, 0xF8)
        : Windows.UI.Color.FromArgb(0xFF, 0x1C, 0x1C, 0x22));

    private SolidColorBrush TextSecondaryBrush => new(IsDark
        ? Windows.UI.Color.FromArgb(0xFF, 0xA8, 0xA8, 0xB8)
        : Windows.UI.Color.FromArgb(0xFF, 0x56, 0x56, 0x64));

    private SolidColorBrush SubtleFillBrush => new(IsDark
        ? Windows.UI.Color.FromArgb(0x18, 0xFF, 0xFF, 0xFF)
        : Windows.UI.Color.FromArgb(0x12, 0x00, 0x00, 0x00));

    private SolidColorBrush CardFillBrush => new(IsDark
        ? Windows.UI.Color.FromArgb(0x0E, 0xFF, 0xFF, 0xFF)
        : Windows.UI.Color.FromArgb(0x9A, 0xFF, 0xFF, 0xFF));

    private SolidColorBrush CardBorderBrush(bool isActive) => isActive
        ? new SolidColorBrush(Windows.UI.Color.FromArgb(0x99, AccentBrush.Color.R, AccentBrush.Color.G, AccentBrush.Color.B))
        : new SolidColorBrush(IsDark
            ? Windows.UI.Color.FromArgb(0x1C, 0xFF, 0xFF, 0xFF)
            : Windows.UI.Color.FromArgb(0x1C, 0x00, 0x00, 0x00));

    private static SolidColorBrush WhiteBrush => new(Microsoft.UI.Colors.White);

    private SolidColorBrush BadgeFillBrush(bool official) => new(IsDark
        ? Windows.UI.Color.FromArgb(official ? (byte)0x1E : (byte)0x14, 0xFF, 0xFF, 0xFF)
        : Windows.UI.Color.FromArgb(official ? (byte)0x16 : (byte)0x0E, 0x00, 0x00, 0x00));

    // 紫底按钮一律用 AccentButtonStyle：只设 Background/Foreground 的话，悬停和按下时模板会换回默认的灰底黑字
    private static Style AccentButtonStyle => (Style)Application.Current.Resources["AccentButtonStyle"];

    private Button MakePrimaryButton(string text, bool isEnabled) => SmallButton(new Button
    {
        Content = text,
        Style = AccentButtonStyle,
        BorderThickness = new Thickness(0),
        IsEnabled = isEnabled,
    });

    public GalleryViewModel? ViewModel { get; private set; }

    protected override void OnNavigatedTo(NavigationEventArgs e)
    {
        base.OnNavigatedTo(e);
        _navigated = true;
        SyzygyTheme.Changed += OnSyzygyChanged;
        if (ViewModel != null) ViewModel.PropertyChanged -= OnViewModelPropertyChanged;
        if (ViewModel != null) ViewModel.CardsPrepared -= OnCardsPrepared;
        ViewModel = e.Parameter as GalleryViewModel;
        if (ViewModel != null)
        {
            ViewModel.PropertyChanged += OnViewModelPropertyChanged;
            ViewModel.CardsPrepared += OnCardsPrepared;
        }
        ResetPager();
        Render();
    }

    protected override void OnNavigatedFrom(NavigationEventArgs e)
    {
        _navigated = false;
        SyzygyTheme.Changed -= OnSyzygyChanged;
        _draggingId = null;
        DropOverlay.Visibility = Visibility.Collapsed;
        if (ViewModel != null)
        {
            ViewModel.PropertyChanged -= OnViewModelPropertyChanged;
            ViewModel.CardsPrepared -= OnCardsPrepared;
        }
        base.OnNavigatedFrom(e);
    }

    private void OnViewModelPropertyChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (!_navigated) return;
        if (e.PropertyName == nameof(GalleryViewModel.Filter)) ResetPager();
        if (e.PropertyName is nameof(GalleryViewModel.Entries)
            or nameof(GalleryViewModel.Filter)
            or nameof(GalleryViewModel.Counts)
            or nameof(GalleryViewModel.IsBusy)
            or nameof(GalleryViewModel.OnlineError)
            or nameof(GalleryViewModel.OnlineLoading))
        {
            DispatcherQueue.TryEnqueue(Render);
        }
    }

    // ---------------------------------------------------------------- 渲染

    private void Render()
    {
        if (ViewModel is not { } vm) return;

        bool busy = vm.IsBusy;
        SaveCurrentButton.IsEnabled = !busy;
        ImportButton.IsEnabled = !busy;
        SourceButton.IsEnabled = !busy;

        RenderFilterBar(vm);
        RenderOnlineStatus(vm);

        // 本地卡片：有磁盘缓存的当场读出（只读小 JSON，不解码图片），没缓存的等后台准备好再显示
        List<GalleryThemeItem> locals = vm.Entries.Where(en => en.Local != null).Select(en => en.Local!).ToList();
        ThemeLibrary? lib = vm.Library;
        int cachedPrefix = lib == null ? 0 : locals.Take(_want).TakeWhile(lib.LoadCachedCard).Count();
        int limit = Math.Max(_shown, cachedPrefix);
        var shownIds = new HashSet<string>(
            locals.Take(limit).Where(i => lib?.IsPrepared(i.Id) == true).Select(i => i.Id), StringComparer.Ordinal);
        bool hasMore = limit < locals.Count;

        List<UIElement> cards = new();
        Dictionary<string, GalleryCatalogTheme> updatesByLocalId = BuildUpdateMap(vm);
        foreach (GalleryEntry entry in vm.Entries)
        {
            if (entry.Local is { } local)
            {
                // 分批还没轮到的本地卡片先不出现；已在显示范围内但还没备好的（刚下载完）照常占位，预览处显示骨架
                if (!shownIds.Contains(local.Id) && hasMore) break;
                updatesByLocalId.TryGetValue(local.Id, out GalleryCatalogTheme? update);
                cards.Add(BuildLocalCard(vm, local, update, busy));
            }
            else if (entry.Online is { } remote)
            {
                cards.Add(BuildOnlineCard(vm, remote, busy));
            }
        }
        _displayedCount = cards.Count;
        _hasMore = hasMore;

        bool empty = locals.Count == 0 && vm.Entries.Count == 0;
        CardGrid.ItemsSource = cards;
        CardGrid.Visibility = cards.Count > 0 ? Visibility.Visible : Visibility.Collapsed;
        // 只在第一批还没备好时转圈；之后靠滚动预取，不再看到转圈
        CardsSpinner.IsActive = hasMore && shownIds.Count == 0;
        CardsSpinner.Visibility = CardsSpinner.IsActive ? Visibility.Visible : Visibility.Collapsed;
        EmptyState.Visibility = empty ? Visibility.Visible : Visibility.Collapsed;
        if (empty) RenderEmptyState(vm);

        PrepareWanted(vm, locals);
    }

    /// <summary>准备前 _want 张（新增、更新、覆盖的外观也在这里补），备好后才显示；首批出来后再核对其余外观的官方标识。</summary>
    private async void PrepareWanted(GalleryViewModel vm, List<GalleryThemeItem> locals)
    {
        int target = Math.Min(locals.Count, _want);
        string key = $"{vm.Filter}|{_want}|{string.Join(",", locals.Select(i => i.Id))}";
        if (key == _prepKey) return;
        _prepKey = key;
        try
        {
            await vm.PrepareCardsAsync(locals.Take(target));
        }
        catch (Exception ex) when (ThemeLibrary.IsLibraryError(ex))
        {
            Models.ErrorLog.Write("GalleryPrep", ex);
        }
        if (!_navigated || key != _prepKey) return;   // 筛选已切换或又要更多：交给新的一轮
        _shown = Math.Max(_shown, target);
        Render();
        vm.StartVerification();
    }

    private Dictionary<string, GalleryCatalogTheme> BuildUpdateMap(GalleryViewModel vm)
    {
        var map = new Dictionary<string, GalleryCatalogTheme>(StringComparer.Ordinal);
        if (vm.Library == null) return map;
        foreach (GalleryCatalogTheme theme in vm.Online.Themes)
        {
            if (vm.StatusOf(theme) is OnlineThemeStatus.UpdateAvailable u)
                map[u.LocalId] = theme;
        }
        return map;
    }

    private void RenderFilterBar(GalleryViewModel vm)
    {
        FilterBar.Children.Clear();
        Brush subtleBg = SubtleFillBrush;
        Brush textPrimary = TextPrimaryBrush;
        Brush textSecondary = TextSecondaryBrush;
        Brush white = WhiteBrush;

        foreach (var (filter, label) in Filters)
        {
            bool selected = vm.Filter == filter;
            int count = vm.Counts.TryGetValue(filter, out int c) ? c : 0;
            if (filter == GalleryFilter.All)
                count = vm.Entries.Count;
            else if (filter == GalleryFilter.Official && vm.Library != null)
                count += vm.Online.Themes.Count(t => t.ClaimsOfficial && OnlineGallery.LocalItem(t, vm.Library) == null);

            var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 5 };
            row.Children.Add(new TextBlock
            {
                Text = label,
                FontSize = 13,
                FontWeight = selected ? FontWeights.SemiBold : FontWeights.Normal,
                Foreground = selected ? white : textPrimary,
            });
            row.Children.Add(new TextBlock
            {
                Text = count.ToString(),
                FontSize = 11,
                VerticalAlignment = VerticalAlignment.Center,
                Foreground = selected ? new SolidColorBrush(Windows.UI.Color.FromArgb(0xD8, 0xFF, 0xFF, 0xFF)) : textSecondary,
            });

            var btn = new Button
            {
                Content = row,
                Padding = new Thickness(12, 4, 12, 4),
                CornerRadius = new CornerRadius(14),
                BorderThickness = new Thickness(0),
            };
            if (selected) btn.Style = AccentButtonStyle;
            else btn.Background = subtleBg;
            GalleryFilter captured = filter;
            btn.Click += (_, _) => vm.Filter = captured;
            FilterBar.Children.Add(btn);
        }
    }

    private void RenderOnlineStatus(GalleryViewModel vm)
    {
        if (vm.OnlineLoading)
        {
            OnlineStatusRow.Visibility = Visibility.Visible;
            OnlineSpinner.IsActive = true;
            OnlineSpinner.Visibility = Visibility.Visible;
            OnlineErrorIcon.Visibility = Visibility.Collapsed;
            OnlineRetryButton.Visibility = Visibility.Collapsed;
            OnlineStatusText.Text = "正在读取在线画廊…";
        }
        else if (!string.IsNullOrEmpty(vm.OnlineError))
        {
            OnlineStatusRow.Visibility = Visibility.Visible;
            OnlineSpinner.IsActive = false;
            OnlineSpinner.Visibility = Visibility.Collapsed;
            OnlineErrorIcon.Visibility = Visibility.Visible;
            OnlineRetryButton.Visibility = Visibility.Visible;
            OnlineStatusText.Text = $"无法连接在线画廊：{vm.OnlineError}";
        }
        else
        {
            OnlineStatusRow.Visibility = Visibility.Collapsed;
            OnlineSpinner.IsActive = false;
        }
    }

    private void RenderEmptyState(GalleryViewModel vm)
    {
        (EmptyTitle.Text, EmptySubtitle.Text) = vm.Filter switch
        {
            GalleryFilter.Official => ("还没有已验证的官方外观", "从在线画廊下载的官方外观会显示在这里。"),
            GalleryFilter.Favorites => ("还没有收藏的外观", "点击卡片上的星标即可收藏常用外观。"),
            GalleryFilter.Imported => ("还没有导入的外观", "导入的外观包会独立保存在本地，随时切换。"),
            GalleryFilter.Custom => ("还没有自制外观", "在方寸绘境调整好样式后，保存即可在此管理。"),
            _ => ("还没有收藏的外观", "导入 ZIP 外观包，或把方寸绘境中调好的样式保存下来。"),
        };
    }

    // ---------------------------------------------------------------- 本地卡片

    private UIElement BuildLocalCard(GalleryViewModel vm, GalleryThemeItem item, GalleryCatalogTheme? update, bool busy)
    {
        bool isActive = vm.IsActive(item);
        bool isOfficial = vm.IsOfficial(item);
        string author = vm.DisplayAuthor(item);
        bool prepared = vm.Library?.IsPrepared(item.Id) == true;
        GalleryPreviewMedia media = vm.Library?.Preview(item) ?? GalleryPreviewMedia.Empty;
        bool isAnimated = prepared && media.Animated;

        var preview = new GalleryMiniPreview();
        preview.ApplySettings(item.Settings);
        if (prepared) preview.SetLocalImages(media.Background, media.Widget, media.FrameTop);

        var previewHost = new Grid();
        previewHost.Children.Add(preview);
        // 缩略图还没备好（刚下载完等）：预览处显示骨架，不先画默认外观再换
        if (!prepared) previewHost.Children.Add(MakeSkeleton());
        if (isActive)
        {
            previewHost.Children.Add(MakePill("当前使用", AccentBrush,
                WhiteBrush, HorizontalAlignment.Left, VerticalAlignment.Top));
        }
        if (isAnimated)
        {
            previewHost.Children.Add(MakePill("动态", new SolidColorBrush(Windows.UI.Color.FromArgb(0x28, 0xFF, 0xFF, 0xFF)),
                new SolidColorBrush(Windows.UI.Color.FromArgb(0xC8, 0xFF, 0xFF, 0xFF)), HorizontalAlignment.Right, VerticalAlignment.Top));
        }

        // 标题行
        var titleRow = new Grid { ColumnSpacing = 6, Height = 22 };
        titleRow.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        titleRow.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        titleRow.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        var leftInfo = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6, VerticalAlignment = VerticalAlignment.Center };
        leftInfo.Children.Add(new TextBlock
        {
            Text = item.Meta.Name,
            FontSize = 13,
            FontWeight = FontWeights.SemiBold,
            Foreground = TextPrimaryBrush,
            TextTrimming = TextTrimming.CharacterEllipsis,
            MaxWidth = 140,
            VerticalAlignment = VerticalAlignment.Center,
        });
        if (isOfficial || !string.IsNullOrEmpty(author))
            leftInfo.Children.Add(MakeAuthorBadge(author, isOfficial, isOfficial ? "已通过官方完整性校验" : "未验证作者身份"));
        titleRow.Children.Add(leftInfo);

        var favBtn = new Button
        {
            Padding = new Thickness(4),
            Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent),
            BorderThickness = new Thickness(0),
            IsEnabled = !busy,
            Content = new FontIcon
            {
                Glyph = item.Meta.Favorite ? "\uE735" : "\uE734",
                FontSize = 13,
                Foreground = item.Meta.Favorite
                    ? new SolidColorBrush(Windows.UI.Color.FromArgb(0xFF, 0xE6, 0xB8, 0x00))
                    : TextSecondaryBrush,
            },
        };
        ToolTipService.SetToolTip(favBtn, item.Meta.Favorite ? "取消收藏" : "收藏");
        favBtn.Click += async (_, _) => await vm.ToggleFavoriteAsync(item);
        Grid.SetColumn(favBtn, 1);
        titleRow.Children.Add(favBtn);

        string sourceLabel = item.Meta.Source switch
        {
            GalleryThemeSource.Imported => "导入",
            GalleryThemeSource.Gallery => "画廊",
            _ => "自制",
        };
        var sourceBadge = new Border
        {
            Padding = new Thickness(6, 2, 6, 2),
            CornerRadius = new CornerRadius(10),
            VerticalAlignment = VerticalAlignment.Center,
            Background = SubtleFillBrush,
            Child = new TextBlock
            {
                Text = sourceLabel,
                FontSize = 11,
                Foreground = TextSecondaryBrush,
            },
        };
        Grid.SetColumn(sourceBadge, 2);
        titleRow.Children.Add(sourceBadge);

        // 按钮行
        var actionRow = new Grid { ColumnSpacing = 6, Height = 26 };
        actionRow.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        actionRow.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        actionRow.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        var leftActions = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6 };
        var applyBtn = MakePrimaryButton(isActive ? "重新应用" : "应用", !busy);
        applyBtn.Click += async (_, _) => await vm.ApplyAsync(item);
        leftActions.Children.Add(applyBtn);

        if (update != null)
        {
            var updateBtn = SmallButton(new Button
            {
                Content = "更新",
                IsEnabled = !busy,
            });
            ToolTipService.SetToolTip(updateBtn, $"在线画廊有新版本 {update.Version}");
            updateBtn.Click += async (_, _) => await vm.InstallOnlineAsync(update);
            leftActions.Children.Add(updateBtn);
        }
        actionRow.Children.Add(leftActions);

        var moreBtn = new Button
        {
            Padding = new Thickness(6, 4, 6, 4),
            Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent),
            BorderThickness = new Thickness(0),
            IsEnabled = !busy,
            Content = new FontIcon { Glyph = "\uE712", FontSize = 14, Foreground = TextSecondaryBrush },
        };
        ToolTipService.SetToolTip(moreBtn, "更多操作");
        var menu = new MenuFlyout();
        var renameItem = new MenuFlyoutItem { Text = "重命名…" };
        renameItem.Click += async (_, _) =>
        {
            if (await GalleryDialogs.ShowRenameAsync(XamlRoot, item.Meta.Name) is string name)
                await vm.RenameAsync(item, name);
        };
        var overwriteItem = new MenuFlyoutItem { Text = "用当前外观覆盖" };
        overwriteItem.Click += async (_, _) => await vm.OverwriteAsync(item);
        var exportItem = new MenuFlyoutItem { Text = "导出外观包…" };
        exportItem.Click += async (_, _) =>
        {
            if (WindowPickerService.Shared is { } pickers && await pickers.PickThemeSaveFileAsync(item.Meta.Name) is string path)
                await vm.ExportAsync(item, path);
        };
        var revealItem = new MenuFlyoutItem { Text = "在资源管理器中显示" };
        revealItem.Click += (_, _) => RevealFolder(item.Folder);
        var deleteItem = new MenuFlyoutItem { Text = "删除" };
        deleteItem.Click += async (_, _) =>
        {
            if (await GalleryDialogs.ConfirmDeleteAsync(XamlRoot, item.Meta.Name))
                await vm.DeleteAsync(item);
        };

        menu.Items.Add(renameItem);
        menu.Items.Add(overwriteItem);
        menu.Items.Add(new MenuFlyoutSeparator());
        menu.Items.Add(exportItem);
        if (item.Meta.Source == GalleryThemeSource.Custom)
        {
            var shareItem = new MenuFlyoutItem { Text = "去画廊分享…" };
            shareItem.Click += async (_, _) => await Launcher.LaunchUriAsync(OnlineGallery.ShareUrl);
            menu.Items.Add(shareItem);
        }
        menu.Items.Add(revealItem);
        menu.Items.Add(new MenuFlyoutSeparator());
        menu.Items.Add(deleteItem);
        moreBtn.Flyout = menu;
        Grid.SetColumn(moreBtn, 2);
        actionRow.Children.Add(moreBtn);

        var body = new StackPanel { Spacing = 10 };
        body.Children.Add(previewHost);
        body.Children.Add(titleRow);
        body.Children.Add(actionRow);

        var card = new Border
        {
            CornerRadius = new CornerRadius(8),
            Padding = new Thickness(12),
            BorderThickness = new Thickness(isActive ? 1.5 : 1),
            BorderBrush = CardBorderBrush(isActive),
            Background = CardFillBrush,
            Child = body,
            CanDrag = !busy,
            AllowDrop = true,
            Tag = item.Id,
        };

        // 拖拽排序：拖动中只改内存，松手写一次排序文件（G15），结束时清理 _draggingId（G7）
        card.DragStarting += (_, args) =>
        {
            _draggingId = item.Id;
            card.Opacity = 0.55;
            args.Data.RequestedOperation = DataPackageOperation.Move;
            args.Data.SetText($"suzu-theme:{item.Id}");
        };
        card.DropCompleted += (_, _) =>
        {
            card.Opacity = 1.0;
            if (_draggingId != null)
            {
                _draggingId = null;
                vm.EndDrag();
            }
        };
        card.DragOver += (_, args) =>
        {
            if (_draggingId == null) return;
            args.AcceptedOperation = DataPackageOperation.Move;
            args.Handled = true;
            if (_draggingId != item.Id) vm.Move(_draggingId, item.Id);
        };
        card.Drop += (_, args) =>
        {
            if (_draggingId == null) return;
            args.Handled = true;
            _draggingId = null;
            vm.EndDrag();
        };

        return card;
    }

    // ---------------------------------------------------------------- 在线卡片

    private UIElement BuildOnlineCard(GalleryViewModel vm, GalleryCatalogTheme theme, bool busy)
    {
        bool official = theme.ClaimsOfficial;
        var preview = new GalleryMiniPreview();
        preview.ApplySettings(theme.Appearance);

        var previewHost = new Grid();
        previewHost.Children.Add(preview);
        // 在线预览图还没下好：骨架盖住，下好后再揭开（同 Mac OnlineThemeCard 的 loading）
        Border skeleton = MakeSkeleton();
        previewHost.Children.Add(skeleton);
        LoadOnlinePreview(vm, theme, preview, skeleton);
        if (theme.Animated)
        {
            previewHost.Children.Add(MakePill("动态", new SolidColorBrush(Windows.UI.Color.FromArgb(0x28, 0xFF, 0xFF, 0xFF)),
                new SolidColorBrush(Windows.UI.Color.FromArgb(0xC8, 0xFF, 0xFF, 0xFF)), HorizontalAlignment.Right, VerticalAlignment.Top));
        }

        var titleRow = new Grid { ColumnSpacing = 6, Height = 22 };
        titleRow.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        titleRow.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        var leftInfo = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6, VerticalAlignment = VerticalAlignment.Center };
        leftInfo.Children.Add(new TextBlock
        {
            Text = theme.Name,
            FontSize = 13,
            FontWeight = FontWeights.SemiBold,
            Foreground = TextPrimaryBrush,
            TextTrimming = TextTrimming.CharacterEllipsis,
            MaxWidth = 140,
            VerticalAlignment = VerticalAlignment.Center,
        });
        leftInfo.Children.Add(MakeAuthorBadge(theme.Author, official,
            official ? "官方外观，下载后会再次校验内容" : "未验证作者身份"));
        titleRow.Children.Add(leftInfo);

        var onlineBadge = new Border
        {
            Padding = new Thickness(6, 2, 6, 2),
            CornerRadius = new CornerRadius(10),
            VerticalAlignment = VerticalAlignment.Center,
            Background = SubtleFillBrush,
            Child = new TextBlock
            {
                Text = "在线",
                FontSize = 11,
                Foreground = TextSecondaryBrush,
            },
        };
        Grid.SetColumn(onlineBadge, 1);
        titleRow.Children.Add(onlineBadge);

        var actionRow = new Grid { ColumnSpacing = 6, Height = 26 };
        actionRow.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        actionRow.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        actionRow.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        OnlineThemeStatus status = vm.StatusOf(theme);
        switch (status)
        {
            case OnlineThemeStatus.NotInstalled:
                var dlBtn = MakePrimaryButton("下载", !busy);
                dlBtn.Click += async (_, _) => await vm.InstallOnlineAsync(theme);
                actionRow.Children.Add(dlBtn);
                break;
            case OnlineThemeStatus.UpdateAvailable u:
                var upBtn = MakePrimaryButton("更新", !busy);
                ToolTipService.SetToolTip(upBtn, $"本地版本 {u.From}");
                upBtn.Click += async (_, _) => await vm.InstallOnlineAsync(theme);
                actionRow.Children.Add(upBtn);
                break;
            case OnlineThemeStatus.Installed:
                actionRow.Children.Add(new TextBlock
                {
                    Text = "已下载",
                    FontSize = 12,
                    VerticalAlignment = VerticalAlignment.Center,
                    Foreground = TextSecondaryBrush,
                });
                break;
            case OnlineThemeStatus.NeedsAppUpdate req:
                actionRow.Children.Add(new TextBlock
                {
                    Text = $"需要 Suzu {req.MinVersion} 或更新版本",
                    FontSize = 12,
                    VerticalAlignment = VerticalAlignment.Center,
                    Foreground = TextSecondaryBrush,
                });
                break;
        }

        var metaText = new TextBlock
        {
            Text = $"v{theme.Version} · {FormatSize(theme.PackageSize)}",
            FontSize = 11,
            VerticalAlignment = VerticalAlignment.Center,
            Foreground = TextSecondaryBrush,
        };
        Grid.SetColumn(metaText, 2);
        actionRow.Children.Add(metaText);

        var body = new StackPanel { Spacing = 10 };
        body.Children.Add(previewHost);
        body.Children.Add(titleRow);
        body.Children.Add(actionRow);

        return new Border
        {
            CornerRadius = new CornerRadius(8),
            Padding = new Thickness(12),
            BorderThickness = new Thickness(1),
            BorderBrush = CardBorderBrush(false),
            Background = CardFillBrush,
            Child = body,
        };
    }

    private async void LoadOnlinePreview(GalleryViewModel vm, GalleryCatalogTheme theme, GalleryMiniPreview preview, UIElement skeleton)
    {
        try
        {
            if (!_onlinePreviewCache.TryGetValue(theme.Id, out var imgs))
            {
                imgs = await vm.Online.FetchPreviewsAsync(theme);
                _onlinePreviewCache[theme.Id] = imgs;
            }
            if (_navigated) await preview.SetOnlineImagesAsync(imgs.Bg, imgs.Widget, imgs.Top);
        }
        catch (Exception)
        {
            // 预览图失败时保持纯色候选框预览
        }
        skeleton.Visibility = Visibility.Collapsed;
    }

    /// <summary>预览处的骨架：与迷你预览同大小的淡色块，盖住还没备好的预览。</summary>
    private Border MakeSkeleton() => new()
    {
        Height = GalleryMiniPreview.PreviewHeight,
        CornerRadius = new CornerRadius(GalleryMiniPreview.PreviewCornerRadius),
        Background = new SolidColorBrush(IsDark
            ? Windows.UI.Color.FromArgb(0xFF, 0x2A, 0x2A, 0x31)
            : Windows.UI.Color.FromArgb(0xFF, 0xEC, 0xEC, 0xF1)),
        Child = new ProgressRing { IsActive = true, Width = 18, Height = 18, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center },
    };

    // ---------------------------------------------------------------- UI 辅助

    /// <summary>卡片里的小按钮：对应 Mac 的 controlSize(.small)，字 12、高 26，圆角用 Windows 原生的 4。</summary>
    private static T SmallButton<T>(T b) where T : Control
    {
        b.FontSize = 12;
        b.Height = 26;
        b.MinHeight = 0;
        b.Padding = new Thickness(10, 0, 10, 1);
        b.CornerRadius = new CornerRadius(4);
        b.VerticalAlignment = VerticalAlignment.Center;
        return b;
    }

    private static Border MakePill(string text, Brush bg, Brush fg, HorizontalAlignment h, VerticalAlignment v) => new()
    {
        Background = bg,
        CornerRadius = new CornerRadius(10),
        Padding = new Thickness(7, 2, 7, 2),
        Margin = new Thickness(8),
        HorizontalAlignment = h,
        VerticalAlignment = v,
        IsHitTestVisible = false,
        Child = new TextBlock { Text = text, FontSize = 11, FontWeight = FontWeights.SemiBold, Foreground = fg },
    };

    private Border MakeAuthorBadge(string author, bool official, string tooltip)
    {
        Brush accent = AccentBrush;
        Brush secondary = TextSecondaryBrush;
        var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 3 };
        row.Children.Add(new FontIcon
        {
            Glyph = official ? "\uE73E" : "\uE77B",
            FontSize = 10,
            Foreground = official ? accent : secondary,
            VerticalAlignment = VerticalAlignment.Center,
        });
        if (!string.IsNullOrEmpty(author))
        {
            row.Children.Add(new TextBlock
            {
                Text = author,
                FontSize = 11,
                Foreground = official ? TextPrimaryBrush : secondary,
                TextTrimming = TextTrimming.CharacterEllipsis,
                MaxWidth = 84,
                VerticalAlignment = VerticalAlignment.Center,
            });
        }
        var badge = new Border
        {
            Padding = new Thickness(5, 1, 5, 1),
            CornerRadius = new CornerRadius(10),
            Background = BadgeFillBrush(official),
            Child = row,
            VerticalAlignment = VerticalAlignment.Center,
        };
        ToolTipService.SetToolTip(badge, tooltip);
        return badge;
    }

    private static string FormatSize(long bytes) => bytes switch
    {
        < 1024 => $"{bytes} B",
        < 1024 * 1024 => $"{bytes / 1024.0:F0} KB",
        _ => $"{bytes / (1024.0 * 1024.0):F1} MB",
    };

    private static void RevealFolder(string folder)
    {
        try
        {
            if (Directory.Exists(folder))
                Process.Start(new ProcessStartInfo("explorer.exe", $"\"{folder}\"") { UseShellExecute = true });
        }
        catch (Exception)
        {
        }
    }

    // ---------------------------------------------------------------- 事件

    private async void Import_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is not { } vm || WindowPickerService.Shared is not { } pickers) return;
        IReadOnlyList<string> paths = await pickers.PickThemeOpenFilesAsync();
        if (paths.Count > 0) await vm.ImportAsync(paths, applySingle: true);
    }

    private async void SaveCurrent_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is not { } vm) return;
        if (await GalleryDialogs.ShowSaveAsync(XamlRoot, vm.DefaultSaveName) is { } res)
            await vm.SaveCurrentAsync(res.Name, res.Author);
    }

    private async void Source_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is not { } vm) return;
        var (applied, url) = await GalleryDialogs.ShowSourceAsync(XamlRoot, vm.Online, vm.Online.Themes.Count, vm.OnlineError);
        if (applied) await vm.SetSourceAsync(url);
    }

    private async void OnlineRetry_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is { } vm) await vm.LoadOnlineAsync();
    }

    // ---------------------------------------------------------------- 拖入 ZIP

    private void Page_DragOver(object sender, DragEventArgs e)
    {
        if (_draggingId != null) return;
        if (!e.DataView.Contains(StandardDataFormats.StorageItems)) return;
        e.AcceptedOperation = DataPackageOperation.Copy;
        DropOverlay.Visibility = Visibility.Visible;
    }

    private void Page_DragLeave(object sender, DragEventArgs e)
    {
        DropOverlay.Visibility = Visibility.Collapsed;
    }

    private async void Page_Drop(object sender, DragEventArgs e)
    {
        DropOverlay.Visibility = Visibility.Collapsed;
        if (_draggingId != null)
        {
            _draggingId = null;
            ViewModel?.EndDrag();
            return;
        }
        if (ViewModel is not { } vm || !e.DataView.Contains(StandardDataFormats.StorageItems)) return;
        IReadOnlyList<IStorageItem> items = await e.DataView.GetStorageItemsAsync();
        List<string> paths = items.OfType<StorageFile>().Select(f => f.Path).ToList();
        if (paths.Count > 0) await vm.ImportAsync(paths, applySingle: true);
    }
}
