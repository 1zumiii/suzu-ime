using System.Collections.Concurrent;
using System.Text.Json;
using SuzuSettings.Models;
using Windows.Graphics.Imaging;
using Windows.Storage.Streams;

namespace SuzuSettings.Services;

/// <summary>
/// 画廊卡片要显示的图：.thumbs\ 里的小图路径（没有这张图时为空串）和“动态”“光线追踪”标记。
/// </summary>
public sealed record GalleryPreviewMedia(string Background, string Widget, string FrameTop, bool Animated, bool Traced)
{
    public static readonly GalleryPreviewMedia Empty = new("", "", "", false, false);
}

// 画廊卡片数据：在后台准备，界面线程只读缓存（照 Mac GalleryCardPrep.swift）。
//
// 缩略图和官方标识在导入、保存、覆盖、下载时就生成（WarmUp），浏览时只读缓存。
// 打开画廊页时卡片按滚动位置分批显示，缓存都在时一批只要几毫秒；没缓存的（首次升级、外部改动）才现做，
// 卡片备好才出现，不先画占位再补图。
// - 缩略图存进外观文件夹里的 .thumbs\，按原图的大小和修改时间判断是否过期，以后打开直接读小图。
// - 官方标识的核对结果存进 .verify.json（见 ThemeLibrary.Verify）。
// 以点开头的文件不算外观内容，不计入文件哈希（ThemeVerification.ContentFiles）。
public sealed partial class ThemeLibrary
{
    private const string ThumbsDirName = ".thumbs";
    private const string ThumbsRecordName = "thumbs.json";
    /// <summary>卡片只有约 400×112：背景和顶边取最长边 1024 像素，挂件 512 像素（同 Mac）。</summary>
    private const int BackgroundThumbPixels = 1024, WidgetThumbPixels = 512;
    /// <summary>同时准备的卡片数（同 Mac runConcurrently 的宽度）。</summary>
    private const int PrepWidth = 4;

    private readonly ConcurrentDictionary<string, GalleryPreviewMedia> _preview = new(StringComparer.Ordinal);
    /// <summary>正在后台准备的卡片：导入后的预热和画廊页的分批准备可能同时要同一张，只做一次。</summary>
    private readonly ConcurrentDictionary<string, Task> _preparing = new(StringComparer.Ordinal);

    /// <summary>后台准备好一批卡片后触发（任意线程）。</summary>
    public event Action? CardsPrepared;

    /// <summary>缩略图和官方标识都已在内存里。</summary>
    public bool IsPrepared(string id) => _preview.ContainsKey(id) && _verified.ContainsKey(id);

    /// <summary>卡片预览图；还没准备好时返回空（界面线程只读缓存）。</summary>
    public GalleryPreviewMedia Preview(GalleryThemeItem item) => _preview.GetValueOrDefault(item.Id) ?? GalleryPreviewMedia.Empty;

    /// <summary>
    /// 只读磁盘缓存（.thumbs\ 和 .verify.json），都命中时直接记进内存，返回 true。
    /// 只读两个小 JSON 和几个文件属性，浏览已建好缓存的画廊时首屏在界面线程上同步就能出来，不用等后台任务。
    /// </summary>
    public bool LoadCachedCard(GalleryThemeItem item)
    {
        if (IsPrepared(item.Id)) return true;
        if (Verify(item, cacheOnly: true) is not bool ok || Thumbnails(item, cacheOnly: true) is not { } media) return false;
        _preview[item.Id] = media;
        _verified[item.Id] = ok;
        return true;
    }

    /// <summary>准备一批卡片（缩略图和官方标识），后台并发，备好后触发 <see cref="CardsPrepared"/>。</summary>
    public async Task PrepareCardsAsync(IEnumerable<GalleryThemeItem> batch)
    {
        List<GalleryThemeItem> pending = batch.Where(i => !IsPrepared(i.Id)).ToList();
        if (pending.Count == 0) return;
        using var gate = new SemaphoreSlim(PrepWidth);
        await Task.WhenAll(pending.Select(item => _preparing.GetOrAdd(item.Id, id => Task.Run(async () =>
        {
            await gate.WaitAsync().ConfigureAwait(false);
            try
            {
                PrepareCard(item);
            }
            finally
            {
                gate.Release();
                _preparing.TryRemove(item.Id, out _);
            }
        }))));
        CardsPrepared?.Invoke();
    }

    private void PrepareCard(GalleryThemeItem requested)
    {
        // 以库里当前那一份为准：调用方手里的可能是导入时内存里的副本（时间精度与 meta.json 不同）
        if (Find(requested.Id) is not { } item) return;
        DateTimeOffset version = item.Meta.UpdatedAt;
        try
        {
            bool ok = Verify(item, cacheOnly: false) ?? false;
            GalleryPreviewMedia media = Thumbnails(item, cacheOnly: false) ?? GalleryPreviewMedia.Empty;
            // 准备期间这一项被覆盖或删除了：结果作废，交给下一轮
            if (Find(item.Id) is not { } now || now.Meta.UpdatedAt != version) return;
            _verified[item.Id] = ok;
            _preview[item.Id] = media;
        }
        catch (Exception ex) when (IsLibraryError(ex) || ex is ArgumentException or System.Runtime.InteropServices.COMException)
        {
            Models.ErrorLog.Write("GalleryCardPrep", ex);
            _verified.TryAdd(item.Id, false);
            _preview.TryAdd(item.Id, GalleryPreviewMedia.Empty);
        }
    }

    /// <summary>
    /// 导入、保存、覆盖、下载后（新出现或 UpdatedAt 变了的外观）立即在后台生成缩略图并核对，
    /// 之后浏览画廊只读缓存。第一次读列表（previous 为空）不做，交给打开画廊页时按需准备。
    /// </summary>
    private void WarmUp(IReadOnlyDictionary<string, DateTimeOffset> previous)
    {
        if (previous.Count == 0) return;
        List<GalleryThemeItem> changed = _items.Where(i => !previous.TryGetValue(i.Id, out DateTimeOffset at) || at != i.Meta.UpdatedAt).ToList();
        if (changed.Count == 0) return;
        _ = PrepareCardsAsync(changed);
    }

    /// <summary>
    /// 删除、覆盖、更新某一项的文件前调用（后台线程）：等它在后台的准备做完，免得一边读图一边删文件夹，
    /// 或者往刚删掉的文件夹里写回缩略图。准备只读写本项的文件，通常几十毫秒。
    /// </summary>
    private void WaitForCard(string id)
    {
        if (_preparing.TryGetValue(id, out Task? running))
        {
            try
            {
                running.Wait(TimeSpan.FromSeconds(10));
            }
            catch (AggregateException)
            {
            }
        }
    }

    /// <summary>某一项的内容变了（覆盖、更新、删除）：丢掉内存里的缩略图和核对结果。</summary>
    private void InvalidateCard(string id)
    {
        _preview.TryRemove(id, out _);
        _verified.TryRemove(id, out _);
    }

    // ---------------------------------------------------------------- 缩略图

    private sealed record ThumbRecord(Dictionary<string, string> Sources, bool Animated);

    /// <summary>
    /// 卡片缩略图，存在外观文件夹的 .thumbs\ 下（background.png、widget.png、frameTop.png 与 thumbs.json）。
    /// thumbs.json 记各张原图的“文件名-大小-修改时间”与“动态”标记，都对得上才直接用；cacheOnly 时不现做，返回 null。
    /// </summary>
    private static GalleryPreviewMedia? Thumbnails(GalleryThemeItem item, bool cacheOnly)
    {
        var (bg, widget, top) = item.PreviewImages;
        var sources = new Dictionary<string, (string Path, int Max)>(StringComparer.Ordinal);
        if (bg.Length > 0 && File.Exists(bg)) sources["background"] = (bg, BackgroundThumbPixels);
        if (widget.Length > 0 && File.Exists(widget)) sources["widget"] = (widget, WidgetThumbPixels);
        if (top.Length > 0 && File.Exists(top)) sources["frameTop"] = (top, BackgroundThumbPixels);

        Dictionary<string, string> stamps = sources.ToDictionary(kv => kv.Key, kv => Stamp(kv.Value.Path), StringComparer.Ordinal);
        string dir = Path.Combine(item.Folder, ThumbsDirName);
        string recordPath = Path.Combine(dir, ThumbsRecordName);
        string RolePath(string role) => Path.Combine(dir, role + ".png");
        bool traced = SceneThemes.IsTraced(item.Folder, item.Settings.Extras.Text("scene_theme"));
        GalleryPreviewMedia Media(bool animated) => new(
            sources.ContainsKey("background") ? RolePath("background") : "",
            sources.ContainsKey("widget") ? RolePath("widget") : "",
            sources.ContainsKey("frameTop") ? RolePath("frameTop") : "",
            animated, traced);

        try
        {
            if (File.Exists(recordPath) && JsonSerializer.Deserialize<ThumbRecord>(File.ReadAllBytes(recordPath)) is { } rec
                && rec.Sources.Count == stamps.Count && rec.Sources.All(kv => stamps.GetValueOrDefault(kv.Key) == kv.Value)
                && stamps.Keys.All(role => File.Exists(RolePath(role))))
            {
                return Media(rec.Animated);
            }
        }
        catch (Exception ex) when (ex is JsonException or IOException or UnauthorizedAccessException)
        {
        }
        if (cacheOnly) return null;
        if (!File.Exists(Path.Combine(item.Folder, GalleryThemeMeta.FileName))) return null;   // 外观已删除

        try
        {
            if (Directory.Exists(dir)) Directory.Delete(dir, recursive: true);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
        }
        DirectoryInfo info = Directory.CreateDirectory(dir);
        info.Attributes |= FileAttributes.Hidden;
        var made = new Dictionary<string, string>(StringComparer.Ordinal);
        foreach ((string role, (string src, int max)) in sources)
        {
            if (MakeThumbnail(src, RolePath(role), max)) made[role] = stamps[role];
        }
        bool animated = ThemeMotion.IsAnimated(item.Settings, item.ImagePath);
        // 只记做成了的图：解不开的原图下次再试，不会被当成已有缓存
        if (made.Count == stamps.Count)
        {
            string tmp = recordPath + ".tmp";
            File.WriteAllBytes(tmp, JsonSerializer.SerializeToUtf8Bytes(new ThumbRecord(made, animated)));
            File.Move(tmp, recordPath, overwrite: true);
        }
        return new GalleryPreviewMedia(
            made.ContainsKey("background") ? RolePath("background") : "",
            made.ContainsKey("widget") ? RolePath("widget") : "",
            made.ContainsKey("frameTop") ? RolePath("frameTop") : "",
            animated, traced);
    }

    private static string Stamp(string path)
    {
        var fi = new FileInfo(path);
        return $"{fi.Name}-{fi.Length}-{fi.LastWriteTimeUtc.Ticks}";
    }

    /// <summary>
    /// 第一帧按预乘 alpha 缩到最长边不超过 maxPixel（透明边不发黑），存 PNG；小于上限的图按原尺寸存，像素画不受影响。
    /// 先写临时文件再替换，界面读到的不会是写了一半的图。
    /// </summary>
    private static bool MakeThumbnail(string src, string dst, int maxPixel)
    {
        try
        {
            return MakeThumbnailAsync(src, dst, maxPixel).GetAwaiter().GetResult();
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or System.Runtime.InteropServices.COMException
                                       or ArgumentException or InvalidOperationException)
        {
            return false;
        }
    }

    private static async Task<bool> MakeThumbnailAsync(string src, string dst, int maxPixel)
    {
        byte[] pixels;
        uint w, h;
        // 原图整个读进内存再解码：句柄只开一瞬间，不挡删除、覆盖外观
        byte[] bytes;
        using (FileStream file = new(src, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
        {
            bytes = new byte[file.Length];
            file.ReadExactly(bytes);
        }
        using (var mem = new MemoryStream(bytes, writable: false))
        using (IRandomAccessStream input = mem.AsRandomAccessStream())
        {
            BitmapDecoder decoder = await BitmapDecoder.CreateAsync(input);
            uint ow = decoder.OrientedPixelWidth, oh = decoder.OrientedPixelHeight;
            if (ow == 0 || oh == 0) return false;
            double scale = Math.Min(1.0, (double)maxPixel / Math.Max(ow, oh));
            w = Math.Max(1u, (uint)Math.Round(ow * scale));
            h = Math.Max(1u, (uint)Math.Round(oh * scale));
            var transform = new BitmapTransform
            {
                ScaledWidth = w,
                ScaledHeight = h,
                InterpolationMode = BitmapInterpolationMode.Fant,
            };
            PixelDataProvider data = await decoder.GetPixelDataAsync(BitmapPixelFormat.Bgra8, BitmapAlphaMode.Premultiplied,
                transform, ExifOrientationMode.RespectExifOrientation, ColorManagementMode.DoNotColorManage);
            pixels = data.DetachPixelData();
        }
        using var png = new MemoryStream();
        using (IRandomAccessStream output = png.AsRandomAccessStream())
        {
            BitmapEncoder encoder = await BitmapEncoder.CreateAsync(BitmapEncoder.PngEncoderId, output);
            encoder.SetPixelData(BitmapPixelFormat.Bgra8, BitmapAlphaMode.Premultiplied, w, h, 96, 96, pixels);
            await encoder.FlushAsync();
        }
        string tmp = dst + ".tmp";
        File.WriteAllBytes(tmp, png.ToArray());
        File.Move(tmp, dst, overwrite: true);
        return true;
    }
}
