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
            or nameof(GalleryViewModel.DownloadingId)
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
            previewHost.Children.Add(MakeBadge("\uE73E", "当前使用", AccentBrush, WhiteBrush, HorizontalAlignment.Left));
        }
        if (isAnimated)
        {
            previewHost.Children.Add(MakeMotionBadge());
        }

        var favBtn = new Button
        {
            Width = 28,
            Height = 28,
            Padding = new Thickness(0),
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

        string sourceLabel = item.Meta.Source switch
        {
            GalleryThemeSource.Imported => "导入",
            GalleryThemeSource.Gallery => "来自画廊",
            _ => "自制",
        };
        var leftActions = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6, VerticalAlignment = VerticalAlignment.Center };
        var applyBtn = MakePrimaryButton(isActive ? "重新应用" : "应用", !busy);
        applyBtn.Click += async (_, _) => await vm.ApplyAsync(item);
        leftActions.Children.Add(applyBtn);

        if (update != null && vm.DownloadingId == update.Id)
        {
            leftActions.Children.Insert(0, MakeDownloading());
        }
        else if (update != null)
        {
            var updateBtn = SmallButton(new Button
            {
                Content = "更新",
                IsEnabled = !busy,
            });
            ToolTipService.SetToolTip(updateBtn, $"在线画廊有新版本 {update.Version}");
            updateBtn.Click += async (_, _) => await vm.InstallOnlineAsync(update);
            leftActions.Children.Insert(0, updateBtn);
        }

        var moreBtn = new Button
        {
            Width = 28,
            Height = 28,
            Padding = new Thickness(0),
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

        var tools = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 0, VerticalAlignment = VerticalAlignment.Center };
        tools.Children.Add(favBtn);
        tools.Children.Add(moreBtn);

        var body = new StackPanel { Spacing = 10 };
        body.Children.Add(previewHost);
        body.Children.Add(MakeInfoBlock(item.Meta.Name, MakeMetaLine(author, isOfficial,
            isOfficial ? "已通过官方完整性校验" : "未验证作者身份", sourceLabel), tools, leftActions));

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
            previewHost.Children.Add(MakeMotionBadge());
        }

        var actions = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6, VerticalAlignment = VerticalAlignment.Center };

        // 下载中只显示进度，不出按钮
        bool downloading = vm.DownloadingId == theme.Id;
        if (downloading) actions.Children.Add(MakeDownloading());
        OnlineThemeStatus? status = downloading ? null : vm.StatusOf(theme);
        switch (status)
        {
            case OnlineThemeStatus.NotInstalled:
                var dlBtn = MakePrimaryButton("下载", !busy);
                dlBtn.Click += async (_, _) => await vm.InstallOnlineAsync(theme);
                actions.Children.Add(dlBtn);
                break;
            case OnlineThemeStatus.UpdateAvailable u:
                var upBtn = MakePrimaryButton("更新", !busy);
                ToolTipService.SetToolTip(upBtn, $"本地版本 {u.From}");
                upBtn.Click += async (_, _) => await vm.InstallOnlineAsync(theme);
                actions.Children.Add(upBtn);
                break;
            case OnlineThemeStatus.Installed:
                actions.Children.Add(new TextBlock
                {
                    Text = "已下载",
                    FontSize = 12,
                    VerticalAlignment = VerticalAlignment.Center,
                    Foreground = TextSecondaryBrush,
                });
                break;
            case OnlineThemeStatus.NeedsAppUpdate req:
                actions.Children.Add(new TextBlock
                {
                    Text = $"需要 Suzu {req.MinVersion} 或更新版本",
                    FontSize = 12,
                    VerticalAlignment = VerticalAlignment.Center,
                    Foreground = TextSecondaryBrush,
                });
                break;
        }

        var body = new StackPanel { Spacing = 10 };
        body.Children.Add(previewHost);
        body.Children.Add(MakeInfoBlock(theme.Name, MakeMetaLine(theme.Author, official,
            official ? "官方外观，下载后会再次校验内容" : "未验证作者身份",
            $"v{theme.Version}", FormatSize(theme.PackageSize)), null, actions));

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
            // 下过的预览图和解码过的图片都有缓存：已缓存时这里同步走完，骨架当帧就撤掉，不闪
            var imgs = await vm.OnlinePreviewsAsync(theme);
            if (_navigated)
                await preview.SetOnlineImagesAsync(GalleryViewModel.OnlinePreviewKey(vm.Online, theme), imgs.Background, imgs.Widget, imgs.FrameTop);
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

    /// <summary>正在下载：小转圈 + “正在下载…”，替换那张卡片上的下载/更新按钮。</summary>
    private UIElement MakeDownloading()
    {
        var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6, VerticalAlignment = VerticalAlignment.Center };
        row.Children.Add(new ProgressRing { IsActive = true, Width = 14, Height = 14, MinWidth = 0, MinHeight = 0 });
        row.Children.Add(new TextBlock { Text = "正在下载…", FontSize = 12, Foreground = TextSecondaryBrush, VerticalAlignment = VerticalAlignment.Center });
        return row;
    }

    /// <summary>预览左上角、右上角的小标记：图标 + 字，圆角与按钮一致（4），压在预览图上。</summary>
    private static Border MakeBadge(string glyph, string text, Brush bg, Brush fg, HorizontalAlignment h)
    {
        var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 4 };
        row.Children.Add(new FontIcon { Glyph = glyph, FontSize = 10, Foreground = fg, VerticalAlignment = VerticalAlignment.Center });
        row.Children.Add(new TextBlock { Text = text, FontSize = 11, FontWeight = FontWeights.SemiBold, Foreground = fg, VerticalAlignment = VerticalAlignment.Center });
        return new Border
        {
            Background = bg,
            CornerRadius = new CornerRadius(4),
            Padding = new Thickness(6, 2, 7, 3),
            Margin = new Thickness(8),
            HorizontalAlignment = h,
            VerticalAlignment = VerticalAlignment.Top,
            IsHitTestVisible = false,
            Child = row,
        };
    }

    /// <summary>“动态”：外观里有动图或滚动背景。深色半透明底，压在任何预览图上都看得清。</summary>
    private static Border MakeMotionBadge()
    {
        Border b = MakeBadge("\uE768", "动态",
            new SolidColorBrush(Windows.UI.Color.FromArgb(0x8C, 0x00, 0x00, 0x00)),
            new SolidColorBrush(Windows.UI.Color.FromArgb(0xE6, 0xFF, 0xFF, 0xFF)), HorizontalAlignment.Right);
        ToolTipService.SetToolTip(b, "包含动图或滚动背景");
        return b;
    }

    /// <summary>
    /// 卡片文字区（两行）：
    ///   名称 ………………………… 收藏 ⋯
    ///   ✓ 作者 · 来源/版本 ……… [按钮]
    /// 作者和来源、版本合成一行淡色小字，不再各自套胶囊；在线卡片靠“下载”按钮自明，不另挂“在线”标签。
    /// </summary>
    private Grid MakeInfoBlock(string name, UIElement meta, UIElement? tools, UIElement actions)
    {
        var grid = new Grid { RowSpacing = 4, ColumnSpacing = 8 };
        grid.RowDefinitions.Add(new RowDefinition { Height = new GridLength(28) });
        grid.RowDefinitions.Add(new RowDefinition { Height = new GridLength(28) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        grid.Children.Add(new TextBlock
        {
            Text = name,
            FontSize = 14,
            FontWeight = FontWeights.SemiBold,
            Foreground = TextPrimaryBrush,
            TextTrimming = TextTrimming.CharacterEllipsis,
            VerticalAlignment = VerticalAlignment.Center,
        });
        if (tools is FrameworkElement t)
        {
            t.HorizontalAlignment = HorizontalAlignment.Right;
            t.Margin = new Thickness(0, 0, -6, 0);   // 图标按钮自带内边距，往右收齐到卡片内容边
            Grid.SetColumn(t, 1);
            grid.Children.Add(t);
        }
        Grid.SetRow((FrameworkElement)meta, 1);
        grid.Children.Add(meta);
        Grid.SetRow((FrameworkElement)actions, 1);
        Grid.SetColumn((FrameworkElement)actions, 1);
        grid.Children.Add(actions);
        return grid;
    }

    /// <summary>“✓ 作者 · 附加信息”：官方作者前是强调色的勾，其余是淡色人像。</summary>
    private StackPanel MakeMetaLine(string author, bool official, string tooltip, params string[] extras)
    {
        var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 4, VerticalAlignment = VerticalAlignment.Center };
        Brush secondary = TextSecondaryBrush;
        var who = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 4, Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent) };
        who.Children.Add(new FontIcon
        {
            Glyph = official ? "\uE930" : "\uE77B",
            FontSize = 12,
            Foreground = official ? AccentBrush : secondary,
            VerticalAlignment = VerticalAlignment.Center,
        });
        if (!string.IsNullOrEmpty(author))
        {
            who.Children.Add(new TextBlock
            {
                Text = author,
                FontSize = 12,
                Foreground = official ? TextPrimaryBrush : secondary,
                TextTrimming = TextTrimming.CharacterEllipsis,
                MaxWidth = 110,
                VerticalAlignment = VerticalAlignment.Center,
            });
        }
        ToolTipService.SetToolTip(who, tooltip);
        row.Children.Add(who);
        foreach (string extra in extras)
        {
            if (string.IsNullOrEmpty(extra)) continue;
            row.Children.Add(new TextBlock { Text = "·", FontSize = 12, Foreground = secondary, VerticalAlignment = VerticalAlignment.Center });
            row.Children.Add(new TextBlock { Text = extra, FontSize = 12, Foreground = secondary, VerticalAlignment = VerticalAlignment.Center });
        }
        return row;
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
