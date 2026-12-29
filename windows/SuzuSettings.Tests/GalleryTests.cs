using System.IO.Compression;
using System.Net;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

/// <summary>方寸画廊：外观包指纹与官方签名、本地外观库、在线画廊、合并排序、回收 skins。</summary>
public sealed class GalleryTests : IDisposable
{
    private static string Res(string name) => Path.Combine(AppContext.BaseDirectory, "Resources", name);

    // 用 Python 按 Mac ThemeVerification 的算法独立算出的指纹（见报告“测试”一节）
    private const string SakuraDigest = "13bf466083ca40a0693911a5b253f92f343884c31cc8b2999d3e82dbdcb71223";
    private const string StarlitDigest = "fca00108081278e8d761cf11f0309489c620c55ff0f4f728e86e3ab531f8a764";

    private readonly string _dir = Path.Combine(Path.GetTempPath(), "suzu-gallery-" + Guid.NewGuid().ToString("N"));

    public void Dispose()
    {
        TestDirs.Delete(_dir);
    }

    // ---------------------------------------------------------------- 指纹与签名

    [Theory]
    [InlineData("SakuraNap.zip", SakuraDigest)]
    [InlineData("StarlitSnow.zip", StarlitDigest)]
    public void Official_packages_have_the_cross_platform_digest_and_a_valid_signature(string zip, string digest)
    {
        AppearanceArchive.Contents c = AppearanceArchive.Read(Res(zip));
        Assert.Equal(digest, c.PackageDigest);
        Assert.NotNull(c.Signature);
        Assert.True(ThemeVerification.VerifySignature(c.Signature, c.PackageDigest));
    }

    [Fact]
    public void Signature_checks_reject_other_digests_and_garbage()
    {
        string sig = AppearanceArchive.Read(Res("SakuraNap.zip")).Signature!;
        Assert.False(ThemeVerification.VerifySignature(sig, StarlitDigest));
        Assert.False(ThemeVerification.VerifySignature(sig, SakuraDigest.ToUpperInvariant()));
        Assert.False(ThemeVerification.VerifySignature("not base64!", SakuraDigest));
        Assert.False(ThemeVerification.VerifySignature("", SakuraDigest));
        Assert.False(ThemeVerification.VerifySignature(Convert.ToBase64String(new byte[64]), SakuraDigest));
        Assert.Null(AppearanceArchive.Read(Res("WinOctopet.zip")).Signature);   // Windows 专属星夜初雪没有签名
    }

    [Fact]
    public void Digest_is_the_same_for_the_zip_and_the_unpacked_folder()
    {
        AppearanceArchive.Contents c = AppearanceArchive.Read(Res("StarlitSnow.zip"));
        AppearanceArchive.WritePackage(c.PackageFiles, _dir);
        AppearanceArchive.Contents f = AppearanceArchive.ReadFolder(_dir);
        Assert.Equal(c.PackageDigest, f.PackageDigest);
        Assert.Equal(c.Images.Count, f.Images.Count);
        Assert.DoesNotContain("README.md", c.PackageFiles.Keys);   // 指纹只算 appearance.json 与引用的图片
    }

    [Fact]
    public void Unknown_frame_piece_keys_are_rejected_like_on_mac()
    {
        string zip = Path.Combine(_dir, "bad.zip");
        Directory.CreateDirectory(_dir);
        using (var z = ZipFile.Open(zip, ZipArchiveMode.Create))
        {
            using var w = new StreamWriter(z.CreateEntry("appearance.json").Open());
            w.Write("""{"suzuThemeVersion":1,"fontSize":16,"frameMode":"pieces","backgroundImage":"","widgetImage":"","framePieces":{"middle":"x.png"}}""");
        }
        Assert.Throws<AppearanceArchive.InvalidArchiveException>(() => AppearanceArchive.Read(zip));
    }

    [Fact]
    public void Author_is_sanitized()
    {
        Assert.Equal("abc", ThemeVerification.SanitizedAuthor("  a\u202Eb\u0007c \n"));
        Assert.Equal(40, ThemeVerification.SanitizedAuthor(new string('字', 60)).Length);
        Assert.Equal("", ThemeVerification.SanitizedAuthor(null));
    }

    // ---------------------------------------------------------------- 本地外观库

    // ---------------------------------------------------------------- 卡片缓存（.thumbs 与 .verify.json，同 Mac GalleryCardPrep）

    [Fact]
    public async Task Prepared_cards_are_cached_on_disk_and_reused_by_a_fresh_library()
    {
        var lib = new ThemeLibrary(_dir);
        GalleryThemeItem item = lib.Import(Res("SakuraNap.zip"), "樱下小憩");
        await lib.PrepareCardsAsync(new[] { item });
        Assert.True(lib.IsPrepared(item.Id));
        GalleryPreviewMedia media = lib.Preview(item);
        Assert.True(media.Animated);   // 打盹小猫是动图，动态标记随缩略图记下
        Assert.True(File.Exists(media.Background) && File.Exists(media.Widget));
        Assert.StartsWith(Path.Combine(item.Folder, ".thumbs"), media.Background);
        Assert.True(File.Exists(Path.Combine(item.Folder, ".thumbs", "thumbs.json")));
        // 缩略图不超过上限：背景最长边 1024，挂件 512
        using (var bg = File.OpenRead(media.Background))
        {
            var (w, h) = PngSize(bg);
            Assert.True(Math.Max(w, h) <= 1024 && w > 0 && h > 0);
        }

        // 新开的外观库只读磁盘缓存就能直接显示，不用后台任务；缓存文件不算外观内容，官方标识不受影响
        var fresh = new ThemeLibrary(_dir);
        GalleryThemeItem again = fresh.Find(item.Id)!;
        Assert.True(fresh.LoadCachedCard(again));
        Assert.True(fresh.CachedOfficial(again));
        Assert.Equal(media, fresh.Preview(again));
    }

    [Fact]
    public async Task Changing_a_source_image_invalidates_the_cached_thumbnail()
    {
        var lib = new ThemeLibrary(_dir);
        GalleryThemeItem item = lib.Import(Res("SakuraNap.zip"), "樱下小憩");
        await lib.PrepareCardsAsync(new[] { item });
        string widget = item.PreviewImages.Widget;
        File.SetLastWriteTimeUtc(widget, DateTime.UtcNow.AddMinutes(5));

        var fresh = new ThemeLibrary(_dir);
        GalleryThemeItem again = fresh.Find(item.Id)!;
        Assert.False(fresh.LoadCachedCard(again));   // 原图变了：缩略图与核对记录都作废，交给后台重做
        await fresh.PrepareCardsAsync(new[] { again });
        Assert.True(fresh.IsPrepared(again.Id));
        Assert.True(File.Exists(fresh.Preview(again).Widget));
    }

    [Fact]
    public async Task Importing_warms_up_the_new_card_in_the_background()
    {
        var lib = new ThemeLibrary(_dir);
        lib.Import(Res("SakuraNap.zip"), "樱下小憩");   // 第一次读列表不预热
        var prepared = new TaskCompletionSource();
        lib.CardsPrepared += () => prepared.TrySetResult();
        GalleryThemeItem second = lib.Import(Res("WinOctopet.zip"), "星夜初雪");
        Task done = await Task.WhenAny(prepared.Task, Task.Delay(TimeSpan.FromSeconds(20)));
        Assert.Same(prepared.Task, done);
        Assert.True(lib.IsPrepared(second.Id));
    }

    private static (int W, int H) PngSize(Stream png)
    {
        var head = new byte[24];
        png.ReadExactly(head);
        int Be(int o) => (head[o] << 24) | (head[o + 1] << 16) | (head[o + 2] << 8) | head[o + 3];
        return (Be(16), Be(20));
    }

    [Fact]
    public void Importing_an_official_package_keeps_it_verbatim_and_verified()
    {
        var lib = new ThemeLibrary(_dir);
        GalleryThemeItem item = lib.Import(Res("SakuraNap.zip"), "樱下小憩");
        Assert.Equal("樱下小憩", item.Meta.Name);
        Assert.Equal(GalleryThemeSource.Imported, item.Meta.Source);
        Assert.Equal(SakuraDigest, item.Meta.PackageDigest);
        Assert.True(lib.IsVerifiedOfficial(item));
        Assert.Equal(ThemeVerification.OfficialAuthorName, lib.DisplayAuthor(item));
        Assert.True(File.Exists(Path.Combine(item.Folder, "skins", "01-sakura-sky.png")));
        Assert.Equal(1, lib.Count(GalleryFilter.Official));
        Assert.True(ThemeLibrary.IsAnimated(item));   // 打盹小猫是动图

        // meta.json 与 Mac 同格式：驼峰键、到秒的 UTC 时间
        using JsonDocument meta = JsonDocument.Parse(File.ReadAllBytes(Path.Combine(item.Folder, "meta.json")));
        Assert.Equal("imported", meta.RootElement.GetProperty("source").GetString());
        Assert.Matches(@"^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ$", meta.RootElement.GetProperty("createdAt").GetString());
        Assert.True(meta.RootElement.TryGetProperty("fileHashes", out _));

        // 再开一次（.verify.json 缓存命中）结果相同
        var again = new ThemeLibrary(_dir);
        Assert.True(again.IsVerifiedOfficial(again.Items.Single()));
    }

    [Fact]
    public void Export_keeps_the_signature_only_while_the_files_are_untouched()
    {
        var lib = new ThemeLibrary(_dir);
        GalleryThemeItem item = lib.Import(Res("StarlitSnow.zip"));
        string zip = Path.Combine(_dir, "out.zip");
        lib.Export(item, zip);
        AppearanceArchive.Contents back = AppearanceArchive.Read(zip);
        Assert.Equal(StarlitDigest, back.PackageDigest);
        Assert.True(ThemeVerification.VerifySignature(back.Signature, back.PackageDigest));

        File.AppendAllText(Path.Combine(item.Folder, "skins", "01-night-sky.png"), "x");
        var fresh = new ThemeLibrary(_dir);
        GalleryThemeItem tampered = fresh.Items.Single();
        Assert.False(fresh.IsVerifiedOfficial(tampered));
        fresh.Export(tampered, zip);
        Assert.Null(AppearanceArchive.Read(zip).Signature);
    }

    [Fact]
    public void Unsigned_packages_cannot_borrow_the_official_author_name()
    {
        var lib = new ThemeLibrary(_dir);
        GalleryThemeItem item = lib.Import(Res("WinOctopet.zip"));
        GalleryThemeMeta meta = item.Meta.Clone();
        meta.Author = "1ZUMIII";
        meta.Write(item.Folder);
        lib.Refresh();
        GalleryThemeItem spoof = lib.Items.Single();
        Assert.False(lib.IsVerifiedOfficial(spoof));
        Assert.Equal("", lib.DisplayAuthor(spoof));
    }

    [Fact]
    public void Copied_folders_and_duplicate_order_entries_do_not_break_the_list()
    {
        var lib = new ThemeLibrary(_dir);
        GalleryThemeItem item = lib.Import(Res("WinOctopet.zip"));
        CopyDir(item.Folder, Path.Combine(lib.ThemesRoot, "zz-copy"));
        File.WriteAllText(Path.Combine(_dir, "gallery", "custom-order.json"), $"[\"{item.Id}\",\"{item.Id}\"]");
        var again = new ThemeLibrary(_dir);
        Assert.Single(again.Items);
    }

    [Fact]
    public void New_items_go_first_renames_keep_their_place_and_moves_persist()
    {
        var lib = new ThemeLibrary(_dir);
        GalleryThemeItem a = lib.Import(Res("WinOctopet.zip"), "A");
        a.Meta.CreatedAt -= TimeSpan.FromMinutes(1);   // 加入时间只记到秒
        a.Meta.Write(a.Folder);
        GalleryThemeItem b = lib.Import(Res("SakuraNap.zip"), "B");
        Assert.Equal(new[] { "B", "A" }, lib.Items.Select(i => i.Meta.Name));
        lib.Rename(a, "A2");
        Assert.Equal(new[] { "B", "A2" }, lib.Items.Select(i => i.Meta.Name));
        Assert.False(File.Exists(Path.Combine(_dir, "gallery", "custom-order.json")));   // 没拖过就不写
        lib.Move(a.Id, b.Id);
        lib.PersistOrder();
        Assert.Equal(new[] { "A2", "B" }, new ThemeLibrary(_dir).Items.Select(i => i.Meta.Name));
    }

    [Fact]
    public void Overwrite_keeps_identity_and_drops_the_signature()
    {
        var lib = new ThemeLibrary(_dir);
        GalleryThemeItem item = lib.Import(Res("SakuraNap.zip"));
        lib.ToggleFavorite(item);
        Dictionary<string, byte[]> package = AppearanceArchive.Read(Res("WinOctopet.zip")).PackageFiles.ToDictionary(kv => kv.Key, kv => kv.Value);
        GalleryThemeItem updated = lib.Overwrite(lib.Items.Single(), package);
        Assert.Equal(item.Id, updated.Id);
        Assert.True(updated.Meta.Favorite);
        Assert.Null(updated.Meta.Signature);
        Assert.False(lib.IsVerifiedOfficial(lib.Items.Single()));
        Assert.Empty(Directory.GetDirectories(lib.ThemesRoot, ".*"));   // 临时文件夹都已清理
    }

    [Fact]
    public void Delete_clears_the_active_mark_and_batch_import_reports_failures()
    {
        var lib = new ThemeLibrary(_dir);
        GalleryThemeItem item = lib.Import(Res("WinOctopet.zip"));
        lib.ActiveThemeId = item.Id;
        Assert.Equal(item.Id, new ThemeLibrary(_dir).ActiveThemeId);
        lib.Delete(item);
        Assert.Null(lib.ActiveThemeId);
        Assert.Empty(lib.Items);

        string bad = Path.Combine(_dir, "bad.zip");
        File.WriteAllText(bad, "not a zip");
        var (ok, failed, last) = lib.ImportMany(new[] { Res("SakuraNap.zip"), bad, Path.Combine(_dir, "ignored.txt") });
        Assert.Equal((1, 1), (ok, failed));
        Assert.NotNull(last);
    }

    private static void CopyDir(string from, string to)
    {
        Directory.CreateDirectory(to);
        foreach (string f in Directory.GetFiles(from)) File.Copy(f, Path.Combine(to, Path.GetFileName(f)));
        foreach (string d in Directory.GetDirectories(from)) CopyDir(d, Path.Combine(to, Path.GetFileName(d)));
    }

    // ---------------------------------------------------------------- 在线画廊

    private sealed class FakeHandler : HttpMessageHandler
    {
        public Dictionary<string, byte[]> Files { get; } = new();
        public List<string> Requests { get; } = new();

        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken ct)
        {
            string path = request.RequestUri!.AbsolutePath;
            Requests.Add(path);
            return Task.FromResult(Files.TryGetValue(path, out byte[]? data)
                ? new HttpResponseMessage(HttpStatusCode.OK) { Content = new ByteArrayContent(data) }
                : new HttpResponseMessage(HttpStatusCode.NotFound));
        }
    }

    private static readonly Uri Catalog = new("https://gallery.test/suzu/catalog.json");

    private static object ThemeJson(string id, string zipName, byte[] zip, string? digest, string? signature,
        string version = "1.0.0", string minApp = "0.0.0", bool animated = false, long? size = null, string? sha = null) => new
    {
        id, name = id, author = "1zumiii", version, minAppVersion = minApp, tags = new[] { "官方" }, description = "",
        package = new { path = "packages/" + zipName, size = size ?? zip.Length, sha256 = sha ?? Convert.ToHexString(SHA256.HashData(zip)).ToLowerInvariant() },
        packageDigest = digest, signature, previews = new { background = "previews/" + id + ".png" }, animated,
    };

    private (FakeHandler, OnlineGallery) Online(params object[] themes)
    {
        var h = new FakeHandler();
        h.Files["/suzu/catalog.json"] = JsonSerializer.SerializeToUtf8Bytes(new { schemaVersion = 1, themes });
        h.Files["/suzu/packages/SakuraNap.zip"] = File.ReadAllBytes(Res("SakuraNap.zip"));
        h.Files["/suzu/packages/WinOctopet.zip"] = File.ReadAllBytes(Res("WinOctopet.zip"));
        h.Files["/suzu/packages/StarlitSnow.zip"] = File.ReadAllBytes(Res("StarlitSnow.zip"));
        return (h, new OnlineGallery(new HttpClient(h), new SemVer(2, 0, 0), Path.Combine(_dir, "state"), Catalog));
    }

    [Fact]
    public async Task Scene_themes_show_their_picture_before_download()
    {
        var (h, online) = Online(new
        {
            id = "orrery", name = "orrery", author = "1zumiii", version = "1.0.1", minAppVersion = "0.0.0",
            package = new { path = "packages/x.zip", size = 1, sha256 = "00" }, previews = new { scene = "previews/scene.png" },
        });
        h.Files["/suzu/previews/scene.png"] = new byte[] { 1, 2, 3 };
        await online.LoadAsync();
        OnlinePreviews images = await online.FetchPreviewsAsync(online.Themes.Single());
        Assert.Equal(new byte[] { 1, 2, 3 }, images.Scene);
        Assert.True(images is { Background: null, Widget: null, FrameTop: null });
    }

    /// <summary>画廊里的天界仪轨原样：场景和模型都在包里，不依赖安装目录。</summary>
    [Fact]
    public void Official_scene_package_imports_as_official()
    {
        var lib = new ThemeLibrary(_dir);
        GalleryThemeItem item = lib.Import(Res("CelestialOrrery.zip"));
        Assert.True(lib.IsVerifiedOfficial(item));
        Assert.Equal("celestial_orrery", item.Settings.Extras.Text("scene_theme"));
        Assert.True(File.Exists(Path.Combine(item.Folder, "scenes", "celestial_orrery.json")));
    }

    [Fact]
    public async Task Official_source_falls_back_to_the_mirror_and_still_checks_the_package()
    {
        byte[] zip = File.ReadAllBytes(Res("SakuraNap.zip"));
        var h = new FakeHandler();
        h.Files["/gallery/catalog.json"] = JsonSerializer.SerializeToUtf8Bytes(new
        {
            schemaVersion = 1, themes = new[] { ThemeJson("sakura", "SakuraNap.zip", zip, SakuraDigest, null) },
        });
        h.Files["/gallery/packages/SakuraNap.zip"] = zip;
        var online = new OnlineGallery(new HttpClient(h), null, Path.Combine(_dir, "mirror-state"));
        Assert.False(online.IsCustomSource);

        await online.LoadAsync();
        GalleryCatalogTheme theme = online.Themes.Single();
        string file = await online.DownloadAsync(theme, Path.Combine(_dir, "dl"));
        Assert.Equal(zip, File.ReadAllBytes(file));
        // 官方源与镜像同时请求，官方源 404，用镜像的索引，外观包也从镜像取
        Assert.Contains("/1zumiii/suzu-gallery/main/catalog.json", h.Requests);
        Assert.Contains("/gallery/catalog.json", h.Requests);
        Assert.Equal("/gallery/packages/SakuraNap.zip", h.Requests.Last());

        // 镜像上的包被改过时照样拒绝
        h.Files["/gallery/packages/SakuraNap.zip"] = zip.Concat(new byte[] { 0 }).ToArray();
        await Assert.ThrowsAsync<OnlineGalleryException>(() => online.DownloadAsync(theme, Path.Combine(_dir, "dl")));
    }

    private sealed class BlockedGitHub : HttpMessageHandler
    {
        public FakeHandler Mirror { get; } = new();
        public bool Hang { get; init; }

        protected override async Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken ct)
        {
            if (request.RequestUri!.Host != "raw.githubusercontent.com")
                return await new HttpMessageInvoker(Mirror).SendAsync(request, ct);
            if (Hang) await Task.Delay(Timeout.Infinite, ct);
            // 拦截页：状态 200，内容不是画廊索引
            return new HttpResponseMessage(HttpStatusCode.OK) { Content = new StringContent("<html>blocked</html>") };
        }
    }

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public async Task Official_source_that_hangs_or_returns_a_block_page_falls_back_to_the_mirror(bool hang)
    {
        byte[] zip = File.ReadAllBytes(Res("SakuraNap.zip"));
        var h = new BlockedGitHub { Hang = hang };
        h.Mirror.Files["/gallery/catalog.json"] = JsonSerializer.SerializeToUtf8Bytes(new
        {
            schemaVersion = 1, themes = new[] { ThemeJson("sakura", "SakuraNap.zip", zip, SakuraDigest, null) },
        });
        var online = new OnlineGallery(new HttpClient(h), null, Path.Combine(_dir, "blocked-state-" + hang));
        var watch = System.Diagnostics.Stopwatch.StartNew();
        await online.LoadAsync();
        Assert.Single(online.Themes);
        Assert.True(watch.Elapsed < TimeSpan.FromSeconds(5));
    }

    [Fact]
    public async Task Official_source_wins_when_it_answers()
    {
        var h = new FakeHandler();
        h.Files["/1zumiii/suzu-gallery/main/catalog.json"] = JsonSerializer.SerializeToUtf8Bytes(new
        {
            schemaVersion = 1, themes = new[] { ThemeJson("new", "New.zip", new byte[] { 1 }, null, null) },
        });
        h.Files["/gallery/catalog.json"] = JsonSerializer.SerializeToUtf8Bytes(new { schemaVersion = 1, themes = Array.Empty<object>() });
        var online = new OnlineGallery(new HttpClient(h), null, Path.Combine(_dir, "official-state"));
        await online.LoadAsync();
        Assert.Equal("new", online.Themes.Single().Id);
    }

    [Fact]
    public async Task A_custom_source_does_not_fall_back_to_the_mirror()
    {
        var h = new FakeHandler();
        h.Files["/gallery/catalog.json"] = JsonSerializer.SerializeToUtf8Bytes(new { schemaVersion = 1, themes = Array.Empty<object>() });
        var online = new OnlineGallery(new HttpClient(h), null, Path.Combine(_dir, "custom-state"));
        online.SetSource(Catalog);
        await Assert.ThrowsAsync<OnlineGalleryException>(() => online.LoadAsync());
        Assert.DoesNotContain("/gallery/catalog.json", h.Requests);
    }

    [Fact]
    public async Task Installing_an_online_theme_twice_updates_it_in_place()
    {
        byte[] zip = File.ReadAllBytes(Res("SakuraNap.zip"));
        string sig = AppearanceArchive.Read(Res("SakuraNap.zip")).Signature!;
        var (_, online) = Online(ThemeJson("sakura", "SakuraNap.zip", zip, SakuraDigest, sig, animated: true));
        await online.LoadAsync();
        GalleryCatalogTheme theme = online.Themes.Single();
        Assert.True(theme.ClaimsOfficial);
        var lib = new ThemeLibrary(_dir);
        Assert.IsType<OnlineThemeStatus.NotInstalled>(online.StatusOf(theme, lib));

        GalleryThemeItem first = await online.InstallAsync(theme, lib);
        lib.ToggleFavorite(first);
        GalleryThemeItem again = await online.InstallAsync(theme, lib);
        Assert.Equal(first.Id, again.Id);
        Assert.True(again.Meta.Favorite);
        Assert.Equal(GalleryThemeSource.Gallery, again.Meta.Source);
        Assert.True(lib.IsVerifiedOfficial(lib.Items.Single()));
        Assert.True(ThemeLibrary.IsAnimated(lib.Items.Single()));
        Assert.IsType<OnlineThemeStatus.Installed>(online.StatusOf(theme, lib));
        Assert.Empty(Directory.GetFiles(lib.ThemesRoot, ".download-*"));
    }

    [Fact]
    public async Task Status_reports_updates_and_required_app_versions()
    {
        byte[] zip = File.ReadAllBytes(Res("WinOctopet.zip"));
        var (h, online) = Online(ThemeJson("octo", "WinOctopet.zip", zip, null, null));
        await online.LoadAsync();
        var lib = new ThemeLibrary(_dir);
        await online.InstallAsync(online.Themes.Single(), lib);

        h.Files["/suzu/catalog.json"] = JsonSerializer.SerializeToUtf8Bytes(new
        {
            schemaVersion = 1,
            themes = new[] { ThemeJson("octo", "WinOctopet.zip", zip, null, null, version: "1.2.0"),
                             ThemeJson("future", "WinOctopet.zip", zip, null, null, minApp: "9.0.0") },
        });
        await online.LoadAsync();
        var update = Assert.IsType<OnlineThemeStatus.UpdateAvailable>(online.StatusOf(online.Themes[0], lib));
        Assert.Equal("1.0.0", update.From);
        Assert.Equal("9.0.0", Assert.IsType<OnlineThemeStatus.NeedsAppUpdate>(online.StatusOf(online.Themes[1], lib)).MinVersion);
        Assert.False(lib.IsVerifiedOfficial(lib.Items.Single()));   // 没签名的照常安装，不算官方
    }

    [Fact]
    public async Task Bad_downloads_and_forged_signatures_are_rejected_without_leftovers()
    {
        byte[] sakura = File.ReadAllBytes(Res("SakuraNap.zip"));
        byte[] octo = File.ReadAllBytes(Res("WinOctopet.zip"));
        string sig = AppearanceArchive.Read(Res("SakuraNap.zip")).Signature!;
        var (_, online) = Online(
            ThemeJson("wrong-hash", "SakuraNap.zip", sakura, null, null, sha: new string('0', 64)),
            ThemeJson("wrong-size", "SakuraNap.zip", sakura, null, null, size: 10),
            // 把樱下小憩的签名安到星夜初雪（Windows 包）上：包的实际指纹对不上，拒绝
            ThemeJson("forged", "WinOctopet.zip", octo, SakuraDigest, sig));
        await online.LoadAsync();
        var lib = new ThemeLibrary(_dir);
        foreach (GalleryCatalogTheme t in online.Themes)
        {
            var ex = await Assert.ThrowsAsync<OnlineGalleryException>(() => online.InstallAsync(t, lib));
            Assert.Contains(t.Id == "forged" ? "签名" : "不完整", ex.Message);
        }
        Assert.Empty(lib.Items);
        Assert.Empty(Directory.GetFileSystemEntries(lib.ThemesRoot));
    }

    [Fact]
    public async Task A_manual_import_is_recognized_by_package_digest_and_converted_in_place()
    {
        byte[] zip = File.ReadAllBytes(Res("StarlitSnow.zip"));
        AppearanceArchive.Contents c = AppearanceArchive.Read(Res("StarlitSnow.zip"));
        var (_, online) = Online(ThemeJson("starlit", "StarlitSnow.zip", zip, c.PackageDigest, c.Signature));
        await online.LoadAsync();
        var lib = new ThemeLibrary(_dir);
        GalleryThemeItem manual = lib.Import(Res("StarlitSnow.zip"), "我的星夜");
        Assert.IsType<OnlineThemeStatus.Installed>(online.StatusOf(online.Themes.Single(), lib));
        GalleryThemeItem installed = await online.InstallAsync(online.Themes.Single(), lib);
        Assert.Equal(manual.Id, installed.Id);
        Assert.Equal("我的星夜", installed.Meta.Name);
        Assert.Equal("starlit", installed.Meta.GalleryId);
        Assert.Single(lib.Items);
    }

    [Fact]
    public void Catalog_parsing_skips_broken_entries_and_rejects_other_schema_versions()
    {
        var themes = OnlineGallery.ParseCatalog(Encoding.UTF8.GetBytes(
            """{"schemaVersion":1,"themes":[{"id":"x"},{"id":"ok","name":"好","author":"a\u202Eb","version":"1.0.0","package":{"path":"p.zip","size":1,"sha256":"00"},"appearance":{"fontSize":18}}]}"""));
        GalleryCatalogTheme t = Assert.Single(themes);
        Assert.Equal("ab", t.Author);
        Assert.Equal(18, t.Appearance!.FontSize);
        Assert.Throws<OnlineGalleryException>(() => OnlineGallery.ParseCatalog(Encoding.UTF8.GetBytes("""{"schemaVersion":2,"themes":[]}""")));
    }

    [Fact]
    public void Custom_sources_are_remembered_and_reset()
    {
        string state = Path.Combine(_dir, "state");
        var g = new OnlineGallery(new HttpClient(new FakeHandler()), null, state);
        Assert.False(g.IsCustomSource);
        g.SetSource(new Uri("http://127.0.0.1:8765/catalog.json"));
        Assert.True(new OnlineGallery(new HttpClient(new FakeHandler()), null, state).IsCustomSource);
        g.SetSource(null);
        Assert.False(new OnlineGallery(new HttpClient(new FakeHandler()), null, state).IsCustomSource);
        Assert.Throws<OnlineGalleryException>(() => g.SetSource(new Uri("file:///c:/catalog.json")));
    }

    [Fact]
    public async Task Gallery_sync_self_test_passes_against_a_fake_source()
    {
        byte[] sakura = File.ReadAllBytes(Res("SakuraNap.zip"));
        byte[] octo = File.ReadAllBytes(Res("WinOctopet.zip"));
        string sig = AppearanceArchive.Read(Res("SakuraNap.zip")).Signature!;
        var (h, _) = Online(ThemeJson("sakura", "SakuraNap.zip", sakura, SakuraDigest, sig, animated: true),
            ThemeJson("octo", "WinOctopet.zip", octo, null, null, animated: true));   // 小章鱼挂件是 APNG
        var output = new StringWriter();
        int code = await GalleryCli.GallerySyncAsync(Catalog.AbsoluteUri, Path.Combine(_dir, "user"), output, new HttpClient(h));
        Assert.True(code == 0, output.ToString());
        Assert.Contains("2/2 通过", output.ToString());

        var digestOut = new StringWriter();
        Assert.Equal(0, GalleryCli.ThemeDigest(Res("StarlitSnow.zip"), digestOut, TextWriter.Null));
        Assert.Equal(StarlitDigest, digestOut.ToString().Trim());
    }

    // ---------------------------------------------------------------- 合并排序

    private static GalleryThemeItem Local(string id, string? galleryId = null) =>
        new(new GalleryThemeMeta { Id = id, Name = id, GalleryId = galleryId }, "", AppearanceFormat.FromFlat(new Dictionary<string, object?>()));

    private static GalleryCatalogTheme Remote(string id) =>
        new(id, id, "", "1.0.0", "0.0.0", Array.Empty<string>(), "", "p.zip", 1, "00", null, null, null, null, null, null, null, false, null);

    [Fact]
    public void Merge_keeps_positions_stable_across_download_and_delete()
    {
        var slots = GalleryOrdering.Merge(Array.Empty<string>(), new[] { Local("a") }, new[] { Remote("r1"), Remote("r2") })
            .Select(e => e.Key).ToList();
        Assert.Equal(new[] { "L:a", "G:r1", "G:r2" }, slots);

        // r1 下载后仍在第二位；新导入的 b 排最前
        var after = GalleryOrdering.Merge(slots, new[] { Local("b"), Local("a"), Local("x", "r1") }, new[] { Remote("r1"), Remote("r2") });
        Assert.Equal(new[] { "L:b", "L:a", "G:r1", "G:r2" }, after.Select(e => e.Key));
        Assert.True(after[2].IsLocal);

        // 删掉后变回在线外观，仍在原位；同一在线外观的手动副本改用本地键
        var keys = GalleryOrdering.Keys(new[] { Local("x", "r1"), Local("y", "r1") });
        Assert.Equal(new[] { "G:r1", "L:y" }, keys);
        var deleted = GalleryOrdering.Merge(after.Select(e => e.Key).ToList(), new[] { Local("b"), Local("a") }, new[] { Remote("r1"), Remote("r2") });
        Assert.Equal(new[] { "L:b", "L:a", "G:r1", "G:r2" }, deleted.Select(e => e.Key));
        Assert.False(deleted[2].IsLocal);
    }

    [Fact]
    public void Merge_puts_new_online_themes_in_by_date()
    {
        static DateTimeOffset Day(int d) => new(2026, 12, d, 0, 0, 0, TimeSpan.Zero);
        static GalleryThemeItem At(string id, int day)
        {
            GalleryThemeItem item = Local(id);
            item.Meta.CreatedAt = Day(day);
            return item;
        }
        GalleryThemeItem[] locals = { At("b", 28), At("a", 20) };
        GalleryCatalogTheme[] remote = { Remote("old") with { PublishedAt = Day(19) }, Remote("undated"), Remote("mid") with { PublishedAt = Day(26) }, Remote("new") with { PublishedAt = Day(29) } };
        List<string> first = GalleryOrdering.Merge(Array.Empty<string>(), locals, remote).Select(e => e.Key).ToList();
        Assert.Equal(new[] { "G:new", "L:b", "G:mid", "L:a", "G:old", "G:undated" }, first);

        // 先只显示了本地的，目录后到，结果一样；之后不再动
        List<string> local = GalleryOrdering.Merge(Array.Empty<string>(), locals, Array.Empty<GalleryCatalogTheme>()).Select(e => e.Key).ToList();
        Assert.Equal(first, GalleryOrdering.Merge(local, locals, remote).Select(e => e.Key));
        Assert.Equal(first, GalleryOrdering.Merge(first, locals, remote).Select(e => e.Key));
    }

    // ---------------------------------------------------------------- 动图与回收

    [Fact]
    public void Frame_sniffing_tells_animations_from_still_images()
    {
        using ZipArchive z = ZipFile.OpenRead(Res("SakuraNap.zip"));
        byte[] Entry(string n)
        {
            using var ms = new MemoryStream();
            z.GetEntry(n)!.Open().CopyTo(ms);
            return ms.ToArray();
        }
        Assert.True(ThemeMotion.IsMultiFrame(Entry("skins/02-napping-cat-original.gif")));
        Assert.False(ThemeMotion.IsMultiFrame(Entry("skins/01-sakura-sky.png")));
        Assert.False(ThemeMotion.IsMultiFrame("RIFF\0\0\0\0WEBPVP8 "u8));
    }

    [Fact]
    public void Pruning_only_touches_unreferenced_role_named_files()
    {
        var keep = new HashSet<string> { "widget-abc.png", "01-background-original-1.png" };
        Assert.True(AppearanceViewModel.IsPrunable("background-old.png", keep));
        Assert.True(AppearanceViewModel.IsPrunable("02-widget-original-9.gif", keep));
        Assert.False(AppearanceViewModel.IsPrunable("widget-abc.png", keep));
        Assert.False(AppearanceViewModel.IsPrunable("widget-abc.svg", keep));   // 像素挂件的 SVG 跟着 PNG
        Assert.True(AppearanceViewModel.IsPrunable("widget-old.svg", keep));
        Assert.False(AppearanceViewModel.IsPrunable("my-photo.png", keep));      // 不是 Suzu 命名的不动
        Assert.False(AppearanceViewModel.IsPrunable("01-background-original-1.png", keep));
    }
}

/// <summary>画廊视图模型：应用经外观页流程、保存当前外观、应用后回收旧图片。</summary>
public sealed class GalleryViewModelTests : IDisposable
{
    private readonly string _dir = Path.Combine(Path.GetTempPath(), "suzu-gvm-" + Guid.NewGuid().ToString("N"));
    private readonly FakeSettingsService _service = new();
    private readonly RecordingFeedback _feedback = new();

    public void Dispose()
    {
        TestDirs.Delete(_dir);
    }

    private sealed class NoNetwork : HttpMessageHandler
    {
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken ct) =>
            throw new HttpRequestException("offline");
    }

    [Fact]
    public async Task Apply_goes_through_normalize_marks_active_and_prunes_old_images()
    {
        string user = Path.Combine(_dir, "user");
        _service.Status = (ControlStatus.Ok, FakeSettingsService.Info("writer") with { UserDir = user });
        using (JsonDocument doc = JsonDocument.Parse("""{"decorations_enabled":true,"background_image":"background-stale.png"}"""))
        {
            _service.Appearance = AppearanceFormat.Parse(doc.RootElement);
        }
        Directory.CreateDirectory(Path.Combine(user, "skins"));
        File.WriteAllText(Path.Combine(user, "skins", "background-stale.png"), "x");
        File.WriteAllText(Path.Combine(user, "skins", "background-orphan.png"), "x");

        var appearance = new AppearanceViewModel(_service, _feedback, new CountingBusy()) { SaveDelay = TimeSpan.Zero };
        var online = new OnlineGallery(new HttpClient(new NoNetwork()), null, Path.Combine(_dir, "state"));
        var vm = new GalleryViewModel(appearance, online, _feedback, new CountingBusy()) { AutosaveDelay = Timeout.InfiniteTimeSpan };
        await vm.ActivateAsync(CancellationToken.None);
        Assert.NotNull(vm.Library);
        Assert.Equal("无法连接画廊服务器", vm.OnlineError);

        await vm.ImportAsync(new[] { Path.Combine(AppContext.BaseDirectory, "Resources", "SakuraNap.zip") }, applySingle: false);
        GalleryThemeItem item = Assert.Single(vm.Library!.Items);
        Assert.Equal(1, vm.Counts[GalleryFilter.All]);

        await vm.ApplyAsync(item);
        Assert.Contains(_service.SkinNormalizes, n => n.Role == "background");
        Assert.True(vm.IsActive(item));
        Assert.True(appearance.CanRestorePrevious);
        // 上一次外观引用的图片保留，谁都不引用的回收
        Assert.Contains("background-orphan.png", _service.RemovedSkins);
        Assert.DoesNotContain("background-stale.png", _service.RemovedSkins);

        await vm.SaveCurrentAsync("我的樱花", "Orion");
        GalleryThemeItem saved = vm.Library.Items.First();
        Assert.Equal(GalleryThemeSource.Custom, saved.Meta.Source);
        Assert.Equal("Orion", saved.Meta.Author);
        Assert.True(vm.IsActive(saved));
        Assert.False(vm.IsOfficial(saved));
        Assert.Equal(2, vm.Entries.Count);
    }

    [Fact]
    public async Task Studio_library_loads_offline_and_an_edited_theme_can_be_applied_again()
    {
        string user = Path.Combine(_dir, "user");
        _service.Status = (ControlStatus.Ok, FakeSettingsService.Info("writer") with { UserDir = user });
        using (JsonDocument doc = JsonDocument.Parse("{}")) _service.Appearance = AppearanceFormat.Parse(doc.RootElement);
        var appearance = new AppearanceViewModel(_service, _feedback, new CountingBusy()) { SaveDelay = TimeSpan.Zero };
        var online = new OnlineGallery(new HttpClient(new NoNetwork()), null, Path.Combine(_dir, "state"));
        var vm = new GalleryViewModel(appearance, online, _feedback, new CountingBusy()) { AutosaveDelay = Timeout.InfiniteTimeSpan };

        await vm.LoadLocalAsync();
        Assert.NotNull(vm.Library);
        Assert.Equal("", vm.OnlineError);   // 没碰网络

        await vm.ImportAsync(new[] { Path.Combine(AppContext.BaseDirectory, "Resources", "SakuraNap.zip") }, applySingle: false);
        GalleryThemeItem item = Assert.Single(vm.Library!.Items);
        await vm.ApplyAsync(item);
        await vm.LoadLocalAsync();
        Assert.True(vm.IsActive(item));

        double original = appearance.BorderWidth;
        appearance.BorderWidth = original + 2;
        await vm.LoadLocalAsync();
        Assert.False(vm.IsActive(item));

        await vm.ApplyAsync(item);
        Assert.True(vm.IsActive(item));
        Assert.Equal(original, appearance.BorderWidth);
    }

    /// <summary>主题是整套换：上一个主题的挂件和场景都不留。连着换几个，仍能回到自己最后调的样子。</summary>
    [Fact]
    public async Task Applying_a_theme_replaces_everything_and_keeps_the_way_back()
    {
        string user = Path.Combine(_dir, "user");
        _service.Status = (ControlStatus.Ok, FakeSettingsService.Info("writer") with { UserDir = user });
        using (JsonDocument doc = JsonDocument.Parse("""{"border_width":3}""")) _service.Appearance = AppearanceFormat.Parse(doc.RootElement);
        var appearance = new AppearanceViewModel(_service, _feedback, new CountingBusy()) { SaveDelay = TimeSpan.Zero };
        var vm = new GalleryViewModel(appearance, new OnlineGallery(new HttpClient(new NoNetwork()), null, Path.Combine(_dir, "state")), _feedback, new CountingBusy()) { AutosaveDelay = Timeout.InfiniteTimeSpan };
        await vm.LoadLocalAsync();

        appearance.NewScene();
        await appearance.PendingSave;
        await vm.SaveCurrentAsync("带场景");
        GalleryThemeItem mine = Assert.Single(vm.Library!.Items);
        Assert.Equal(GalleryThemeSource.Custom, mine.Meta.Source);
        await vm.ImportFromEditorAsync(Path.Combine(AppContext.BaseDirectory, "Resources", "SakuraNap.zip"));
        GalleryThemeItem pack = vm.Library.Items.Single(i => i.Id != mine.Id);
        Assert.True(vm.IsActive(pack) && !vm.IsActive(mine));
        Assert.True(appearance.SceneInactive);
        string widget = Assert.IsType<string>(AppearanceFormat.ToFlat(appearance.ToSettings())["widget_image"]);
        Assert.NotEmpty(widget);

        await vm.ApplyAsync(mine);
        Assert.True(vm.IsActive(mine) && !vm.IsActive(pack) && appearance.SceneActive);
        Assert.Equal("", AppearanceFormat.ToFlat(appearance.ToSettings())["widget_image"]);

        appearance.CornerRadius = 11;
        await appearance.PendingSave;
        await vm.ApplyAsync(pack);
        await vm.ApplyAsync(mine);
        await vm.ApplyAsync(pack);
        await appearance.RestorePreviousAsync();
        Assert.Equal((11, true), (appearance.CornerRadius, appearance.SceneActive));
    }

    // ---------------------------------------------------------------- 即改即存

    private (AppearanceViewModel, GalleryViewModel) Autosaving(string json)
    {
        string user = Path.Combine(_dir, "user");
        _service.Status = (ControlStatus.Ok, FakeSettingsService.Info("writer") with { UserDir = user });
        using (JsonDocument doc = JsonDocument.Parse(json)) _service.Appearance = AppearanceFormat.Parse(doc.RootElement);
        Directory.CreateDirectory(user);
        File.WriteAllText(Path.Combine(user, "suzu_appearance.json"), json);   // 不是新用户
        return Reopen();
    }

    /// <summary>重新打开设置程序：外观还是上次存下的。</summary>
    private (AppearanceViewModel, GalleryViewModel) Reopen()
    {
        if (_service.SavedAppearance is { } saved) _service.Appearance = saved;
        var appearance = new AppearanceViewModel(_service, _feedback, new CountingBusy()) { SaveDelay = TimeSpan.Zero };
        var vm = new GalleryViewModel(appearance, new OnlineGallery(new HttpClient(new NoNetwork()), null, Path.Combine(_dir, "state")), _feedback, new CountingBusy()) { AutosaveDelay = Timeout.InfiniteTimeSpan };
        return (appearance, vm);
    }

    private static int Radius(GalleryThemeItem item) => (int)item.Settings.CornerRadius;

    /// <summary>主题包只读：改动进临时画布，撤销回原样又算在用它；另存后临时画布清掉。</summary>
    [Fact]
    public async Task Editing_a_package_goes_to_the_scratch_canvas()
    {
        var (appearance, vm) = Autosaving("""{"border_width":3}""");
        await vm.LoadLocalAsync();
        ThemeLibrary lib = vm.Library!;
        Assert.Equal((ThemeLibrary.ScratchId, "临时画布"), (vm.ActiveId, lib.Scratch!.Meta.Name));   // 没存过的样子
        await vm.ImportFromEditorAsync(Res("SakuraNap.zip"));
        GalleryThemeItem pack = Assert.Single(lib.Items);
        string digest = AppearanceArchive.ReadFolder(pack.Folder).PackageDigest!;
        Assert.True(vm.IsActive(pack));

        appearance.CornerRadius = 13;
        await vm.FlushAsync();
        Assert.Equal((ThemeLibrary.ScratchId, 13), (vm.ActiveId, Radius(lib.Scratch!)));
        Assert.Equal(digest, AppearanceArchive.ReadFolder(pack.Folder).PackageDigest);
        Assert.False(vm.HasUnsavedCard);

        await appearance.UndoCommand.ExecuteAsync(null);
        await vm.FlushAsync();
        Assert.True(vm.IsActive(pack));
        appearance.RedoCommand.Execute(null);
        await vm.FlushAsync();

        // 切走再切回来还在
        await vm.ApplyAsync(pack);
        await vm.ApplyAsync(lib.Scratch!);
        Assert.Equal((ThemeLibrary.ScratchId, 13), (vm.ActiveId, (int)appearance.CornerRadius));
        await vm.SaveCurrentAsync("成品");
        Assert.Null(lib.Scratch);
        GalleryThemeItem mine = lib.Items.Single(i => i.Meta.Name == "成品");
        Assert.True(vm.IsActive(mine));

        // 使用习惯不算改主题
        appearance.ShowComment = !appearance.ShowComment;
        await appearance.PendingSave;
        Assert.False(vm.HasUnsavedCard);
    }

    /// <summary>“我的主题”自动保存，能恢复到打开时，也能撤销恢复；重开后接着存同一张，外观在别处换过就不往里写。</summary>
    [Fact]
    public async Task Own_themes_save_themselves_and_can_go_back()
    {
        var (appearance, vm) = Autosaving("""{"corner_radius":4}""");
        await vm.LoadLocalAsync();
        appearance.NewScene();
        await vm.SaveCurrentAsync("我的", "Orion");
        ThemeLibrary lib = vm.Library!;
        GalleryThemeItem mine = Assert.Single(lib.Items);
        Assert.False(vm.CanRevert(mine));

        appearance.CornerRadius = 9;
        appearance.AddPart(ScenePartKind.Ring);
        await vm.FlushAsync();
        mine = lib.Items.Single();
        Assert.Equal((9, "Orion", "我的"), (Radius(mine), mine.Meta.Author, mine.Meta.Name));
        Assert.Contains("\"rings\"", File.ReadAllText(Directory.GetFiles(Path.Combine(mine.Folder, "scenes"), "*.json").Single()));
        Assert.True(vm.CanRevert(mine));

        await vm.RevertAsync(mine);
        Assert.Equal((4, 4), ((int)appearance.CornerRadius, Radius(lib.Items.Single())));
        Assert.True(vm.IsActive(mine) && !vm.CanRevert(mine));
        await appearance.UndoCommand.ExecuteAsync(null);
        await vm.FlushAsync();
        Assert.Equal((9, 9, mine.Id), ((int)appearance.CornerRadius, Radius(lib.Items.Single()), vm.ActiveId));
        Assert.Contains("\"rings\"", appearance.SceneDraft.Text);

        (appearance, vm) = Reopen();
        await vm.LoadLocalAsync();
        Assert.Equal(mine.Id, vm.ActiveId);
        File.Delete(Path.Combine(_dir, "user", "gallery", "canvas.json"));   // 没有记录时按内容认
        (appearance, vm) = Reopen();
        await vm.LoadLocalAsync();
        Assert.Equal(mine.Id, vm.ActiveId);
        appearance.CornerRadius = 7;
        await vm.FlushAsync();
        Assert.Equal(7, Radius(vm.Library!.Items.Single()));

        (appearance, vm) = Reopen();
        _service.Appearance = _service.Appearance! with { CornerRadius = 1 };
        await vm.LoadLocalAsync();
        Assert.Equal((ThemeLibrary.ScratchId, 7, 1), (vm.ActiveId, Radius(vm.Library!.Items.Single()), Radius(vm.Library.Scratch!)));
        Assert.DoesNotContain(_feedback.Items, m => m.Severity == FeedbackSeverity.Error);
    }

    /// <summary>撤销套用回到当时的主题；删掉正在用的卡片，画布转到临时画布。</summary>
    [Fact]
    public async Task Undoing_a_theme_returns_to_the_card_it_came_from()
    {
        var (appearance, vm) = Autosaving("""{"corner_radius":4}""");
        await vm.LoadLocalAsync();
        await vm.SaveCurrentAsync("我的");
        GalleryThemeItem mine = Assert.Single(vm.Library!.Items);
        appearance.CornerRadius = 8;
        await appearance.PendingSave;
        await vm.ImportFromEditorAsync(Res("SakuraNap.zip"));   // 换之前先存完
        Assert.Equal(8, Radius(vm.Library.Find(mine.Id)!));
        await appearance.UndoCommand.ExecuteAsync(null);
        Assert.Equal((mine.Id, 8), (vm.ActiveId, (int)appearance.CornerRadius));

        await vm.DeleteAsync(vm.Library.Find(mine.Id)!);
        await vm.FlushAsync();
        Assert.Equal((ThemeLibrary.ScratchId, 8), (vm.ActiveId, Radius(vm.Library.Scratch!)));
    }

    // ---------------------------------------------------------------- 新用户的默认外观

    private static string Res(string name) => Path.Combine(AppContext.BaseDirectory, "Resources", name);

    private GalleryViewModel DefaultThemeVm(string user)
    {
        _service.Status = (ControlStatus.Ok, FakeSettingsService.Info("writer") with { UserDir = user });
        using (JsonDocument doc = JsonDocument.Parse("{}"))
        {
            _service.Appearance = AppearanceFormat.Parse(doc.RootElement);
        }
        var appearance = new AppearanceViewModel(_service, _feedback, new CountingBusy()) { SaveDelay = TimeSpan.Zero };
        var online = new OnlineGallery(new HttpClient(new NoNetwork()), null, Path.Combine(_dir, "state"));
        return new GalleryViewModel(appearance, online, _feedback, new CountingBusy()) { AutosaveDelay = Timeout.InfiniteTimeSpan };
    }

    [Fact]
    public void Bundled_default_theme_is_the_signed_emanation_with_its_scene()
    {
        GalleryCatalogTheme theme = DefaultTheme.ReadEntry(Res("emanation.json"));
        Assert.Equal("emanation", theme.Id);
        Assert.Equal("流溢", theme.Name);
        Assert.True(theme.ClaimsOfficial);
        AppearanceArchive.Contents c = AppearanceArchive.Read(Res("emanation.zip"));
        Assert.Equal(theme.PackageDigest, c.PackageDigest);
        Assert.True(ThemeVerification.VerifySignature(theme.Signature, c.PackageDigest));
        Assert.Contains("scenes/emanation.json", c.PackageFiles.Keys);
    }

    [Fact]
    public async Task New_user_gets_the_default_theme_installed_and_applied()
    {
        string user = Path.Combine(_dir, "new-user");
        Directory.CreateDirectory(user);
        GalleryViewModel vm = DefaultThemeVm(user);
        await vm.InstallDefaultThemeIfPendingAsync(Res("emanation.zip"), Res("emanation.json"));
        GalleryThemeItem item = Assert.Single(vm.Library!.Items);
        Assert.Equal("emanation", item.Meta.GalleryId);
        Assert.Equal(GalleryThemeSource.Gallery, item.Meta.Source);
        Assert.NotNull(item.Meta.Signature);
        Assert.True(vm.IsActive(item));
        Assert.True(File.Exists(Path.Combine(item.Folder, "scenes", "emanation.json")));
    }

    [Fact]
    public async Task Marked_user_still_gets_the_default_theme_after_the_core_wrote_installation_yaml()
    {
        string user = Path.Combine(_dir, "marked-user");
        Directory.CreateDirectory(user);
        File.WriteAllText(Path.Combine(user, DefaultTheme.PendingMarker), "");
        File.WriteAllText(Path.Combine(user, "installation.yaml"), "");
        GalleryViewModel vm = DefaultThemeVm(user);
        await vm.InstallDefaultThemeIfPendingAsync(Res("emanation.zip"), Res("emanation.json"));
        Assert.Single(vm.Library!.Items);
    }

    [Fact]
    public async Task Existing_users_keep_their_appearance()
    {
        // 用过 Suzu（有 installation.yaml）、没改过外观：不装
        string old = Path.Combine(_dir, "old-user");
        Directory.CreateDirectory(old);
        File.WriteAllText(Path.Combine(old, "installation.yaml"), "");
        GalleryViewModel vm = DefaultThemeVm(old);
        await vm.InstallDefaultThemeIfPendingAsync(Res("emanation.zip"), Res("emanation.json"));
        Assert.Empty(vm.Library!.Items);

        // 已有外观设置：不装，并清掉标记
        string styled = Path.Combine(_dir, "styled-user");
        Directory.CreateDirectory(styled);
        File.WriteAllText(Path.Combine(styled, DefaultTheme.PendingMarker), "");
        File.WriteAllText(Path.Combine(styled, "suzu_appearance.json"), "{}");
        Assert.False(DefaultTheme.IsPending(styled));
        Assert.False(File.Exists(Path.Combine(styled, DefaultTheme.PendingMarker)));
    }
}

/// <summary>导入后外观库会在后台预热卡片（缩略图），测试结束时可能还在收尾：删临时目录时稍等重试。</summary>
internal static class TestDirs
{
    public static void Delete(string dir)
    {
        for (int i = 0; ; i++)
        {
            try
            {
                if (Directory.Exists(dir)) Directory.Delete(dir, true);
                return;
            }
            catch (Exception ex) when (i < 50 && ex is IOException or UnauthorizedAccessException)
            {
                Thread.Sleep(100);
            }
        }
    }
}
