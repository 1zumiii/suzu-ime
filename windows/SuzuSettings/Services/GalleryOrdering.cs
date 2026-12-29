namespace SuzuSettings.Services;

/// <summary>画廊列表的一项：本地外观，或本地还没有的在线外观。Key 是位置键（见 <see cref="GalleryOrdering"/>）。</summary>
public sealed record GalleryEntry(string Key, GalleryThemeItem? Local, GalleryCatalogTheme? Online)
{
    public bool IsLocal => Local != null;
}

/// <summary>
/// 本地与在线外观合在一个列表里，位置在本次打开期间保持稳定（Mac GalleryOrdering）：
/// <list type="bullet">
/// <item>slots 是上一次显示的顺序，每个位置记着具体是哪一项；</item>
/// <item>在线外观下载后、画廊外观删除后（又变回在线外观）都留在原位；</item>
/// <item>新导入、新保存的本地外观（slots 里没有）排在最前；</item>
/// <item>新出现的在线外观按发布时间从新到旧插进来，和本地外观的加入时间比，没写时间的排在最后；</item>
/// <item>拖拽排序由 <see cref="ThemeLibrary.Move"/> 同步改 slots。</item>
/// </list>
/// </summary>
public static class GalleryOrdering
{
    /// <summary>画廊来的外观不论在本地还是在线都用同一个键（G:在线 id）；其余本地外观用 L:本地 id。</summary>
    public static string Key(GalleryThemeItem item) => item.Meta.GalleryId is string g ? "G:" + g : "L:" + item.Id;

    /// <summary>各本地外观的位置键；两份外观来自同一个在线外观时（手动复制过），后一份改用 L:本地 id，免得键重复。</summary>
    public static List<string> Keys(IReadOnlyList<GalleryThemeItem> locals)
    {
        var seen = new HashSet<string>(StringComparer.Ordinal);
        return locals.Select(item =>
        {
            string k = Key(item);
            return seen.Add(k) ? k : "L:" + item.Id;
        }).ToList();
    }

    public static List<GalleryEntry> Merge(IReadOnlyList<string> slots, IReadOnlyList<GalleryThemeItem> locals,
        IReadOnlyList<GalleryCatalogTheme> remote)
    {
        List<string> localKeys = Keys(locals);
        var localByKey = new Dictionary<string, GalleryThemeItem>(StringComparer.Ordinal);
        for (int i = 0; i < locals.Count; i++) localByKey[localKeys[i]] = locals[i];
        var remoteByKey = new Dictionary<string, GalleryCatalogTheme>(StringComparer.Ordinal);
        foreach (GalleryCatalogTheme t in remote) remoteByKey.TryAdd("G:" + t.Id, t);

        var slotted = new HashSet<string>(slots, StringComparer.Ordinal);
        var result = new List<GalleryEntry>();
        for (int i = 0; i < locals.Count; i++)
        {
            if (!slotted.Contains(localKeys[i])) result.Add(new GalleryEntry(localKeys[i], locals[i], null));
        }
        var placed = new HashSet<string>(result.Select(e => e.Key), StringComparer.Ordinal);
        foreach (string k in slots)
        {
            if (placed.Contains(k)) continue;
            if (localByKey.TryGetValue(k, out GalleryThemeItem? item))
            {
                result.Add(new GalleryEntry(k, item, null));
                placed.Add(k);
            }
            else if (remoteByKey.TryGetValue(k, out GalleryCatalogTheme? theme))
            {
                result.Add(new GalleryEntry(k, null, theme));
                placed.Add(k);
            }
        }
        foreach (GalleryCatalogTheme t in remote.OrderByDescending(t => t.PublishedAt ?? DateTimeOffset.MinValue))   // 同一天的保持索引里的先后
        {
            if (!placed.Add("G:" + t.Id)) continue;
            int at = t.PublishedAt is { } published ? result.FindIndex(e => TimeOf(e) < published) : -1;
            result.Insert(at < 0 ? result.Count : at, new GalleryEntry("G:" + t.Id, null, t));
        }
        return result;
    }

    private static DateTimeOffset TimeOf(GalleryEntry e) => e.Local?.Meta.CreatedAt ?? e.Online?.PublishedAt ?? DateTimeOffset.MinValue;
}
