using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>新用户第一次打开设置：把内置的默认外观收入方寸画廊并应用（见 <see cref="DefaultTheme"/>）。</summary>
public sealed partial class GalleryViewModel
{
    /// <summary>
    /// 走画廊下载的同一流程：外观包必须对得上内置公钥签名，否则不装。zipPath、entryPath 供测试替换内置文件。
    /// </summary>
    public async Task InstallDefaultThemeIfPendingAsync(string? zipPath = null, string? entryPath = null)
    {
        if (await EnsureLibraryAsync(CancellationToken.None) is not ThemeLibrary lib || _appearance.UserDir is not string dir) return;
        await PendingLoad;
        if (!DefaultTheme.IsPending(dir)) return;
        string zip = zipPath ?? DefaultTheme.BundledZip, entry = entryPath ?? DefaultTheme.BundledEntry;
        if (!File.Exists(zip) || !File.Exists(entry)) return;
        await GuardedAsync(() => GatedAsync(async () =>
        {
            GalleryCatalogTheme theme = DefaultTheme.ReadEntry(entry);
            GalleryThemeItem? existing = OnlineGallery.LocalItem(theme, lib);
            GalleryThemeItem item = await Task.Run(() => lib.InstallGalleryPackage(zip, theme, existing));
            // 装的过程中用户已经有了外观：只收进画廊，不覆盖
            if (DefaultTheme.IsPending(dir)) await ApplyCoreAsync(lib, item);
            Rebuild();
        }));
    }
}
