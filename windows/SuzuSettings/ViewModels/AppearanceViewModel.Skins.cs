using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>
/// 外观页“个性装饰”的背景图片和小挂件（Mac 的 SkinSections、SkinStore）。
/// 图片由服务端 skin.import 处理并写进 skins\，这里只改外观里的文件名：
/// 换图或移除时先保存新外观，保存成功后再删旧文件；保存失败就退回原外观并删掉新文件。
/// </summary>
public sealed partial class AppearanceViewModel
{
    /// <summary>导入图片时可选的文件类型（文件选择框用）。</summary>
    public static readonly string[] SkinImageExtensions = { ".png", ".gif", ".apng", ".jpg", ".jpeg", ".bmp", ".webp" };

    /// <summary>已知图片的像素尺寸和帧数：导入结果给出，或打开页面时读文件头。</summary>
    // 缓存已读过的图片像素尺寸（包括读失败的 null），避免预览每次重算都同步读盘（C9）
    private readonly Dictionary<string, SkinImageInfo?> _imageInfo = new(StringComparer.Ordinal);

    /// <summary>跑一次图片处理：处理期间锁住装饰设置项，结束后解锁。</summary>
    private async Task<T> RunSkinJobAsync<T>(Func<Task<T>> work)
    {
        SkinBusy = true;
        try
        {
            return await work();
        }
        finally
        {
            SkinBusy = false;
        }
    }

    /// <summary>
    /// 立刻保存（不等防抖）。换图、移除图片要先确认外观已保存，才能删旧文件。
    /// 失败时提示并返回 false。
    /// </summary>
    private async Task<bool> SaveNowAsync()
    {
        _saveCts?.Cancel();
        await _saveGate.WaitAsync();
        try
        {
            var (ok, error) = await _service.SaveAppearanceAsync(ToSettings());
            if (!ok) Feedback.Show(FeedbackSeverity.Error, "外观没有保存", error ?? "未知错误");
            return ok;
        }
        finally
        {
            _saveGate.Release();
        }
    }

    /// <summary>
    /// 把 changes 写进外观并立即保存。保存成功后删掉 obsolete 里不再被引用的文件；
    /// 失败时退回改动前的外观，并删掉 created（本次新写的文件）。
    /// </summary>
    private async Task<bool> CommitSkinChangeAsync(
        IReadOnlyDictionary<string, object> changes, IEnumerable<string> obsolete, IEnumerable<string> created)
    {
        var before = new Dictionary<string, object>(_x);
        foreach (var (key, value) in changes) SetX(key, value, save: false);
        if (!await SaveNowAsync())
        {
            _x = before;
            NotifyAllExtras();
            ResetHistory();
            await RemoveUnreferencedAsync(created);
            return false;
        }
        ResetHistory();
        await RemoveUnreferencedAsync(obsolete);
        return true;
    }

    /// <summary>删掉外观里已不再引用的图片文件。删除失败不影响外观，只留下孤儿文件。</summary>
    private async Task RemoveUnreferencedAsync(IEnumerable<string> names)
    {
        var referenced = new HashSet<string>(ReferencedFiles(), StringComparer.Ordinal);
        var list = names.Where(n => n.Length > 0 && !referenced.Contains(n) && AppearanceSchema.IsValidFileName(n))
            .Distinct(StringComparer.Ordinal).ToList();
        if (list.Count == 0) return;
        foreach (string n in list) _imageInfo.Remove(n);
        await _service.RemoveSkinsAsync(list);
    }

    /// <summary>外观（含关闭的装饰）引用的所有图片文件名。</summary>
    private IEnumerable<string> ReferencedFiles() =>
        AppearanceSchema.Keys.Where(k => k.Kind == AppearanceKind.File).Select(k => T(k.Key)).Where(n => n.Length > 0);

    /// <summary>导入失败时的提示。</summary>
    private void ShowSkinError(string? error) =>
        Feedback.Show(FeedbackSeverity.Error, "图片没有导入", error ?? "无法读取这张图片");

    private void Remember(SkinImportResult r)
    {
        if (r.Image.Length > 0 && r.Width > 0 && r.Height > 0) _imageInfo[r.Image] = new SkinImageInfo(r.Width, r.Height, Math.Max(1, r.Frames));
    }

    /// <summary>某张图片的说明：“像素画 32×16”“图片 400×80，12 帧”。尺寸未知时只写种类。</summary>
    private string ImageInfoText(string image, bool pixelated)
    {
        string kind = pixelated ? "像素画" : "图片";
        if (image.Length == 0) return "";
        SkinImageInfo? info = LookupImageInfo(image);
        if (info == null) return kind;
        string size = $"{kind} {info.Width}×{info.Height}";
        return info.Frames > 1 ? $"{size}，{info.Frames} 帧" : size;
    }

    private SkinImageInfo? LookupImageInfo(string image)
    {
        if (_imageInfo.TryGetValue(image, out SkinImageInfo? info)) return info;
        string? dir = SkinsDir;
        if (dir == null) return null;
        info = SkinImageInfo.Read(Path.Combine(dir, image));
        _imageInfo[image] = info;
        return info;
    }

    // ---------------------------------------------------------------- 背景图片

    public bool HasBackground => T("background_image").Length > 0;

    public bool HasBackgroundSource => T("background_source").Length > 0;

    public string BackgroundInfo => ImageInfoText(T("background_image"), F("background_pixelated"));

    /// <summary>填充方式：0 适应高度，1 铺满，2 完整显示，3 平铺。</summary>
    public int BackgroundFitIndex
    {
        get => Array.IndexOf(BackgroundFits, T("background_fit")) is int i and >= 0 ? i : 0;
        set
        {
            if (value < 0 || value >= BackgroundFits.Length) return;
            SetX("background_fit", BackgroundFits[value]);
        }
    }

    private static readonly string[] BackgroundFits = { "height", "fill", "fit", "tile" };

    private bool FitHeight => T("background_fit") == "height";

    /// <summary>对齐和“图片宽度不足时”只在适应高度且不滚动时显示。</summary>
    public bool ShowBackgroundAlign => FitHeight && !F("background_scroll");

    /// <summary>自动滚动。只在适应高度下有意义：其他填充方式下打开时自动切过去（与 Mac 相同）。</summary>
    public bool BackgroundScroll
    {
        get => F("background_scroll") && FitHeight;
        set
        {
            if (value == BackgroundScroll) return;
            if (value) SetX("background_fit", "height", save: false);
            SetX("background_scroll", value, save: false);
            ScheduleSave();
        }
    }

    public bool ShowScrollSpeed => BackgroundScroll;

    /// <summary>对齐：0 左对齐，1 居中，2 右对齐。</summary>
    public int BackgroundAlignIndex
    {
        get => AnchorIndex(N("background_align"));
        set
        {
            if (value is < 0 or > 2) return;
            SetX("background_align", value / 2.0);
        }
    }

    /// <summary>图片宽度不足时：0 显示底色，1 重复平铺。</summary>
    public int BackgroundRepeatIndex
    {
        get => F("background_repeat") ? 1 : 0;
        set
        {
            if (value is < 0 or > 1) return;
            SetX("background_repeat", value == 1);
        }
    }

    public double BackgroundScrollSpeed
    {
        get => N("background_scroll_speed");
        set => SetNumber("background_scroll_speed", Math.Round(value));
    }

    public string BackgroundMaskColor => T("background_mask_color");

    /// <summary>蒙版不透明度，0～95%，步长 5。</summary>
    public double BackgroundMaskPercent
    {
        get => Math.Round(N("background_mask_opacity") * 100);
        set
        {
            if (double.IsNaN(value)) return;
            SetNumber("background_mask_opacity", Math.Clamp(Math.Round(value / 5) * 5, 0, 95) / 100);
        }
    }

    /// <summary>还原像素画：改了就从原图重新处理。</summary>
    public bool BackgroundRestorePixels
    {
        get => F("background_restore_pixels");
        set
        {
            if (value == BackgroundRestorePixels || SkinBusy || !HasBackgroundSource) return;
            _ = ReprocessAsync("background", "background_restore_pixels", value);
        }
    }

    /// <summary>导入背景图（path 是用户选的文件）。</summary>
    public Task ImportBackgroundAsync(string path) => ProcessBackgroundAsync(path, null, F("background_restore_pixels"));

    public Task ClearBackgroundAsync() => ClearAsync(
        new Dictionary<string, object> { ["background_image"] = "", ["background_source"] = "", ["background_pixelated"] = false });

    private async Task ProcessBackgroundAsync(string? path, string? source, bool restorePixels, string? flagKey = null, bool flag = false)
    {
        if (!CanEditSkins) return;
        SkinImportResult r = await RunSkinJobAsync(() =>
            _service.ImportSkinAsync(new SkinImportRequest("background", path, source, false, restorePixels)));
        if (!r.Ok)
        {
            ShowSkinError(r.Error);
            if (flagKey != null) NotifyKey(flagKey);   // 开关弹回去
            return;
        }
        Remember(r);
        var changes = new Dictionary<string, object>
        {
            ["background_image"] = r.Image,
            ["background_source"] = r.Source,
            ["background_pixelated"] = r.Pixelated,
        };
        if (flagKey != null) changes[flagKey] = flag;
        await CommitSkinChangeAsync(changes,
            obsolete: new[] { T("background_image"), T("background_source") },
            created: path != null ? new[] { r.Image, r.Source } : new[] { r.Image });
    }

    // ---------------------------------------------------------------- 小挂件

    /// <summary>有挂件。Mac 以原图判断（处理失败时仍可移除）。</summary>
    public bool HasWidget => T("widget_source").Length > 0 || T("widget_image").Length > 0;

    public bool HasWidgetSource => T("widget_source").Length > 0;

    public string WidgetInfo => ImageInfoText(T("widget_image"), F("widget_pixelated"));

    /// <summary>像素画挂件另存了 SVG，可以导出。</summary>
    public bool HasWidgetSvg
    {
        get
        {
            string svg = WidgetSvgName;
            return F("widget_pixelated") && svg.Length > 0 && SkinsDir is string dir && File.Exists(Path.Combine(dir, svg));
        }
    }

    private string WidgetSvgName => T("widget_image").Length == 0 ? "" : Path.ChangeExtension(T("widget_image"), ".svg");

    public bool WidgetRemoveBackground
    {
        get => F("widget_remove_background");
        set
        {
            if (value == WidgetRemoveBackground || SkinBusy || !HasWidgetSource) return;
            _ = ReprocessAsync("widget", "widget_remove_background", value);
        }
    }

    public bool WidgetRestorePixels
    {
        get => F("widget_restore_pixels");
        set
        {
            if (value == WidgetRestorePixels || SkinBusy || !HasWidgetSource) return;
            _ = ReprocessAsync("widget", "widget_restore_pixels", value);
        }
    }

    /// <summary>缩放：100% 对应 40 px 高，40%～400%，步长 5。</summary>
    public double WidgetScalePercent
    {
        get => Math.Round(N("widget_size") / 40 * 100);
        set
        {
            if (double.IsNaN(value)) return;
            SetNumber("widget_size", Math.Clamp(Math.Round(value / 5) * 5, 40, 400) / 100 * 40);
        }
    }

    /// <summary>对齐方式：0 左侧，1 居中，2 右侧。换对齐时水平偏移回到 8、0、-8（与 Mac 相同）。</summary>
    public int WidgetAnchorIndex
    {
        get => AnchorIndex(N("widget_anchor"));
        set
        {
            if (value is < 0 or > 2 || value == WidgetAnchorIndex) return;
            SetX("widget_anchor", value / 2.0, save: false);
            SetX("widget_x", value switch { 0 => 8.0, 2 => -8.0, _ => 0.0 }, save: false);
            ScheduleSave();
        }
    }

    public bool WidgetFlipped
    {
        get => F("widget_flipped");
        set => SetX("widget_flipped", value);
    }

    public double WidgetX
    {
        get => N("widget_x");
        set => SetNumber("widget_x", Math.Round(value));
    }

    public double WidgetY
    {
        get => N("widget_y");
        set => SetNumber("widget_y", Math.Round(value));
    }

    /// <summary>
    /// 预览里拖动挂件后松手。minX 是挂件左边相对候选框左边的位置，yUp 是底边高出候选框上边的距离；
    /// 按挂件中心贴靠左、中、右，三项一起保存。
    /// </summary>
    public void MoveWidget(double minX, double widgetWidth, double boxWidth, double yUp)
    {
        if (!CanEditSkins || double.IsNaN(minX) || double.IsNaN(yUp) || !(boxWidth > 0)) return;
        var (anchor, x) = DecorGeometry.SnapWidget(minX, widgetWidth, boxWidth);
        bool changed = SetX("widget_anchor", anchor, save: false);
        changed |= SetX("widget_x", Math.Round(x), save: false);
        changed |= SetX("widget_y", Math.Round(yUp), save: false);
        if (changed) ScheduleSave();
    }

    public Task ImportWidgetAsync(string path) => ProcessWidgetAsync(path, null, F("widget_remove_background"), F("widget_restore_pixels"));

    public Task ClearWidgetAsync() => ClearAsync(
        new Dictionary<string, object> { ["widget_image"] = "", ["widget_source"] = "", ["widget_pixelated"] = false },
        extra: new[] { WidgetSvgName });

    /// <summary>导出像素画挂件的 SVG。</summary>
    public void ExportWidgetSvg(string outputPath)
    {
        try
        {
            if (SkinsDir is not string dir || WidgetSvgName.Length == 0) return;
            File.Copy(Path.Combine(dir, WidgetSvgName), outputPath, overwrite: true);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            Feedback.Show(FeedbackSeverity.Error, "导出失败", ex.Message);
        }
    }

    private async Task ProcessWidgetAsync(
        string? path, string? source, bool removeBackground, bool restorePixels, string? flagKey = null, bool flag = false)
    {
        if (!CanEditSkins) return;
        SkinImportResult r = await RunSkinJobAsync(() =>
            _service.ImportSkinAsync(new SkinImportRequest("widget", path, source, removeBackground, restorePixels)));
        if (!r.Ok)
        {
            ShowSkinError(r.Error);
            if (flagKey != null) NotifyKey(flagKey);   // 开关弹回去
            return;
        }
        Remember(r);
        var changes = new Dictionary<string, object>
        {
            ["widget_image"] = r.Image,
            ["widget_source"] = r.Source,
            ["widget_pixelated"] = r.Pixelated,
        };
        if (flagKey != null) changes[flagKey] = flag;
        string newSvg = Path.ChangeExtension(r.Image, ".svg");
        await CommitSkinChangeAsync(changes,
            obsolete: new[] { T("widget_image"), WidgetSvgName, T("widget_source") },
            created: path != null ? new[] { r.Image, newSvg, r.Source } : new[] { r.Image, newSvg });
        OnPropertyChanged(nameof(HasWidgetSvg));
    }

    // ---------------------------------------------------------------- 共用

    /// <summary>外观已读到、装饰已开启、没有别的图片在处理时才能改图片。</summary>
    private bool CanEditSkins => _loaded && !SkinBusy && DecorationsEnabled;

    /// <summary>改一个处理开关并从原图重新处理；处理失败时开关保持原样。</summary>
    private Task ReprocessAsync(string role, string flagKey, bool value)
    {
        if (!CanEditSkins)
        {
            OnPropertyChanged(KeyProperties[flagKey][0]);   // 开关弹回去
            return Task.CompletedTask;
        }
        return role switch
        {
            "background" => ProcessBackgroundAsync(null, T("background_source"), value, flagKey, value),
            "widget" => ProcessWidgetAsync(null, T("widget_source"),
                flagKey == "widget_remove_background" ? value : F("widget_remove_background"),
                flagKey == "widget_restore_pixels" ? value : F("widget_restore_pixels"), flagKey, value),
            _ => ProcessFrameAsync(null, T("frame_source"),
                flagKey == "frame_remove_background" ? value : F("frame_remove_background"),
                flagKey == "frame_restore_pixels" ? value : F("frame_restore_pixels"), flagKey, value),
        };
    }

    private async Task ClearAsync(IReadOnlyDictionary<string, object> changes, IEnumerable<string>? extra = null)
    {
        if (!_loaded || SkinBusy) return;
        var old = changes.Keys.Select(T).Concat(extra ?? Array.Empty<string>()).ToList();
        await RunSkinJobAsync(async () => await CommitSkinChangeAsync(changes, old, Array.Empty<string>()));
        OnPropertyChanged(nameof(HasWidgetSvg));
    }

    private static int AnchorIndex(double v) => v < 0.25 ? 0 : v > 0.75 ? 2 : 1;
}

/// <summary>图片的像素尺寸和帧数。</summary>
public sealed record SkinImageInfo(int Width, int Height, int Frames)
{
    /// <summary>读 PNG（含 APNG 帧数）或 GIF 的文件头；读不出时返回 null。</summary>
    public static SkinImageInfo? Read(string path)
    {
        try
        {
            using var f = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite);
            byte[] head = new byte[4096];
            int n = f.Read(head, 0, head.Length);
            return Parse(head.AsSpan(0, n));
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException)
        {
            return null;
        }
    }

    public static SkinImageInfo? Parse(ReadOnlySpan<byte> b)
    {
        if (b.Length >= 24 && b[0] == 0x89 && b[1] == (byte)'P' && b[2] == (byte)'N' && b[3] == (byte)'G')
        {
            int w = BigEndian(b[16..]), h = BigEndian(b[20..]);
            int frames = 1;
            // IHDR 之后的块里找 acTL（APNG 帧数），只看文件头这一段
            for (int pos = 8; pos + 12 <= b.Length;)
            {
                int len = BigEndian(b[pos..]);
                if (len < 0) break;
                if (b[(pos + 4)..(pos + 8)].SequenceEqual("acTL"u8) && pos + 12 <= b.Length)
                {
                    frames = Math.Max(1, BigEndian(b[(pos + 8)..]));
                    break;
                }
                if (b[(pos + 4)..(pos + 8)].SequenceEqual("IDAT"u8)) break;
                pos += 12 + len;
            }
            return w > 0 && h > 0 ? new SkinImageInfo(w, h, frames) : null;
        }
        if (b.Length >= 10 && b[0] == (byte)'G' && b[1] == (byte)'I' && b[2] == (byte)'F')
        {
            int w = b[6] | (b[7] << 8), h = b[8] | (b[9] << 8);
            return w > 0 && h > 0 ? new SkinImageInfo(w, h, 1) : null;
        }
        return null;
    }

    private static int BigEndian(ReadOnlySpan<byte> b) => (b[0] << 24) | (b[1] << 16) | (b[2] << 8) | b[3];
}
