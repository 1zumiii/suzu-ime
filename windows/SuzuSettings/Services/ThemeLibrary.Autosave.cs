using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using SuzuSettings.Models;

namespace SuzuSettings.Services;

// “我的主题”即改即存、主题包只读要用到的文件操作（Mac ThemeAutosave 的文件部分），什么时候存见 GalleryViewModel.Autosave.cs：
// - gallery\scratch\：临时画布，改主题包时的样子，固定只有一份；
// - gallery\opened\<id>\：当前主题打开时的原样，第一次改动前留一份，只留当前这一个；
// - gallery\canvas.json：画布上次认定是哪张卡片、当时的样子，下次打开据此接着存。
public sealed partial class ThemeLibrary
{
    public const string ScratchId = "000000-scratch";

    private string ScratchFolder => Path.Combine(_galleryDir, "scratch");
    private string OpenedRoot => Path.Combine(_galleryDir, "opened");
    private string CanvasPath => Path.Combine(_galleryDir, "canvas.json");

    /// <summary>临时画布，没改过主题包时为 null。不在 <see cref="Items"/> 里。</summary>
    public GalleryThemeItem? Scratch { get; private set; }

    /// <summary>当前用的卡片，含临时画布。</summary>
    public GalleryThemeItem? ActiveItem => ActiveThemeId is string id ? Find(id) : null;

    private GalleryThemeItem? ReadScratch() =>
        GalleryThemeMeta.Read(ScratchFolder) is { } meta && meta.Id == ScratchId && ReadSettings(ScratchFolder) is { } settings
            ? new(meta, ScratchFolder, settings) : null;

    /// <summary>把画布存回一张“我的主题”，或存成临时画布（item 为 null 时新建）。名称、作者、收藏和加入时间不变。</summary>
    public void StoreCard(GalleryThemeItem? item, IReadOnlyDictionary<string, byte[]> package)
    {
        var now = DateTimeOffset.UtcNow;
        bool scratch = item == null || item.Id == ScratchId;
        GalleryThemeMeta meta = item?.Meta.Clone() ??
            new GalleryThemeMeta { Id = ScratchId, Name = "临时画布", Source = GalleryThemeSource.Custom, CreatedAt = now };
        if (!scratch) KeepOpened(item!);
        meta.UpdatedAt = now;
        meta.Signature = null;
        meta.ContentDigest = null;
        meta.LegacyOfficial = false;
        meta.PackageDigest = ThemeVerification.PackageDigest(package);
        WaitForCard(meta.Id);
        Install(scratch ? _galleryDir : ThemesRoot, package, meta, scratch ? ScratchFolder : item!.Folder);
        InvalidateCard(meta.Id);
        Refresh();
    }

    /// <summary>临时画布已经另存成卡片，不用再留。</summary>
    public void ClearScratch()
    {
        WaitForCard(ScratchId);
        TryDelete(ScratchFolder);
        InvalidateCard(ScratchId);
        Scratch = null;
    }

    private void KeepOpened(GalleryThemeItem item)
    {
        string copy = Path.Combine(OpenedRoot, item.Id);
        if (Directory.Exists(copy)) return;
        TryDelete(OpenedRoot);
        string temp = Path.Combine(OpenedRoot, ".tmp-" + NewId());
        CopyFolder(item.Folder, temp);
        Directory.Move(temp, copy);
    }

    private static void CopyFolder(string from, string to)
    {
        Directory.CreateDirectory(to);
        foreach (string f in Directory.GetFiles(from)) File.Copy(f, Path.Combine(to, Path.GetFileName(f)));
        foreach (string d in Directory.GetDirectories(from)) CopyFolder(d, Path.Combine(to, Path.GetFileName(d)));
    }

    public void ClearOpened() => TryDelete(OpenedRoot);

    public bool CanRevert(GalleryThemeItem item) =>
        item.Id == ActiveThemeId && item.Id != ScratchId && Directory.Exists(Path.Combine(OpenedRoot, item.Id));

    /// <summary>卡片回到打开时的样子，名称和收藏不变。</summary>
    public void RestoreOpened(GalleryThemeItem item)
    {
        GalleryThemeMeta meta = (Find(item.Id) ?? item).Meta.Clone();
        AppearanceArchive.Contents contents = AppearanceArchive.ReadFolder(Path.Combine(OpenedRoot, item.Id));
        meta.UpdatedAt = DateTimeOffset.UtcNow;
        meta.PackageDigest = contents.PackageDigest;
        WaitForCard(item.Id);
        Install(contents.PackageFiles, meta, item.Folder);
        InvalidateCard(item.Id);
        Refresh();
    }

    // ---------------------------------------------------------------- 画布上是哪张卡片

    private sealed record CanvasRecord(string Id, string Look);

    public void RememberCanvas(string id, string look)
    {
        try
        {
            Directory.CreateDirectory(_galleryDir);
            string tmp = CanvasPath + ".tmp";
            File.WriteAllBytes(tmp, JsonSerializer.SerializeToUtf8Bytes(new CanvasRecord(id, look)));
            File.Move(tmp, CanvasPath, overwrite: true);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            ErrorLog.Write(nameof(ThemeLibrary), ex);   // 记不下来时，下次打开按内容认
        }
    }

    /// <summary>
    /// 认出画布上是哪张卡片，正在用的优先；都不是时返回 null。先看上次的记录，对不上再按内容比：
    /// 套用时图片重新编码、场景另起编号，所以只比原图和去掉名字的场景内容。
    /// </summary>
    public GalleryThemeItem? Identify(string look, AppearanceSettings canvas, Func<IReadOnlyDictionary<string, byte[]>> package)
    {
        IEnumerable<GalleryThemeItem> all = Scratch is { } s ? _items.Append(s) : _items;
        List<GalleryThemeItem> ordered = all.OrderBy(i => i.Id != ActiveThemeId).ToList();
        if (ReadCanvas() is { } last && last.Id == ActiveThemeId && last.Look == look && Find(last.Id) is { } known) return known;
        IReadOnlyDictionary<string, byte[]>? mine = null;
        foreach (GalleryThemeItem item in ordered)
        {
            if (item.Settings.FontSize != canvas.FontSize || SceneBase(item.Settings) != SceneBase(canvas)) continue;
            try
            {
                mine ??= package();
                if (SameTheme(mine, AppearanceArchive.ReadFolder(item.Folder).PackageFiles)) return item;
            }
            catch (Exception ex) when (IsLibraryError(ex))
            {
                if (mine == null) return null;   // 画布自己缺图，比不了
            }
        }
        return null;
    }

    private CanvasRecord? ReadCanvas()
    {
        try
        {
            return File.Exists(CanvasPath) ? JsonSerializer.Deserialize<CanvasRecord>(File.ReadAllBytes(CanvasPath)) : null;
        }
        catch (Exception ex) when (ex is JsonException or IOException or UnauthorizedAccessException)
        {
            return null;
        }
    }

    private static string SceneBase(AppearanceSettings s) =>
        s.Extras.Text("scene_theme") is { Length: > 0 } id ? SceneDocument.Identify(id).BaseId : "";

    private static bool SameTheme(IReadOnlyDictionary<string, byte[]> a, IReadOnlyDictionary<string, byte[]> b)
    {
        if (!JsonNode.DeepEquals(Plain(a), Plain(b)) || SceneText(a) != SceneText(b)) return false;
        Dictionary<string, byte[]> images = Images(a), others = Images(b);
        return images.Count == others.Count && images.All(kv => others.TryGetValue(kv.Key, out byte[]? bytes) &&
            (bytes.AsSpan().SequenceEqual(kv.Value) || images.ContainsKey(kv.Key + "-original")));   // 有原图的只比原图
    }

    private static Dictionary<string, byte[]> Images(IReadOnlyDictionary<string, byte[]> files) =>
        files.Where(f => f.Key.StartsWith("skins/", StringComparison.Ordinal))
            .ToDictionary(f => Path.GetFileNameWithoutExtension(f.Key), f => f.Value, StringComparer.Ordinal);

    private static string SceneText(IReadOnlyDictionary<string, byte[]> files) =>
        files.FirstOrDefault(f => f.Key.StartsWith("scenes/", StringComparison.Ordinal) && f.Key.EndsWith(".json", StringComparison.Ordinal)) is { Key: { } path, Value: { } text }
            ? SceneDocument.Parse(Path.GetFileNameWithoutExtension(path), Encoding.UTF8.GetString(text))?.TextWithoutName() ?? "" : "";

    /// <summary>外观文件去掉作者、最低版本这些说明，图片只留用途，场景只留来源。</summary>
    private static JsonNode? Plain(IReadOnlyDictionary<string, byte[]> files)
    {
        if (JsonNode.Parse(files["appearance.json"]) is not JsonObject root) return null;
        root.Remove("author");
        root.Remove("minAppVersion");
        if (root["sceneTheme"]?.GetValue<string>() is { Length: > 0 } scene) root["sceneTheme"] = SceneDocument.Identify(scene).BaseId;
        void Strip(JsonObject o)
        {
            foreach (string key in o.Select(p => p.Key).ToList())
            {
                if (o[key] is JsonObject inner) Strip(inner);
                else if (o[key] is JsonValue v && v.TryGetValue(out string? name) && files.ContainsKey("skins/" + name)) o[key] = Path.GetFileNameWithoutExtension(name);
            }
        }
        Strip(root);
        return root;
    }
}
