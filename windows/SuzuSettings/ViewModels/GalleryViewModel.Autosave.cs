using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>
/// “我的主题”即改即存，主题包只读（Mac ThemeAutosave）。用着“我的主题”时，画布上的改动停手后存回那张卡片，
/// 换主题、导出、关窗口前先存完。用着主题包时不碰原件，改动放进临时画布：固定只有一份，切走再回来还在，
/// 改下一个主题包时换掉，另存后才成为一张卡片。文件操作见 ThemeLibrary.Autosave.cs。
/// </summary>
public sealed partial class GalleryViewModel
{
    /// <summary>停手多久后存回卡片。</summary>
    public TimeSpan AutosaveDelay { get; set; } = TimeSpan.FromSeconds(1);

    /// <summary>卡片的写入和换主题一个一个来。</summary>
    private readonly SemaphoreSlim _cardGate = new(1, 1);
    private CancellationTokenSource? _autosave;

    /// <summary>最近一次见到的画布；还没认出画布上是哪个主题时为 null，这时什么也不存。</summary>
    private string? _seen;

    /// <summary>当前“我的主题”或临时画布里存着的样子；刚套用的主题包原来的样子。</summary>
    private string? _cardLook;
    private (string Id, string Look)? _packageLook;

    /// <summary>当前使用的主题，含临时画布。</summary>
    public string? ActiveId => Library?.ActiveThemeId;

    /// <summary>读到外观后认出画布上是哪个主题，做完后完成。</summary>
    public Task PendingLoad { get; private set; } = Task.CompletedTask;

    /// <summary>还有改动没存进卡片。</summary>
    public bool HasUnsavedCard => _autosave != null || _appearance.HasPendingSave;

    private async Task GatedAsync(Func<Task> work)
    {
        await PendingLoad;
        await _cardGate.WaitAsync();
        try
        {
            await work();
        }
        finally
        {
            _cardGate.Release();
        }
    }

    // ---------------------------------------------------------------- 外观页来的通知

    /// <summary>外观页（重新）读到了外观。和上次见到的一样就不用再认。</summary>
    public void CanvasLoaded()
    {
        if (_appearance.Snapshot() is not { } now || now.Look == _seen) return;
        PendingLoad = GuardedAsync(async () =>
        {
            if (await EnsureLibraryAsync(CancellationToken.None) is not ThemeLibrary lib) return;
            await _cardGate.WaitAsync();
            try
            {
                await IdentifyAsync(lib, now);
            }
            finally
            {
                _cardGate.Release();
            }
        });
    }

    /// <summary>
    /// 外观整个换过之后，认出画布上是哪个主题。都不是就放进临时画布：上次可能没来得及存，或外观在别处换过，不往卡片里写。
    /// </summary>
    private async Task IdentifyAsync(ThemeLibrary lib, CanvasSnapshot now)
    {
        StopTimer();
        if (_appearance.UserDir is string dir && DefaultTheme.IsPending(dir))
        {
            (_seen, _cardLook, _packageLook) = (now.Look, now.Look, null);   // 新用户马上会换上默认主题
            return;
        }
        GalleryThemeItem? item = await Task.Run(() => lib.Identify(now.Look, now.Settings, () => now.Package("")));
        if (item != null)
        {
            Settle(lib, item, now.Look);
            NoteCanvas(lib, schedule: true);   // 认的时候又改过
            return;
        }
        (_seen, _cardLook, _packageLook) = (now.Look, null, null);
        SetActive(lib, ThemeLibrary.ScratchId);
        await SaveCardCoreAsync(lib);
    }

    /// <summary>外观写进文件之后。</summary>
    public void CanvasSaved()
    {
        if (Library is not ThemeLibrary lib || _seen == null) return;
        if (_appearance.SkinBusy || IsBusy) Schedule();   // 正在换图或换主题，过一会再看
        else NoteCanvas(lib, schedule: true);
    }

    /// <summary>撤销套用之后：回到当时的主题。那张卡片与画布不一样时跟着存回去。</summary>
    public Task ReturnedAsync(string? id) => GuardedAsync(() => GatedAsync(async () =>
    {
        if (Library is not ThemeLibrary lib || _appearance.Snapshot() is not { } now) return;
        StopTimer();
        SetActive(lib, id != null && lib.Find(id) != null ? id : ThemeLibrary.ScratchId);
        (_cardLook, _packageLook) = (null, null);
        GalleryThemeItem? item = await Task.Run(() =>
        {
            lib.ClearOpened();
            return lib.Identify(now.Look, now.Settings, () => now.Package(""));
        });
        if (item != null && item.Id == lib.ActiveThemeId) Settle(lib, item, now.Look);
        NoteCanvas(lib, schedule: true);
        Rebuild();
    }));

    // ---------------------------------------------------------------- 存回卡片

    /// <summary>把画布存回当前的“我的主题”或临时画布。没改过、用的是主题包时什么也不做。</summary>
    public Task SaveCardAsync() => GuardedAsync(() => GatedAsync(async () =>
    {
        if (Library is ThemeLibrary lib) await SaveCardCoreAsync(lib);
    }));

    /// <summary>关窗口前把还没写的都写完。</summary>
    public async Task FlushAsync()
    {
        await _appearance.FlushAsync();
        await SaveCardAsync();
    }

    /// <summary>调用方已占住 <see cref="_cardGate"/>。</summary>
    private async Task SaveCardCoreAsync(ThemeLibrary lib)
    {
        StopTimer();
        if (_seen == null || _appearance.Snapshot() is not { } now) return;
        if (_appearance.SkinBusy)
        {
            Schedule();
            return;
        }
        if (!NoteCanvas(lib, schedule: false)) return;
        GalleryThemeItem? item = lib.ActiveItem;
        try
        {
            await Task.Run(() =>
            {
                lib.StoreCard(item, now.Package(item?.Meta.Author ?? ""));
                lib.RememberCanvas(lib.ActiveThemeId ?? ThemeLibrary.ScratchId, now.Look);
            });
            _cardLook = now.Look;
            Rebuild();
        }
        catch (Exception ex) when (ThemeLibrary.IsLibraryError(ex))
        {
            // 打包途中换了图片：旧图已经删掉，等下再存新的
            if (_appearance.Snapshot()?.Look != now.Look) Schedule();
            else Feedback.Show(FeedbackSeverity.Error, "主题没有存上", ErrorLog.FirstLine(ex.Message));
        }
    }

    /// <summary>按画布现在的样子更新“当前使用”：改过的主题包转到临时画布。返回卡片是否需要重存。</summary>
    private bool NoteCanvas(ThemeLibrary lib, bool schedule)
    {
        if (_appearance.Snapshot() is not { } now) return false;
        StopTimer();
        _seen = now.Look;
        if (_packageLook is { } package)
        {
            if (package.Look == now.Look && lib.Find(package.Id) != null)
            {
                SetActive(lib, package.Id);   // 撤销回主题包原来的样子，又算在用它
                return false;
            }
            if (lib.ActiveThemeId == package.Id) _cardLook = null;
        }
        if (lib.ActiveItem?.Meta.Source != GalleryThemeSource.Custom) SetActive(lib, ThemeLibrary.ScratchId);
        if (now.Look == _cardLook) return false;
        if (schedule) Schedule();
        return true;
    }

    private void Schedule()
    {
        StopTimer();
        var cts = new CancellationTokenSource();
        _autosave = cts;
        _ = SaveLater(cts.Token);
    }

    private async Task SaveLater(CancellationToken cancellationToken)
    {
        try
        {
            await Task.Delay(AutosaveDelay, cancellationToken);
        }
        catch (OperationCanceledException)
        {
            return;
        }
        await SaveCardAsync();
    }

    private void StopTimer()
    {
        _autosave?.Cancel();
        _autosave = null;
    }

    private void SetActive(ThemeLibrary lib, string? id)
    {
        if (lib.ActiveThemeId == id) return;
        lib.ActiveThemeId = id;
        OnPropertyChanged(nameof(ActiveId));
    }

    // ---------------------------------------------------------------- 换主题、另存之后

    /// <summary>画布上就是这张卡片的样子。</summary>
    private void Settle(ThemeLibrary lib, GalleryThemeItem item, string look)
    {
        SetActive(lib, item.Id);
        bool own = item.Meta.Source == GalleryThemeSource.Custom;
        _seen = look;
        _cardLook = own ? look : null;
        _packageLook = own ? null : (item.Id, look);
        lib.RememberCanvas(item.Id, look);
    }

    /// <summary>换上了某个主题，或把画布存成了一张卡片（look 是存的时候的样子）。</summary>
    private void Opened(ThemeLibrary lib, string id, string? look = null)
    {
        StopTimer();
        lib.ClearOpened();
        if (lib.Find(id) is { } item && (look ?? _appearance.Snapshot()?.Look) is { } now) Settle(lib, item, now);
        NoteCanvas(lib, schedule: true);   // 存的时候又改过
    }

    /// <summary>正在用的卡片删掉了，画布上的样子不受影响。</summary>
    private void Removed(ThemeLibrary lib)
    {
        (_cardLook, _packageLook) = (null, null);
        SetActive(lib, ThemeLibrary.ScratchId);
        NoteCanvas(lib, schedule: true);
    }

    public bool CanRevert(GalleryThemeItem item) => Library?.CanRevert(item) == true;

    /// <summary>卡片和画布都回到打开时的样子。名称和收藏不变，可以撤销。</summary>
    public Task RevertAsync(GalleryThemeItem item) => RunAsync("恢复失败", async lib =>
    {
        await SaveCardCoreAsync(lib);
        if (!lib.CanRevert(item)) return;
        await Task.Run(() => lib.RestoreOpened(item));
        await ApplyCoreAsync(lib, item, "已恢复");
    });
}
