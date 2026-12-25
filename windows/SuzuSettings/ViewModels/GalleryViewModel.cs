using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>
/// 方寸画廊页的视图模型（Mac GalleryView 背后的 ThemeLibraryStore 与 OnlineGallery 调用）。只有功能，界面另做：
/// 页面绑定 <see cref="Entries"/>、<see cref="Filter"/>、各筛选计数和忙碌状态，按钮调下面的方法。
/// 应用外观借外观页的流程（<see cref="AppearanceViewModel.ApplyGalleryThemeAsync"/>），所以两页须共用同一个外观页视图模型。
/// 用户目录要等外观页读到服务状态才知道，所以画廊库在第一次进入本页时才建。
/// </summary>
public sealed partial class GalleryViewModel : PageViewModelBase
{
    private readonly AppearanceViewModel _appearance;

    /// <summary>用户目录，卡片预览从这里找用户自己放的场景主题。</summary>
    public string? UserDir => _appearance.UserDir;
    private readonly OnlineGallery _online;
    private readonly Func<string, ThemeLibrary> _openLibrary;

    public GalleryViewModel(AppearanceViewModel appearance, OnlineGallery online, IFeedbackService feedback, IBusyService busy,
        Func<string, ThemeLibrary>? openLibrary = null)
        : base(feedback, busy)
    {
        _appearance = appearance;
        appearance.Gallery = this;
        _online = online;
        _openLibrary = openLibrary ?? (dir => new ThemeLibrary(dir));
    }

    public ThemeLibrary? Library { get; private set; }
    public OnlineGallery Online => _online;

    // 在线外观的预览图：整个程序运行期间只下一次（同 Mac GalleryOnlineStore.media），切走画廊页再回来不重下。
    // 按“下载源 + id + 版本”记，换源或外观出新版本自然重下；下载失败的不留，下次显示时再试。
    private readonly Dictionary<string, Task<OnlinePreviews>> _onlinePreviews = new();

    public static string OnlinePreviewKey(OnlineGallery online, GalleryCatalogTheme theme) =>
        $"{online.CatalogUrl}|{theme.Id}@{theme.Version}";

    public Task<OnlinePreviews> OnlinePreviewsAsync(GalleryCatalogTheme theme)
    {
        string key = OnlinePreviewKey(_online, theme);
        if (_onlinePreviews.TryGetValue(key, out var running)) return running;
        var task = FetchPreviews(key, theme);
        _onlinePreviews[key] = task;
        return task;
    }

    private async Task<OnlinePreviews> FetchPreviews(string key, GalleryCatalogTheme theme)
    {
        var r = await _online.FetchPreviewsAsync(theme);
        bool expected(string? path, byte[]? got) => path == null || got != null;
        if (!expected(theme.PreviewBackground, r.Background) || !expected(theme.PreviewWidget, r.Widget)
            || !expected(theme.PreviewFrameTop, r.FrameTop) || !expected(theme.PreviewScene, r.Scene))
        {
            _onlinePreviews.Remove(key);   // 有图没下到：这次先显示已有的，下次再试
        }
        return r;
    }

    /// <summary>画廊自己的写操作（导入、保存、下载、导出）进行中。应用外观另由外观页的 SkinBusy 锁住。</summary>
    [ObservableProperty]
    private bool _isBusy;

    [ObservableProperty]
    private GalleryFilter _filter = GalleryFilter.All;

    /// <summary>当前筛选下要显示的项。“全部”时本地与在线外观合在一起（位置稳定，见 <see cref="GalleryOrdering"/>），其余只有本地外观。</summary>
    [ObservableProperty]
    private IReadOnlyList<GalleryEntry> _entries = Array.Empty<GalleryEntry>();

    /// <summary>在线画廊的读取状态：空串为未读或已读好，否则是失败原因。</summary>
    [ObservableProperty]
    private string _onlineError = "";

    [ObservableProperty]
    private bool _onlineLoading;

    /// <summary>筛选栏各项的计数（“官方”要等后台核对完才准）。</summary>
    [ObservableProperty]
    private IReadOnlyDictionary<GalleryFilter, int> _counts = new Dictionary<GalleryFilter, int>();

    partial void OnFilterChanged(GalleryFilter value) => Rebuild();

    private Task<ThemeLibrary?>? _libraryInit;

    /// <summary>画廊库：第一次用到时按外观页读到的用户目录建好。画廊页和启动时装默认外观可能同时要，只建一次。</summary>
    private Task<ThemeLibrary?> EnsureLibraryAsync(CancellationToken cancellationToken)
    {
        if (Library != null) return Task.FromResult<ThemeLibrary?>(Library);
        if (_libraryInit is { IsCompleted: false } running) return running;
        // 先占住再建：建库时会读外观，外观读完又会来要画廊库
        var init = new TaskCompletionSource<ThemeLibrary?>(TaskCreationOptions.RunContinuationsAsynchronously);
        _libraryInit = init.Task;
        return RunAsync();

        async Task<ThemeLibrary?> RunAsync()
        {
            try
            {
                ThemeLibrary? lib = await CreateLibraryAsync(cancellationToken);
                init.SetResult(lib);
                return lib;
            }
            catch
            {
                init.SetResult(null);
                throw;
            }
        }
    }

    private async Task<ThemeLibrary?> CreateLibraryAsync(CancellationToken cancellationToken)
    {
        if (_appearance.UserDir == null) await _appearance.ActivateAsync(cancellationToken);
        if (_appearance.UserDir is not string dir || cancellationToken.IsCancellationRequested) return null;
        ThemeLibrary lib = await Task.Run(() => _openLibrary(dir), cancellationToken);
        lib.CardsPrepared += () => CardsPrepared?.Invoke();
        Library = lib;
        return lib;
    }

    protected override async Task OnActivateAsync(CancellationToken cancellationToken)
    {
        if (await EnsureLibraryAsync(cancellationToken) is not ThemeLibrary lib) return;
        lib.Refresh();
        await PendingLoad;
        CanvasSaved();
        _verifyStarted = false;
        Rebuild();
        // 卡片（缩略图与官方标识）由画廊页按滚动位置分批准备，首批出来后再核对其余外观（StartVerification）
        // 在线索引只在第一次打开（或上次没读到）时读，之后切回画廊页直接用，要新的点“刷新”（同 Mac：phase == .idle 才 load）
        if (!_onlineLoaded) await LoadOnlineAsync(cancellationToken);
    }

    /// <summary>只读本机已安装的外观，不联网。绘境的资源库用。</summary>
    public Task LoadLocalAsync() => GuardedAsync(async () =>
    {
        if (await EnsureLibraryAsync(CancellationToken.None) is not ThemeLibrary lib) return;
        lib.Refresh();
        await PendingLoad;
        CanvasSaved();
        Rebuild();
    });

    private DateTime _folderStamp;

    /// <summary>画廊开着时，AI 经 MCP 存进来的主题要自己出现。切回窗口时调用，卡片文件夹没变就什么也不做。</summary>
    public async Task ReloadIfChangedAsync()
    {
        if (Library is not { } lib || IsBusy) return;
        DateTime now = Directory.GetLastWriteTimeUtc(lib.ThemesRoot);
        if (now == _folderStamp) return;
        _folderStamp = now;
        await LoadLocalAsync();
    }

    /// <summary>外观库在后台准备好一批卡片（任意线程）。</summary>
    public event Action? CardsPrepared;

    private bool _verifyStarted;

    /// <summary>准备一批卡片的缩略图与官方标识（后台），备好后触发 <see cref="CardsPrepared"/>。</summary>
    public Task PrepareCardsAsync(IEnumerable<GalleryThemeItem> batch) => Library?.PrepareCardsAsync(batch) ?? Task.CompletedTask;

    /// <summary>
    /// 首屏出来之后，在后台核对全部外观的官方标识（筛选栏的“官方”计数要用），不和首屏抢资源（同 Mac）。
    /// 每次打开画廊页只做一次；有 .verify.json 缓存时很快。在界面线程调用。
    /// </summary>
    public async void StartVerification()
    {
        if (_verifyStarted || Library is not ThemeLibrary lib) return;
        _verifyStarted = true;
        try
        {
            await Task.Run(lib.PrepareVerification);
        }
        catch (Exception ex) when (ThemeLibrary.IsLibraryError(ex))
        {
            Models.ErrorLog.Write("GalleryVerify", ex);
        }
        Rebuild();
    }

    private bool _onlineLoaded;

    public async Task LoadOnlineAsync(CancellationToken ct = default)
    {
        OnlineLoading = true;
        try
        {
            await _online.LoadAsync(ct);
            OnlineError = "";
            _onlineLoaded = true;
        }
        catch (Exception ex) when (ex is HttpRequestException or OnlineGalleryException or TaskCanceledException
                                       or System.Text.Json.JsonException)
        {
            OnlineError = ex is OnlineGalleryException ? ex.Message : "无法连接画廊服务器";
        }
        finally
        {
            OnlineLoading = false;
        }
        Rebuild();
    }

    /// <summary>重排 <see cref="Entries"/>，并记下这次的顺序（下次下载、删除后各项留在原位）。</summary>
    public void Rebuild()
    {
        if (Library is not ThemeLibrary lib)
        {
            Entries = Array.Empty<GalleryEntry>();
            Counts = new Dictionary<GalleryFilter, int>();
            return;
        }
        if (Filter == GalleryFilter.All)
        {
            List<GalleryEntry> merged = GalleryOrdering.Merge(lib.DisplaySlots, lib.Items, _online.Themes);
            lib.DisplaySlots = merged.Select(e => e.Key).ToList();
            lib.AdoptOrder(lib.DisplaySlots);
            Entries = merged;
        }
        else
        {
            IReadOnlyList<GalleryThemeItem> items = lib.Filtered(Filter);
            List<string> keys = GalleryOrdering.Keys(items);
            Entries = items.Select((it, i) => new GalleryEntry(keys[i], it, null)).ToList();
        }
        Counts = Enum.GetValues<GalleryFilter>().ToDictionary(f => f, lib.Count);
    }

    /// <summary>“保存到方寸画廊”对话框里的默认名字（与 Mac 相同）。</summary>
    public string DefaultSaveName => $"我的主题 {CountOf(GalleryFilter.Custom) + 1}";

    public int CountOf(GalleryFilter f) => Library?.Count(f) ?? 0;

    // ---------------------------------------------------------------- 卡片上的信息

    /// <summary>卡片上的官方标识：只读后台核对好的结果，不在界面线程哈希文件（G4）。</summary>
    public bool IsOfficial(GalleryThemeItem item) => Library?.CachedOfficial(item) ?? false;
    public string DisplayAuthor(GalleryThemeItem item) => Library?.DisplayAuthor(item) ?? "";
    public bool IsActive(GalleryThemeItem item) => Library?.ActiveThemeId == item.Id;
    public OnlineThemeStatus StatusOf(GalleryCatalogTheme theme) =>
        Library is ThemeLibrary lib ? _online.StatusOf(theme, lib) : new OnlineThemeStatus.NotInstalled();

    // ---------------------------------------------------------------- 操作

    /// <summary>跑一个画廊写操作：忙时直接拒绝并提示（G11），结束后刷新列表。</summary>
    private async Task RunAsync(string failTitle, Func<ThemeLibrary, Task> work)
    {
        if (Library is not ThemeLibrary lib) return;
        if (IsBusy || _appearance.SkinBusy)
        {
            Feedback.Show(FeedbackSeverity.Warning, failTitle, "正在处理其他主题");
            return;
        }
        IsBusy = true;
        try
        {
            await GatedAsync(() => work(lib));
        }
        catch (Exception ex) when (ThemeLibrary.IsLibraryError(ex) || ex is HttpRequestException or TaskCanceledException)
        {
            Feedback.Show(FeedbackSeverity.Error, failTitle, ex is AppearanceArchive.InvalidArchiveException or OnlineGalleryException
                ? ex.Message : ErrorLog.FirstLine(ex.Message));
        }
        finally
        {
            IsBusy = false;
            Rebuild();
        }
    }

    /// <summary>导入一个或多个外观包。只选了一个且 applySingle 时导入后立即应用。</summary>
    public Task ImportAsync(IReadOnlyList<string> paths, bool applySingle = true) => RunAsync("导入失败", async lib =>
    {
        List<string> zips = paths.Where(p => p.EndsWith(".zip", StringComparison.OrdinalIgnoreCase)).ToList();
        if (zips.Count == 0)
        {
            Feedback.Show(FeedbackSeverity.Warning, "导入失败", "请选择 Suzu 主题包 ZIP 文件");
            return;
        }
        if (zips.Count == 1)
        {
            GalleryThemeItem item = await Task.Run(() => lib.Import(zips[0]));
            if (applySingle)
            {
                IsBusy = false;   // 应用由外观页的 SkinBusy 锁住
                await ApplyCoreAsync(lib, item);
            }
            else
            {
                Feedback.Show(FeedbackSeverity.Success, "已导入到方寸画廊", item.Meta.Name);
            }
            return;
        }
        var (ok, failed, last) = await Task.Run(() => lib.ImportMany(zips));
        if (failed == 0) Feedback.Show(FeedbackSeverity.Success, $"已导入 {ok} 个主题", "");
        else if (ok > 0) Feedback.Show(FeedbackSeverity.Warning, $"已导入 {ok} 个主题，{failed} 个失败", "");
        else Feedback.Show(FeedbackSeverity.Error, "导入失败", last ?? "无法读取主题包");
    });

    /// <summary>从绘境导入一个主题包并套用；还没打开过画廊时先建好画廊库。</summary>
    public async Task ImportFromEditorAsync(string path)
    {
        if (Library == null) await LoadLocalAsync();
        await ImportAsync(new[] { path });
    }

    public async Task ApplyAsync(GalleryThemeItem item)
    {
        if (Library is not ThemeLibrary lib || IsBusy) return;
        await GuardedAsync(() => GatedAsync(() => ApplyCoreAsync(lib, item)));
        Rebuild();
    }

    private async Task ApplyCoreAsync(ThemeLibrary lib, GalleryThemeItem item, string title = "已套用主题")
    {
        await SaveCardCoreAsync(lib);   // 当前是自己的主题：先存完再换，改动不丢
        item = lib.Find(item.Id) ?? item;
        if (await _appearance.ApplyGalleryThemeAsync(item, title) != null) Opened(lib, item.Id);
    }

    /// <summary>从方寸绘境右上角菜单保存当前外观；即使还没打开过画廊页，也会先初始化画廊库。</summary>
    public async Task SaveCurrentToGalleryFromEditorAsync(string name, string author = "")
    {
        if (Library == null) await LoadLocalAsync();
        await SaveCurrentAsync(name, author);
    }

    /// <summary>把外观页当前的外观存为画廊里的自制外观。</summary>
    public Task SaveCurrentAsync(string name, string author = "") => RunAsync("保存失败", async lib =>
    {
        if (name.Trim().Length == 0) return;
        await SaveCardCoreAsync(lib);   // 从自己的主题另存：原来那张先存完
        if (_appearance.Snapshot() is not { } now || await _appearance.SnapshotForGalleryAsync(author) is not { } s) return;
        bool fromScratch = lib.ActiveThemeId == ThemeLibrary.ScratchId;
        GalleryThemeItem item = await Task.Run(() =>
        {
            GalleryThemeItem saved = lib.SaveCurrent(s.Package, name, author);
            if (fromScratch) lib.ClearScratch();
            return saved;
        });
        Opened(lib, item.Id, now.Look);
        Feedback.Show(FeedbackSeverity.Success, "已保存到我的主题", item.Meta.Name);
    });

    /// <summary>用外观页当前的外观覆盖一项已有外观（签名随之清掉）。</summary>
    public Task OverwriteAsync(GalleryThemeItem item) => RunAsync("更新失败", async lib =>
    {
        await SaveCardCoreAsync(lib);
        if (_appearance.Snapshot() is not { } now || await _appearance.SnapshotForGalleryAsync(item.Meta.Author) is not { } s) return;
        await Task.Run(() => lib.Overwrite(item, s.Package));
        Opened(lib, item.Id, now.Look);
        Feedback.Show(FeedbackSeverity.Success, "主题已更新", item.Meta.Name);
    });

    /// <summary>正在下载的在线外观 id：那张卡片显示“正在下载…”，不只是把按钮置灰（同 Mac OnlineThemeCard）。</summary>
    [ObservableProperty]
    private string? _downloadingId;

    /// <summary>下载或更新一个在线外观。</summary>
    public Task InstallOnlineAsync(GalleryCatalogTheme theme) => RunAsync("下载失败", async lib =>
    {
        bool update = OnlineGallery.LocalItem(theme, lib) != null;
        DownloadingId = theme.Id;
        try
        {
            await _online.InstallAsync(theme, lib);
        }
        finally
        {
            DownloadingId = null;
        }
        Feedback.Show(FeedbackSeverity.Success, update ? "已更新" : "已下载到方寸画廊",
            update ? $"{theme.Name} {theme.Version}" : theme.Name);
    });

    public Task RenameAsync(GalleryThemeItem item, string name) => RunAsync("重命名失败", lib => Task.Run(() => lib.Rename(item, name)));

    public Task ToggleFavoriteAsync(GalleryThemeItem item) => RunAsync("操作失败", async lib =>
    {
        bool on = await Task.Run(() => lib.ToggleFavorite(item));
        Feedback.Show(FeedbackSeverity.Success, on ? "已收藏" : "已取消收藏", item.Meta.Name);
    });

    public Task DeleteAsync(GalleryThemeItem item) => RunAsync("删除失败", async lib =>
    {
        bool active = IsActive(item);
        await Task.Run(() => lib.Delete(item));
        if (active) Removed(lib);
        Feedback.Show(FeedbackSeverity.Success, "已从方寸画廊移除", item.Meta.Name);
    });

    public Task ExportAsync(GalleryThemeItem item, string outputPath) => RunAsync("导出失败", async lib =>
    {
        await SaveCardCoreAsync(lib);
        await Task.Run(() => lib.Export(lib.Find(item.Id) ?? item, outputPath));
        Feedback.Show(FeedbackSeverity.Success, "已导出", item.Meta.Name);
    });

    /// <summary>拖拽途中调用（只改内存），松手时调 <see cref="EndDrag"/> 写排序文件。</summary>
    public void Move(string fromId, string toId)
    {
        Library?.Move(fromId, toId);
        _moved = true;
        Rebuild();
    }

    private bool _moved;

    public void EndDrag()
    {
        if (_moved) Library?.PersistOrder();
        _moved = false;
    }

    /// <summary>换在线画廊的下载源；null 恢复官方源。</summary>
    public async Task SetSourceAsync(Uri? url)
    {
        try
        {
            _online.SetSource(url);
        }
        catch (OnlineGalleryException ex)
        {
            Feedback.Show(FeedbackSeverity.Error, "无法更换下载源", ex.Message);
            return;
        }
        await LoadOnlineAsync();
    }
}
