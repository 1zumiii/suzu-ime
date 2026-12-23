using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Views;

/// <summary>资源库里一个主题的右键菜单。自己存的可以更新和改名，主题包只能导出和删除。</summary>
internal static class ThemeMenu
{
    public static MenuFlyout Create(FrameworkElement owner, GalleryViewModel gallery, GalleryThemeItem item)
    {
        var menu = new MenuFlyout();
        void Add(string text, string glyph, Func<Task> run)
        {
            var entry = new MenuFlyoutItem { Text = text, Icon = new FontIcon { Glyph = glyph } };
            entry.Click += async (_, _) =>
            {
                try
                {
                    await run();
                }
                catch (Exception ex)
                {
                    Models.ErrorLog.Write("ThemeMenu", ex);
                }
            };
            menu.Items.Add(entry);
        }

        if (item.Meta.Source == GalleryThemeSource.Custom)
        {
            Add("用当前样式更新…", "\uE74E", async () =>
            {
                if (await AppDialog.ConfirmAsync(owner, "更新主题", $"将用画布上的样式覆盖“{item.Meta.Name}”，无法撤销。", "更新"))
                    await gallery.OverwriteAsync(item);
            });
            Add("重命名…", "\uE8AC", async () =>
            {
                if (await GalleryDialogs.ShowRenameAsync(owner.XamlRoot, item.Meta.Name) is string name) await gallery.RenameAsync(item, name);
            });
        }
        Add("导出…", "\uEDE1", async () =>
        {
            if (WindowPickerService.Shared is { } pickers && await pickers.PickThemeSaveFileAsync(item.Meta.Name) is string path)
                await gallery.ExportAsync(item, path);
        });
        Add("删除…", "\uE74D", async () =>
        {
            if (await GalleryDialogs.ConfirmDeleteAsync(owner.XamlRoot, item.Meta.Name)) await gallery.DeleteAsync(item);
        });
        return menu;
    }
}
