using System.Collections.Concurrent;
using System.Text.Json;
using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>
/// 方寸画廊的本地外观库（Mac ThemeLibraryStore 的文件操作部分）：&lt;用户目录&gt;\gallery\themes\&lt;id&gt;\ 下每个文件夹一项，
/// 排列顺序在 gallery\order.json，当前使用的一项在 gallery\active.txt。
/// <para>
/// 与 Mac 不同的是文件夹内容：Mac 存的是换过本地文件名的外观加 package\ 原样记录；Windows 直接存解开的外观包
/// （appearance.json 与 skins\，逐字节同 ZIP），应用时再走外观页导入外观包的流程（展示图交服务端 skin.normalize，C4），
/// 所以画廊里的图片不会绕过按用途的缩放。
/// </para>
/// 方法都是同步文件操作，调用方放到后台线程；同一时间只应有一个写操作（画廊页用忙碌标志保证，与 Mac 的 busy 相同）。
/// 列表每次改动都换一份新列表（不原地改），界面线程正在遍历旧列表时后台写操作也不会让它出错。
/// </summary>
public sealed partial class ThemeLibrary
{
    private readonly string _galleryDir;
    private List<GalleryThemeItem> _items = new();
    private string? _activeThemeId;

    public ThemeLibrary(string userDir)
    {
        _galleryDir = Path.Combine(userDir, "gallery");
        _activeThemeId = ReadActiveId();
        Refresh();
    }

    public string ThemesRoot => Path.Combine(_galleryDir, "themes");
    private string OrderPath => Path.Combine(_galleryDir, "order.json");
    private string ActivePath => Path.Combine(_galleryDir, "active.txt");

    public IReadOnlyList<GalleryThemeItem> Items => _items;

    /// <summary>官方标识的核对结果（按 id 缓存，Refresh 时去掉已不在的项）。</summary>
    private readonly ConcurrentDictionary<string, bool> _verified = new(StringComparer.Ordinal);

    /// <summary>画廊页“全部”上一次显示的顺序（位置键，见 <see cref="GalleryOrdering"/>），只在本次打开期间有效。</summary>
    public List<string> DisplaySlots { get; set; } = new();

    /// <summary>最近一次从画廊应用的外观；当前外观与它不同时，“当前使用”标记随之消失。</summary>
    public AppearanceSettings? AppliedAppearance { get; private set; }

    /// <summary>当前使用的外观 id，记在 gallery\active.txt。</summary>
    public string? ActiveThemeId
    {
        get => _activeThemeId;
        set
        {
            if (_activeThemeId == value) return;
            _activeThemeId = value;
            try
            {
                if (value == null) File.Delete(ActivePath);
                else
                {
                    Directory.CreateDirectory(_galleryDir);
                    File.WriteAllText(ActivePath, value);
                }
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
                ErrorLog.Write(nameof(ThemeLibrary), ex);
            }
        }
    }

    private string? ReadActiveId()
    {
        try
        {
            string? id = File.Exists(ActivePath) ? File.ReadAllText(ActivePath).Trim() : null;
            return string.IsNullOrEmpty(id) ? null : id;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            return null;
        }
    }

    /// <summary>记下从画廊应用了哪一项（外观页应用成功后调用）。</summary>
    public void MarkApplied(string id, AppearanceSettings applied)
    {
        ActiveThemeId = id;
        AppliedAppearance = applied;
    }

    /// <summary>外观在别处被改动（外观页里调整、菜单导入、恢复上一次）时清掉“当前使用”。刚启动时以当前外观为准。</summary>
    public void AppearanceChanged(AppearanceSettings appearance)
    {
        if (ActiveThemeId == null) return;
        if (AppliedAppearance is AppearanceSettings applied)
        {
            if (applied != appearance) ActiveThemeId = null;
        }
        else
        {
            AppliedAppearance = appearance;
        }
    }

    // ---------------------------------------------------------------- 列表

    /// <summary>
    /// 重读全部外观。文件夹按名字排序后按 meta 的 id 去重（在资源管理器里复制文件夹会得到 id 相同的两份，G1），
    /// 点开头的临时文件夹跳过。按 order.json 排序，没记过的（新导入、新保存的）排在最前。
    /// </summary>
    public void Refresh()
    {
        Dictionary<string, DateTimeOffset> previous = new(StringComparer.Ordinal);
        foreach (GalleryThemeItem old in _items) previous.TryAdd(old.Id, old.Meta.UpdatedAt);
        var loaded = new List<GalleryThemeItem>();
        var seen = new HashSet<string>(StringComparer.Ordinal);
        if (Directory.Exists(ThemesRoot))
        {
            IEnumerable<string> dirs;
            try
            {
                dirs = Directory.GetDirectories(ThemesRoot).OrderBy(d => Path.GetFileName(d), StringComparer.Ordinal).ToList();
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
                dirs = Array.Empty<string>();
            }
            foreach (string dir in dirs)
            {
                if (Path.GetFileName(dir).StartsWith('.')) continue;
                GalleryThemeMeta? meta = GalleryThemeMeta.Read(dir);
                if (meta == null || !seen.Add(meta.Id)) continue;
                AppearanceSettings? settings = ReadSettings(dir);
                if (settings == null) continue;
                loaded.Add(new GalleryThemeItem(meta, dir, settings));
            }
        }

        List<string> order = LoadOrder();
        var index = new Dictionary<string, int>(StringComparer.Ordinal);
        for (int i = 0; i < order.Count; i++) index.TryAdd(order[i], i);   // 手改过的 order.json 可能有重复 id
        loaded.Sort((a, b) =>
        {
            bool ha = index.TryGetValue(a.Id, out int ia), hb = index.TryGetValue(b.Id, out int ib);
            if (ha && hb) return ia.CompareTo(ib);
            if (ha) return 1;   // 新导入、新保存的置前
            if (hb) return -1;
            if (a.Meta.UpdatedAt != b.Meta.UpdatedAt) return b.Meta.UpdatedAt.CompareTo(a.Meta.UpdatedAt);
            return string.Compare(a.Meta.Name, b.Meta.Name, StringComparison.CurrentCultureIgnoreCase);
        });
        _items = loaded;
        // 还没有排序文件时按当前顺序写一份，之后重命名、更新不会让外观跑到最前（G16）
        if (loaded.Count > 0 && !File.Exists(OrderPath)) SaveOrder(loaded.Select(i => i.Id));

        // 已不在的、内容变过（UpdatedAt 变了）的项：内存里的缩略图和核对结果作废；新出现和变过的在后台预热
        var current = loaded.ToDictionary(i => i.Id, i => i.Meta.UpdatedAt, StringComparer.Ordinal);
        foreach (string id in _verified.Keys.Concat(_preview.Keys).Distinct().ToList())
        {
            if (!current.TryGetValue(id, out DateTimeOffset at) || (previous.TryGetValue(id, out DateTimeOffset was) && was != at))
                InvalidateCard(id);
        }
        var valid = new HashSet<string>(current.Keys, StringComparer.Ordinal);
        WarmUp(previous);
        if (ActiveThemeId is string active && !valid.Contains(active)) ActiveThemeId = null;
    }

    /// <summary>只读 appearance.json（不读图片），供卡片预览。读不了的文件夹不显示。</summary>
    private static AppearanceSettings? ReadSettings(string dir)
    {
        try
        {
            string path = Path.Combine(dir, "appearance.json");
            var fi = new FileInfo(path);
            if (!fi.Exists || fi.Length > 256 * 1024) return null;
            using JsonDocument doc = JsonDocument.Parse(File.ReadAllBytes(path));
            if (doc.RootElement.ValueKind != JsonValueKind.Object) return null;
            return AppearanceFormat.FromFlat(AppearanceFormat.FromMac(doc.RootElement));
        }
        catch (Exception ex) when (ex is JsonException or IOException or UnauthorizedAccessException or FormatException)
        {
            return null;
        }
    }

    public IReadOnlyList<GalleryThemeItem> Filtered(GalleryFilter filter) => filter switch
    {
        GalleryFilter.Official => _items.Where(i => _verified.GetValueOrDefault(i.Id)).ToList(),
        GalleryFilter.Scene => _items.Where(i => i.Settings.Extras.Text("scene_theme").Length > 0).ToList(),
        GalleryFilter.Favorites => _items.Where(i => i.Meta.Favorite).ToList(),
        GalleryFilter.Imported => _items.Where(i => i.Meta.Source is GalleryThemeSource.Imported or GalleryThemeSource.Gallery).ToList(),
        GalleryFilter.Custom => _items.Where(i => i.Meta.Source == GalleryThemeSource.Custom).ToList(),
        _ => _items,
    };

    public int Count(GalleryFilter filter) => Filtered(filter).Count;

    public GalleryThemeItem? Find(string id) => _items.FirstOrDefault(i => i.Id == id);

    // ---------------------------------------------------------------- 排序

    private List<string> LoadOrder()
    {
        try
        {
            return File.Exists(OrderPath)
                ? JsonSerializer.Deserialize<List<string>>(File.ReadAllBytes(OrderPath)) ?? new List<string>()
                : new List<string>();
        }
        catch (Exception ex) when (ex is JsonException or IOException or UnauthorizedAccessException)
        {
            return new List<string>();
        }
    }

    private void SaveOrder(IEnumerable<string> ids)
    {
        try
        {
            Directory.CreateDirectory(_galleryDir);
            string tmp = OrderPath + ".tmp";
            File.WriteAllBytes(tmp, JsonSerializer.SerializeToUtf8Bytes(ids.ToList()));
            File.Move(tmp, OrderPath, overwrite: true);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            ErrorLog.Write(nameof(ThemeLibrary), ex);   // 排序文件写不进去不影响使用
        }
    }

    /// <summary>拖拽排序途中只改内存（G15）；松手时调 <see cref="PersistOrder"/>。显示顺序里也挪过去（在线外观可能夹在中间）。</summary>
    public void Move(string fromId, string toId)
    {
        int from = _items.FindIndex(i => i.Id == fromId), to = _items.FindIndex(i => i.Id == toId);
        if (fromId == toId || from < 0 || to < 0) return;
        List<string> keys = GalleryOrdering.Keys(_items);
        string fromKey = keys[from], toKey = keys[to];
        var next = new List<GalleryThemeItem>(_items);
        GalleryThemeItem moved = next[from];
        next.RemoveAt(from);
        next.Insert(to, moved);
        _items = next;
        int a = DisplaySlots.IndexOf(fromKey), b = DisplaySlots.IndexOf(toKey);
        if (a >= 0 && b >= 0)
        {
            string k = DisplaySlots[a];
            DisplaySlots.RemoveAt(a);
            DisplaySlots.Insert(b, k);
        }
    }

    public void PersistOrder() => SaveOrder(_items.Select(i => i.Id));

    /// <summary>按界面上的合并顺序调整本地顺序（在线外观下载后占回原位），与当前不同时才写排序文件。</summary>
    public void AdoptOrder(IReadOnlyList<string> keys)
    {
        List<string> own = GalleryOrdering.Keys(_items);
        var byKey = new Dictionary<string, GalleryThemeItem>(StringComparer.Ordinal);
        for (int i = 0; i < _items.Count; i++) byKey.TryAdd(own[i], _items[i]);
        List<GalleryThemeItem> reordered = keys.Where(byKey.ContainsKey).Select(k => byKey[k]).ToList();
        if (reordered.Count != _items.Count || reordered.Select(i => i.Id).SequenceEqual(_items.Select(i => i.Id))) return;
        _items = reordered;
        PersistOrder();
    }

    // ---------------------------------------------------------------- 收入外观

    /// <summary>外观包文件名去掉“（Suzu 外观预设）”这类后缀后作为默认名字。</summary>
    public static string SuggestedName(string path)
    {
        string name = Path.GetFileNameWithoutExtension(path)
            .Replace("（Suzu 外观预设与制作教程）", "")
            .Replace("（Suzu 外观预设）", "")
            .Replace("(Suzu 外观预设)", "")
            .Trim();
        return name.Length == 0 ? "未命名主题" : name;
    }

    /// <summary>导入一个外观包进画廊（不应用）。customName 为空时按文件名起名。失败时抛出，已建的文件夹删掉。</summary>
    public GalleryThemeItem Import(string zipPath, string? customName = null)
    {
        AppearanceArchive.Contents contents = AppearanceArchive.Read(zipPath);
        string name = string.IsNullOrWhiteSpace(customName) ? SuggestedName(zipPath) : customName.Trim();
        var now = DateTimeOffset.UtcNow;
        var meta = new GalleryThemeMeta
        {
            Id = NewId(), Name = name, Author = contents.Author, Source = GalleryThemeSource.Imported,
            CreatedAt = now, UpdatedAt = now, Signature = contents.Signature, PackageDigest = contents.PackageDigest,
        };
        GalleryThemeItem item = Install(contents.PackageFiles, meta, existingFolder: null);
        Refresh();
        return item;
    }

    /// <summary>批量导入，返回成功数、失败数和最后一个失败原因。只收 .zip。</summary>
    public (int Ok, int Failed, string? LastError) ImportMany(IEnumerable<string> paths)
    {
        int ok = 0, failed = 0;
        string? last = null;
        foreach (string p in paths.Where(p => p.EndsWith(".zip", StringComparison.OrdinalIgnoreCase)))
        {
            try
            {
                AppearanceArchive.Contents contents = AppearanceArchive.Read(p);
                var now = DateTimeOffset.UtcNow;
                Install(contents.PackageFiles, new GalleryThemeMeta
                {
                    Id = NewId(), Name = SuggestedName(p), Author = contents.Author, Source = GalleryThemeSource.Imported,
                    CreatedAt = now, UpdatedAt = now, Signature = contents.Signature, PackageDigest = contents.PackageDigest,
                }, existingFolder: null);
                ok++;
            }
            catch (Exception ex) when (IsLibraryError(ex))
            {
                failed++;
                last = ex is AppearanceArchive.InvalidArchiveException ? ex.Message : "无法读取主题包";
            }
        }
        Refresh();
        return (ok, failed, last);
    }

    /// <summary>
    /// 把当前外观存为画廊里的自制外观。package 由 <see cref="AppearanceArchive.BuildPackage"/> 从外观页当前外观打出（带作者）。
    /// 存下后标为当前使用。
    /// </summary>
    public GalleryThemeItem SaveCurrent(IReadOnlyDictionary<string, byte[]> package, string name, string author, AppearanceSettings current)
    {
        string trimmed = name.Trim();
        if (trimmed.Length == 0) throw new AppearanceArchive.InvalidArchiveException("请填写主题名称");
        var now = DateTimeOffset.UtcNow;
        var meta = new GalleryThemeMeta
        {
            Id = NewId(), Name = trimmed, Author = ThemeVerification.SanitizedAuthor(author), Source = GalleryThemeSource.Custom,
            CreatedAt = now, UpdatedAt = now, PackageDigest = ThemeVerification.PackageDigest(package),
        };
        GalleryThemeItem item = Install(package, meta, existingFolder: null);
        Refresh();
        MarkApplied(item.Id, current);
        return item;
    }

    /// <summary>用当前外观覆盖一项已有外观：保留 id、名字、作者、来源、收藏和创建时间，签名清掉（内容已不是签过的那份，G3）。</summary>
    public GalleryThemeItem Overwrite(GalleryThemeItem item, IReadOnlyDictionary<string, byte[]> package, AppearanceSettings current)
    {
        WaitForCard(item.Id);
        GalleryThemeMeta meta = item.Meta.Clone();
        meta.UpdatedAt = DateTimeOffset.UtcNow;
        meta.Signature = null;
        meta.ContentDigest = null;
        meta.LegacyOfficial = false;
        meta.PackageDigest = ThemeVerification.PackageDigest(package);
        GalleryThemeItem result = Install(package, meta, existingFolder: item.Folder);
        InvalidateCard(item.Id);
        Refresh();
        MarkApplied(item.Id, current);
        return result;
    }

    /// <summary>
    /// 收入在线画廊下载的外观包。带签名（索引里或包里）的必须用内置公钥验过包的实际指纹，且与索引声称的指纹一致，否则拒绝安装。
    /// existing 是本机已有的同一外观：原地更新，保留本地 id、名字、收藏和创建时间。
    /// </summary>
    public GalleryThemeItem InstallGalleryPackage(string zipPath, GalleryCatalogTheme theme, GalleryThemeItem? existing)
    {
        if (existing != null) WaitForCard(existing.Id);
        AppearanceArchive.Contents contents = AppearanceArchive.Read(zipPath);
        string? signature = null;
        if ((theme.Signature ?? contents.Signature) is string sig)
        {
            if (contents.PackageDigest is not string pd ||
                (theme.PackageDigest != null && !string.Equals(theme.PackageDigest, pd, StringComparison.OrdinalIgnoreCase)) ||
                !ThemeVerification.VerifySignature(sig, pd))
            {
                throw new OnlineGalleryException("主题包内容与官方签名不符，已拒绝安装");
            }
            signature = sig;
        }
        var now = DateTimeOffset.UtcNow;
        var meta = new GalleryThemeMeta
        {
            Id = existing?.Id ?? NewId(),
            Name = existing?.Meta.Name ?? theme.Name,
            Author = ThemeVerification.SanitizedAuthor(theme.Author),
            Source = GalleryThemeSource.Gallery,
            Version = theme.Version,
            CreatedAt = existing?.Meta.CreatedAt ?? now,
            UpdatedAt = now,
            GalleryId = theme.Id,
            Favorite = existing?.Meta.Favorite ?? false,
            Signature = signature,
            PackageDigest = contents.PackageDigest,
        };
        GalleryThemeItem item = Install(contents.PackageFiles, meta, existing?.Folder);
        if (existing != null) InvalidateCard(existing.Id);
        Refresh();
        return item;
    }

    /// <summary>
    /// 写一项外观：先在 themes\.tmp-* 里写全外观包和 meta.json，再换到目标位置；失败时删掉临时文件夹，原有的一项不动。
    /// </summary>
    private GalleryThemeItem Install(IReadOnlyDictionary<string, byte[]> package, GalleryThemeMeta meta, string? existingFolder) =>
        Install(ThemesRoot, package, meta, existingFolder);

    public static GalleryThemeItem Install(string root, IReadOnlyDictionary<string, byte[]> package, GalleryThemeMeta meta, string? existingFolder)
    {
        Directory.CreateDirectory(root);
        string temp = Path.Combine(root, ".tmp-" + NewId());
        try
        {
            AppearanceArchive.WritePackage(package, temp);
            meta.FileHashes = ThemeVerification.FolderHashes(temp);
            meta.Write(temp);
            string dest = existingFolder ?? Path.Combine(root, meta.Id);
            ReplaceDirectory(root, temp, dest);
            return new GalleryThemeItem(meta, dest, ReadSettings(dest) ?? throw new AppearanceArchive.InvalidArchiveException("请选择 Suzu 导出的主题包 ZIP 文件"));
        }
        catch
        {
            TryDelete(temp);
            throw;
        }
    }

    /// <summary>用 source 文件夹替换 dest：旧的先改名到 .old-*，换好后再删，中途失败时换回去。</summary>
    private static void ReplaceDirectory(string root, string source, string dest)
    {
        if (!Directory.Exists(dest))
        {
            Directory.Move(source, dest);
            return;
        }
        string old = Path.Combine(root, ".old-" + NewId());
        Directory.Move(dest, old);
        try
        {
            Directory.Move(source, dest);
        }
        catch
        {
            Directory.Move(old, dest);
            throw;
        }
        TryDelete(old);
    }

    private static void TryDelete(string dir)
    {
        try
        {
            if (Directory.Exists(dir)) Directory.Delete(dir, recursive: true);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            ErrorLog.Write(nameof(ThemeLibrary), ex);
        }
    }

    private static string NewId() => Guid.NewGuid().ToString("D").ToLowerInvariant();

    public static bool IsLibraryError(Exception ex) =>
        ex is AppearanceArchive.InvalidArchiveException or OnlineGalleryException or IOException or UnauthorizedAccessException
            or InvalidDataException or JsonException or FormatException or NotSupportedException;

    // ---------------------------------------------------------------- 管理

    public void Rename(GalleryThemeItem item, string newName)
    {
        string trimmed = newName.Trim();
        if (trimmed.Length == 0 || trimmed == item.Meta.Name) return;
        GalleryThemeMeta meta = item.Meta.Clone();
        meta.Name = trimmed;
        meta.UpdatedAt = DateTimeOffset.UtcNow;
        meta.Write(item.Folder);
        Refresh();
    }

    /// <summary>切换收藏，返回切换后的值。</summary>
    public bool ToggleFavorite(GalleryThemeItem item)
    {
        GalleryThemeMeta meta = item.Meta.Clone();
        meta.Favorite = !meta.Favorite;
        meta.Write(item.Folder);
        _items = _items.Select(x => x.Id == item.Id ? x with { Meta = meta } : x).ToList();
        return meta.Favorite;
    }

    public void Delete(GalleryThemeItem item)
    {
        WaitForCard(item.Id);
        Directory.Delete(item.Folder, recursive: true);
        InvalidateCard(item.Id);
        if (ActiveThemeId == item.Id) ActiveThemeId = null;
        _items = _items.Where(i => i.Id != item.Id).ToList();
        PersistOrder();
        Refresh();
    }

    /// <summary>
    /// 导出为外观包。文件夹就是原包，所以总是原样打包；文件夹内容与签名时一致（指纹没变）才带上签名，
    /// 被改过的不带，接收方看到的是未验证的外观。
    /// </summary>
    public void Export(GalleryThemeItem item, string outputPath)
    {
        AppearanceArchive.Contents contents = AppearanceArchive.ReadFolder(item.Folder);
        bool intact = item.Meta.Signature != null && contents.PackageDigest == item.Meta.PackageDigest &&
                      ThemeVerification.VerifySignature(item.Meta.Signature, contents.PackageDigest);
        AppearanceArchive.WriteZip(contents.PackageFiles, intact ? item.Meta.Signature : null, outputPath);
    }

    // ---------------------------------------------------------------- 官方标识

    /// <summary>
    /// 官方外观：文件夹里的外观包现算指纹与收入时记下的一致，且签名能用内置公钥验过。结果记进 .verify.json，
    /// 文件大小和修改时间没变时沿用（Mac GalleryCardPrep 的做法），变了才重新哈希。
    /// </summary>
    public bool IsVerifiedOfficial(GalleryThemeItem item)
    {
        if (_verified.TryGetValue(item.Id, out bool cached)) return cached;
        bool ok = Verify(item, cacheOnly: false) ?? false;
        _verified[item.Id] = ok;
        return ok;
    }

    /// <summary>只读已核对的结果，不哈希文件（界面线程用）；还没核对过的当作不是官方。</summary>
    public bool CachedOfficial(GalleryThemeItem item) => _verified.GetValueOrDefault(item.Id);

    /// <summary>核对全部外观的官方标识（后台调用，筛选栏的“官方”计数要用）。</summary>
    public void PrepareVerification()
    {
        foreach (GalleryThemeItem item in _items.ToList()) IsVerifiedOfficial(item);
    }

    private sealed record VerifyRecord(string Key, Dictionary<string, string> Stamps, bool Ok);

    /// <summary>核对官方标识；cacheOnly 时只读 .verify.json，没有可用记录返回 null（界面线程用）。</summary>
    private static bool? Verify(GalleryThemeItem item, bool cacheOnly)
    {
        GalleryThemeMeta m = item.Meta;
        if (m.Signature == null || m.PackageDigest == null) return false;
        string key = m.Signature + "|" + m.PackageDigest;
        string recordPath = Path.Combine(item.Folder, ".verify.json");
        Dictionary<string, string> stamps = FileStamps(item.Folder);
        try
        {
            if (File.Exists(recordPath) && JsonSerializer.Deserialize<VerifyRecord>(File.ReadAllBytes(recordPath)) is { } rec &&
                rec.Key == key && rec.Stamps.Count == stamps.Count && rec.Stamps.All(kv => stamps.GetValueOrDefault(kv.Key) == kv.Value))
            {
                return rec.Ok;
            }
        }
        catch (Exception ex) when (ex is JsonException or IOException or UnauthorizedAccessException)
        {
        }
        if (cacheOnly) return null;
        bool ok;
        try
        {
            string? digest = AppearanceArchive.ReadFolder(item.Folder).PackageDigest;
            ok = digest == m.PackageDigest && ThemeVerification.VerifySignature(m.Signature, digest);
        }
        catch (Exception ex) when (IsLibraryError(ex))
        {
            ok = false;
        }
        try
        {
            File.WriteAllBytes(recordPath, JsonSerializer.SerializeToUtf8Bytes(new VerifyRecord(key, stamps, ok)));
            File.SetAttributes(recordPath, File.GetAttributes(recordPath) | FileAttributes.Hidden);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
        }
        return ok;
    }

    /// <summary>外观内容文件的“大小-修改时间”，只用来判断缓存是否过期。</summary>
    private static Dictionary<string, string> FileStamps(string dir)
    {
        var stamps = new Dictionary<string, string>(StringComparer.Ordinal);
        try
        {
            foreach (string rel in ThemeVerification.ContentFiles(dir))
            {
                var fi = new FileInfo(Path.Combine(dir, rel.Replace('/', Path.DirectorySeparatorChar)));
                stamps[rel] = fi.Length + "-" + fi.LastWriteTimeUtc.Ticks;
            }
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
        }
        return stamps;
    }

    /// <summary>卡片上显示的作者。未验证的作者不能显示成官方作者名，免得只差一个图标就被当成官方（G13）。</summary>
    public string DisplayAuthor(GalleryThemeItem item)
    {
        if (_verified.GetValueOrDefault(item.Id)) return ThemeVerification.OfficialAuthorName;
        string author = ThemeVerification.SanitizedAuthor(item.Meta.Author);
        return string.Equals(author, ThemeVerification.OfficialAuthorName, StringComparison.OrdinalIgnoreCase) ? "" : author;
    }

    /// <summary>卡片右上角的“动态”标记。</summary>
    public static bool IsAnimated(GalleryThemeItem item) => ThemeMotion.IsAnimated(item.Settings, item.ImagePath);
}
