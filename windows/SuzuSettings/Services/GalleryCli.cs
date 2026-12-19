using System.IO.Compression;

namespace SuzuSettings.Services;

/// <summary>
/// 方寸画廊的两个无界面命令（Mac SuzuSettingsApp 的 --theme-digest 与 GallerySelfTest 的 --gallery-sync）：
/// <list type="bullet">
/// <item><c>SuzuSettings.exe --theme-digest &lt;外观包.zip&gt;</c>：打印外观包指纹（官方签名针对它）。
/// Mac 另打印第二行旧指纹，Windows 算不出（依赖 Swift 的 JSON 编码），只打一行。</item>
/// <item><c>SuzuSettings.exe --gallery-sync &lt;catalog.json 地址&gt; &lt;隔离的用户目录&gt;</c>：用设置程序同一套代码从画廊源下载、
/// 安装到隔离目录并核对结果，每个外观装两遍（第二遍走原地更新），再测原样导出保签名、改动文件后失去官方标识。不写真实用户目录。</item>
/// </list>
/// 两个命令都可加 <c>--result-file &lt;路径&gt;</c> 把输出另写一份（设置程序是窗口程序，不接管道时控制台看不到输出）。
/// </summary>
public static class GalleryCli
{
    public static int ThemeDigest(string zipPath, TextWriter output, TextWriter error)
    {
        try
        {
            AppearanceArchive.Contents c = AppearanceArchive.Read(zipPath);
            output.WriteLine(c.PackageDigest);
            return 0;
        }
        catch (Exception ex) when (ThemeLibrary.IsLibraryError(ex))
        {
            error.WriteLine("Error: " + ex.Message);
            return 1;
        }
    }

    public static async Task<int> GallerySyncAsync(string catalog, string userDir, TextWriter output, HttpClient? http = null)
    {
        if (!Uri.TryCreate(catalog, UriKind.Absolute, out Uri? url))
        {
            output.WriteLine("地址无效");
            return 2;
        }
        string tempState = Path.Combine(Path.GetTempPath(), "suzu-gallery-sync-" + Guid.NewGuid().ToString("N"));
        SemVer? version = OperatingSystem.IsWindows() ? UpdateService.InstalledVersion() : null;
        var online = new OnlineGallery(http ?? OnlineGallery.CreateClient(version), version, tempState, url);
        try
        {
            await online.LoadAsync();
        }
        catch (Exception ex) when (ex is HttpRequestException or OnlineGalleryException or TaskCanceledException or System.Text.Json.JsonException)
        {
            output.WriteLine("索引读取失败：" + ex.Message);
            return 1;
        }
        var library = new ThemeLibrary(userDir);
        int failed = 0;
        foreach (GalleryCatalogTheme theme in online.Themes)
        {
            OnlineThemeStatus before = online.StatusOf(theme, library);
            GalleryThemeItem first, again;
            try
            {
                first = await online.InstallAsync(theme, library);
                again = await online.InstallAsync(theme, library);
            }
            catch (Exception ex) when (ThemeLibrary.IsLibraryError(ex) || ex is HttpRequestException or TaskCanceledException)
            {
                output.WriteLine($"✗ {theme.Id} {ex.Message}");
                failed++;
                continue;
            }
            library.Refresh();
            GalleryThemeItem? item = library.Items.FirstOrDefault(i => i.Meta.GalleryId == theme.Id);
            bool official = item != null && library.IsVerifiedOfficial(item);
            bool animated = item != null && ThemeLibrary.IsAnimated(item);
            bool ok = item != null && again.Id == first.Id && item.Meta.Source == GalleryThemeSource.Gallery &&
                      item.Meta.Version == theme.Version && official == (theme.Signature != null) &&
                      library.Items.Count(i => i.Meta.GalleryId == theme.Id) == 1 && animated == theme.Animated;
            if (!ok) failed++;
            output.WriteLine($"{(ok ? "✓" : "✗")} {theme.Id} {theme.Name} 安装前={before} 来源={item?.Meta.Source} " +
                $"版本={item?.Meta.Version} 更新后同一项={again.Id == first.Id} 官方标识={official} 动态={animated} " +
                $"作者={(item != null ? library.DisplayAuthor(item) : "-")} 状态={online.StatusOf(theme, library)}");
        }
        output.WriteLine($"{online.Themes.Count - failed}/{online.Themes.Count} 通过");
        failed += CheckExportAndTamper(library, output);
        try { Directory.Delete(tempState, recursive: true); } catch (IOException) { }
        return failed == 0 ? 0 : 1;
    }

    /// <summary>原样导出后签名仍然有效；改动本地文件后不再算官方，也不再带签名导出。</summary>
    private static int CheckExportAndTamper(ThemeLibrary library, TextWriter output)
    {
        GalleryThemeItem? item = library.Items.FirstOrDefault(library.IsVerifiedOfficial);
        if (item == null)
        {
            output.WriteLine("✗ 导出：没有官方外观可测");
            return 1;
        }
        string zip = Path.Combine(Path.GetTempPath(), "suzu-export-" + Guid.NewGuid().ToString("N") + ".zip");
        try
        {
            library.Export(item, zip);
            AppearanceArchive.Contents back = AppearanceArchive.Read(zip);
            bool signed = ThemeVerification.VerifySignature(back.Signature, back.PackageDigest);
            output.WriteLine($"{(signed ? "✓" : "✗")} 原样导出后签名有效：{item.Meta.Name}");

            // 改动一张图片：不再算官方，导出不带签名
            string skins = Path.Combine(item.Folder, "skins");
            string victim = Directory.EnumerateFiles(skins).First();
            File.AppendAllText(victim, " ");
            var fresh = new ThemeLibrary(Path.GetDirectoryName(Path.GetDirectoryName(Path.GetDirectoryName(item.Folder)!)!)!);
            GalleryThemeItem tampered = fresh.Find(item.Id)!;
            bool lost = !fresh.IsVerifiedOfficial(tampered);
            fresh.Export(tampered, zip);
            bool unsigned;
            using (ZipArchive z = ZipFile.OpenRead(zip)) unsigned = z.GetEntry(ThemeVerification.SignatureFileName) == null;
            output.WriteLine($"{(lost && unsigned ? "✓" : "✗")} 改动文件后不再算官方，导出不带签名");
            return (signed ? 0 : 1) + (lost && unsigned ? 0 : 1);
        }
        catch (Exception ex) when (ThemeLibrary.IsLibraryError(ex))
        {
            output.WriteLine("✗ 导出：" + ex.Message);
            return 1;
        }
        finally
        {
            try { File.Delete(zip); } catch (IOException) { }
        }
    }
}
