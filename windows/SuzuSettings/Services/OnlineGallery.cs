using System.Security.Cryptography;
using System.Text.Json;
using SuzuSettings.Models;

namespace SuzuSettings.Services;

public sealed class OnlineGalleryException : Exception
{
    public OnlineGalleryException(string message) : base(message) { }
}

/// <summary>
/// 在线画廊索引里的一项（Mac GalleryCatalog.Theme）。PackagePath 和预览图是相对索引地址的路径。
/// Appearance 是包内外观设置（不含图片），不下载就能画出卡片预览；解不开时为 null，卡片用默认外观。
/// </summary>
public sealed record GalleryCatalogTheme(
    string Id,
    string Name,
    string Author,
    string Version,
    string MinAppVersion,
    IReadOnlyList<string> Tags,
    string Description,
    string PackagePath,
    long PackageSize,
    string PackageSha256,
    string? PackageDigest,
    string? ContentDigest,
    string? Signature,
    string? PreviewBackground,
    string? PreviewWidget,
    string? PreviewFrameTop,
    string? PreviewScene,
    bool Animated,
    AppearanceSettings? Appearance,
    DateTimeOffset? PublishedAt = null,
    bool Traced = false)
{
    /// <summary>索引声称的官方签名能用内置公钥验过（下载安装时还要核对包的实际指纹）。</summary>
    public bool ClaimsOfficial => ThemeVerification.VerifySignature(Signature, PackageDigest);
}

/// <summary>在线外观的预览图。Scene 是场景外观的整张效果图（2 倍像素）：场景随外观包下载，下载前画不出来。</summary>
public sealed record OnlinePreviews(byte[]? Background, byte[]? Widget, byte[]? FrameTop, byte[]? Scene);

/// <summary>本地画廊里与某个在线外观的对应关系。</summary>
public abstract record OnlineThemeStatus
{
    public sealed record NotInstalled : OnlineThemeStatus;
    public sealed record Installed(string LocalId) : OnlineThemeStatus;
    public sealed record UpdateAvailable(string LocalId, string From) : OnlineThemeStatus;
    public sealed record NeedsAppUpdate(string MinVersion) : OnlineThemeStatus;
}

/// <summary>
/// 在线画廊（Mac GalleryOnlineStore 的 OnlineGallery）：画廊源是一个静态站点，catalog.json 加上它用相对路径引用的外观包与预览图。
/// 外观包下载后核对体积与 SHA-256，再走与本地导入相同的解包流程；带签名的是官方外观，只用内置公钥验签，
/// 并要求包的实际指纹与索引一致，对不上就拒绝安装；没签名的照常安装，不显示官方标识。
/// </summary>
public sealed class OnlineGallery
{
    public static readonly Uri DefaultCatalogUrl = new("https://raw.githubusercontent.com/1zumiii/suzu-gallery/main/catalog.json");

    /// <summary>自制外观“去画廊分享”打开的投稿说明。</summary>
    public static readonly Uri ShareUrl = new("https://github.com/1zumiii/suzu-gallery/blob/main/CONTRIBUTING.md");

    private const long PreviewLimit = 8L * 1024 * 1024;

    private readonly HttpClient _http;
    private readonly string _sourcePath;
    private readonly SemVer? _appVersion;

    /// <param name="http">发请求用的客户端（测试换成假的）。</param>
    /// <param name="appVersion">本机 Suzu 版本，判断外观是否要求更新 Suzu；null（开发时直接运行）不判断。</param>
    /// <param name="stateDir">记换过的下载源的目录，默认 %LOCALAPPDATA%\Suzu\state。</param>
    /// <param name="catalogUrl">指定索引地址（无界面自检用），不读也不写记下的下载源。</param>
    public OnlineGallery(HttpClient http, SemVer? appVersion, string? stateDir = null, Uri? catalogUrl = null)
    {
        _http = http;
        _appVersion = appVersion;
        stateDir ??= Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Suzu", "state");
        _sourcePath = Path.Combine(stateDir, "gallery_source.txt");
        CatalogUrl = catalogUrl ?? ReadSource() ?? DefaultCatalogUrl;
        _contentBase = CatalogUrl;
    }

    public static HttpClient CreateClient(SemVer? version)
    {
        var http = new HttpClient { Timeout = TimeSpan.FromSeconds(30) };
        http.DefaultRequestHeaders.UserAgent.ParseAdd($"Suzu-Windows/{version?.ToString() ?? "0.0.0"}");
        http.DefaultRequestHeaders.CacheControl = new System.Net.Http.Headers.CacheControlHeaderValue { NoCache = true };
        return http;
    }

    public Uri CatalogUrl { get; private set; }

    /// <summary>官方源（GitHub）连不上时改读的 Suzu 镜像索引，外观包和预览图也从镜像取。</summary>
    public static readonly Uri MirrorCatalogUrl = new(ReleaseMirror.Base + "gallery/catalog.json");

    /// <summary>镜像索引依次可试的线路：Cloudflare，再 EdgeOne。</summary>
    private static readonly Uri[] MirrorCatalogUrls = ReleaseMirror.Alternates(MirrorCatalogUrl.AbsoluteUri).Select(u => new Uri(u)).ToArray();

    /// <summary>外观包和预览图按这份索引的地址解析相对路径。</summary>
    private Uri _contentBase = DefaultCatalogUrl;

    /// <summary>非官方源时页面上注明来源。</summary>
    public bool IsCustomSource => CatalogUrl != DefaultCatalogUrl;

    public IReadOnlyList<GalleryCatalogTheme> Themes { get; private set; } = Array.Empty<GalleryCatalogTheme>();

    private Uri? ReadSource()
    {
        try
        {
            string? text = File.Exists(_sourcePath) ? File.ReadAllText(_sourcePath).Trim() : null;
            return text != null && IsWebUrl(text, out Uri? u) ? u : null;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            return null;
        }
    }

    /// <summary>换下载源；null 或官方地址恢复官方源。换源后清掉已读的索引，由调用方重新 <see cref="LoadAsync"/>。</summary>
    public void SetSource(Uri? url)
    {
        if (url != null && url.Scheme != Uri.UriSchemeHttps && url.Scheme != Uri.UriSchemeHttp)
            throw new OnlineGalleryException("下载源须为 http 或 https 地址");
        try
        {
            if (url == null || url == DefaultCatalogUrl)
            {
                if (File.Exists(_sourcePath)) File.Delete(_sourcePath);
            }
            else
            {
                Directory.CreateDirectory(Path.GetDirectoryName(_sourcePath)!);
                File.WriteAllText(_sourcePath, url.AbsoluteUri);
            }
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            ErrorLog.Write(nameof(OnlineGallery), ex);
        }
        Uri next = url ?? DefaultCatalogUrl;
        if (next == CatalogUrl) return;
        CatalogUrl = next;
        _contentBase = next;
        Themes = Array.Empty<GalleryCatalogTheme>();
    }

    private static bool IsWebUrl(string s, out Uri? u) =>
        Uri.TryCreate(s, UriKind.Absolute, out u) && (u.Scheme == Uri.UriSchemeHttps || u.Scheme == Uri.UriSchemeHttp);

    /// <summary>读画廊索引。schemaVersion 不是 1 时报“请更新 Suzu”。缺必需字段的条目跳过，不让一项坏数据拖垮整个画廊。</summary>
    public async Task LoadAsync(CancellationToken ct = default)
    {
        if (IsCustomSource)
        {
            Themes = ParseCatalog(await FetchAsync(CatalogUrl, CatalogLimit, ct));
            _contentBase = CatalogUrl;
            return;
        }
        // 按应用级资源线路排序做延迟竞速，先拿到有效索引的就用；外观包照样核对哈希和官方签名
        string[] sources = NetworkRoutes.Shared.OrderedResourceUrls(CatalogUrl.AbsoluteUri, MirrorCatalogUrl.AbsoluteUri);
        (Themes, _contentBase) = await ReleaseMirror.HedgedAsync(
            sources, (url, c) => LoadFromAsync(new Uri(url), c), ct);
    }

    private const long CatalogLimit = 4L * 1024 * 1024;

    private async Task<(IReadOnlyList<GalleryCatalogTheme> Themes, Uri Url)> LoadFromAsync(Uri url, CancellationToken ct) =>
        (ParseCatalog(await FetchAsync(url, CatalogLimit, ct)), url);

    public static IReadOnlyList<GalleryCatalogTheme> ParseCatalog(byte[] data)
    {
        using JsonDocument doc = JsonDocument.Parse(data);
        JsonElement root = doc.RootElement;
        if (root.ValueKind != JsonValueKind.Object || !root.TryGetProperty("schemaVersion", out JsonElement v) ||
            v.ValueKind != JsonValueKind.Number || v.GetDouble() != 1)
        {
            throw new OnlineGalleryException("画廊索引版本不受支持，请更新 Suzu");
        }
        var list = new List<GalleryCatalogTheme>();
        if (!root.TryGetProperty("themes", out JsonElement themes) || themes.ValueKind != JsonValueKind.Array) return list;
        foreach (JsonElement t in themes.EnumerateArray())
        {
            if (ParseTheme(t) is GalleryCatalogTheme theme) list.Add(theme);
        }
        return list;
    }

    private static GalleryCatalogTheme? ParseTheme(JsonElement t)
    {
        if (t.ValueKind != JsonValueKind.Object) return null;
        string? Str(JsonElement o, string key) =>
            o.TryGetProperty(key, out JsonElement e) && e.ValueKind == JsonValueKind.String ? e.GetString() : null;
        string? id = Str(t, "id"), name = Str(t, "name"), author = Str(t, "author"), version = Str(t, "version");
        if (id == null || name == null || author == null || version == null) return null;
        if (!t.TryGetProperty("package", out JsonElement pkg) || pkg.ValueKind != JsonValueKind.Object) return null;
        string? path = Str(pkg, "path"), sha = Str(pkg, "sha256");
        if (path == null || sha == null || !pkg.TryGetProperty("size", out JsonElement size) ||
            size.ValueKind != JsonValueKind.Number || !size.TryGetInt64(out long packageSize))
        {
            return null;
        }
        JsonElement previews = t.TryGetProperty("previews", out JsonElement p) && p.ValueKind == JsonValueKind.Object ? p : default;
        string? Preview(string key) => previews.ValueKind == JsonValueKind.Object ? Str(previews, key) : null;
        AppearanceSettings? appearance = null;
        if (t.TryGetProperty("appearance", out JsonElement a) && a.ValueKind == JsonValueKind.Object)
        {
            try
            {
                appearance = AppearanceFormat.FromFlat(AppearanceFormat.FromMac(a));
            }
            catch (Exception ex) when (ex is FormatException or InvalidOperationException or JsonException)
            {
            }
        }
        var tags = t.TryGetProperty("tags", out JsonElement tg) && tg.ValueKind == JsonValueKind.Array
            ? tg.EnumerateArray().Where(e => e.ValueKind == JsonValueKind.String).Select(e => e.GetString()!).ToList()
            : new List<string>();
        return new GalleryCatalogTheme(
            id, name, ThemeVerification.SanitizedAuthor(author), version, Str(t, "minAppVersion") ?? "0.0.0", tags,
            Str(t, "description") ?? "", path, packageSize, sha, Str(t, "packageDigest"), Str(t, "contentDigest"),
            Str(t, "signature"), Preview("background"), Preview("widget"), Preview("frameTop"), Preview("scene"),
            t.TryGetProperty("animated", out JsonElement an) && an.ValueKind == JsonValueKind.True, appearance,
            DateTimeOffset.TryParse(Str(t, "publishedAt"), System.Globalization.CultureInfo.InvariantCulture,
                System.Globalization.DateTimeStyles.AssumeUniversal, out DateTimeOffset published) ? published : null,
            t.TryGetProperty("traced", out JsonElement rt) && rt.ValueKind == JsonValueKind.True);
    }

    /// <summary>这个在线外观在本机的状态：要求更新 Suzu、没装、已装、有更新。</summary>
    public OnlineThemeStatus StatusOf(GalleryCatalogTheme theme, ThemeLibrary library)
    {
        if (SemVer.Parse(theme.MinAppVersion) is SemVer need && _appVersion is SemVer have && need > have)
            return new OnlineThemeStatus.NeedsAppUpdate(need.ToString());
        if (LocalItem(theme, library) is not GalleryThemeItem local) return new OnlineThemeStatus.NotInstalled();
        if (SemVer.Parse(local.Meta.Version) is SemVer mine && SemVer.Parse(theme.Version) is SemVer latest && mine < latest)
            return new OnlineThemeStatus.UpdateAvailable(local.Id, local.Meta.Version);
        return new OnlineThemeStatus.Installed(local.Id);
    }

    /// <summary>
    /// 本地画廊里对应这个在线外观的一项：先按 galleryId 找；找不到时按外观包指纹认出以前手动导入的同一外观，
    /// 下载时原地转成画廊来源，不另存一份。（Mac 还按旧指纹 contentDigest 认，Windows 没有旧外观，不需要。）
    /// </summary>
    public static GalleryThemeItem? LocalItem(GalleryCatalogTheme theme, ThemeLibrary library)
    {
        GalleryThemeItem? hit = library.Items.FirstOrDefault(i => i.Meta.GalleryId == theme.Id);
        if (hit != null || theme.PackageDigest == null) return hit;
        return library.Items.FirstOrDefault(i => i.Meta.GalleryId == null &&
            string.Equals(i.Meta.PackageDigest, theme.PackageDigest, StringComparison.OrdinalIgnoreCase));
    }

    /// <summary>
    /// 下载在线外观并收入本地画廊。已装过同一外观时原地更新，保留本地 id、名字、收藏和创建时间。
    /// 下载的临时文件放在画廊目录里，用完即删。
    /// </summary>
    public async Task<GalleryThemeItem> InstallAsync(GalleryCatalogTheme theme, ThemeLibrary library, CancellationToken ct = default)
    {
        GalleryThemeItem? existing = LocalItem(theme, library);
        string zip = await DownloadAsync(theme, library.ThemesRoot, ct);
        try
        {
            return await Task.Run(() => library.InstallGalleryPackage(zip, theme, existing), ct);
        }
        finally
        {
            try { File.Delete(zip); } catch (IOException) { }
        }
    }

    /// <summary>下载外观包并核对体积和 SHA-256，返回本地临时文件路径。</summary>
    public async Task<string> DownloadAsync(GalleryCatalogTheme theme, string dir, CancellationToken ct = default)
    {
        if (theme.PackageSize > AppearanceArchive.MaxBytes || theme.PackageSize < 0) throw new OnlineGalleryException("主题包过大");
        Uri url = Resolve(theme.PackagePath) ?? throw new OnlineGalleryException("画廊索引里的主题包地址无效");
        byte[] data;
        try
        {
            data = await FetchAsync(url, AppearanceArchive.MaxBytes, ct);
        }
        catch (Exception ex) when (!IsCustomSource && !ct.IsCancellationRequested &&
                                   ex is HttpRequestException or OnlineGalleryException or TaskCanceledException or IOException)
        {
            // 这条线连不上时按应用级线路顺序从其余可用源取同一个包，下面照样核对体积和哈希
            Uri[] rest = NetworkRoutes.Shared.OrderedResourceUrls(CatalogUrl.AbsoluteUri, MirrorCatalogUrl.AbsoluteUri)
                .Select(u => new Uri(u))
                .Where(u => u != _contentBase)
                .ToArray();
            if (rest.Length == 0) throw;
            data = await ReleaseMirror.FirstOfAsync(rest.Select(u => new Uri(u, theme.PackagePath).AbsoluteUri),
                url => FetchAsync(new Uri(url), AppearanceArchive.MaxBytes, ct), ct);
        }
        if (data.Length != theme.PackageSize) throw new OnlineGalleryException("下载的主题包不完整或已被改动");
        string hex = Convert.ToHexString(SHA256.HashData(data)).ToLowerInvariant();
        if (hex != theme.PackageSha256.ToLowerInvariant()) throw new OnlineGalleryException("下载的主题包不完整或已被改动");
        Directory.CreateDirectory(dir);
        string file = Path.Combine(dir, ".download-" + Guid.NewGuid().ToString("D") + ".zip");
        await File.WriteAllBytesAsync(file, data, ct);
        return file;
    }

    /// <summary>
    /// 下载卡片的预览图，每张不超过 8 MB；缺的或下载失败的为 null。
    /// 解码交给界面层（须按卡片尺寸缩小解码）。
    /// </summary>
    public async Task<OnlinePreviews> FetchPreviewsAsync(
        GalleryCatalogTheme theme, CancellationToken ct = default)
    {
        async Task<byte[]?> One(string? path)
        {
            if (path == null || Resolve(path) is not Uri u) return null;
            try
            {
                return await FetchAsync(u, PreviewLimit, ct);
            }
            catch (Exception ex) when (ex is HttpRequestException or OnlineGalleryException or TaskCanceledException)
            {
                return null;
            }
        }
        return new(await One(theme.PreviewBackground), await One(theme.PreviewWidget), await One(theme.PreviewFrameTop), await One(theme.PreviewScene));
    }

    /// <summary>相对索引地址解析，只认 http 和 https。</summary>
    private Uri? Resolve(string path) =>
        Uri.TryCreate(_contentBase, path, out Uri? u) && (u.Scheme == Uri.UriSchemeHttps || u.Scheme == Uri.UriSchemeHttp) ? u : null;

    private async Task<byte[]> FetchAsync(Uri url, long limit, CancellationToken ct)
    {
        using HttpResponseMessage res = await _http.GetAsync(url, HttpCompletionOption.ResponseHeadersRead, ct);
        if (res.StatusCode != System.Net.HttpStatusCode.OK) throw new OnlineGalleryException($"画廊服务器返回 {(int)res.StatusCode}");
        if (res.Content.Headers.ContentLength is long len && len > limit) throw new OnlineGalleryException("主题包过大");
        await using Stream s = await res.Content.ReadAsStreamAsync(ct);
        using var buffer = new MemoryStream();
        byte[] chunk = new byte[81920];
        int n;
        while ((n = await s.ReadAsync(chunk, ct)) > 0)
        {
            if (buffer.Length + n > limit) throw new OnlineGalleryException("主题包过大");
            buffer.Write(chunk, 0, n);
        }
        return buffer.ToArray();
    }
}
