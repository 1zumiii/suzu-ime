using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Views;

/// <summary>
/// 一个主题的菜单，资源库和画廊页共用。正在用的“我的主题”自动保存，只能恢复；没在用的可以拿画布上的样子更新。
/// 主题包只读，只能导出和删除。
/// </summary>
internal static class ThemeMenu
{
    /// <summary>每次打开时按当时的状态列出。save 是“另存为我的主题”。</summary>
    public static MenuFlyout Create(FrameworkElement owner, GalleryViewModel gallery, GalleryThemeItem item, Action? save = null)
    {
        var menu = new MenuFlyout();
        menu.Opening += (_, _) =>
        {
            menu.Items.Clear();
            Fill(menu, owner, gallery, item, save);
        };
        return menu;
    }

    public static void Fill(MenuFlyout menu, FrameworkElement owner, GalleryViewModel gallery, GalleryThemeItem item, Action? save)
    {
        MenuFlyoutItem Add(string text, string glyph, Func<Task> run)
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
            return entry;
        }

        bool active = gallery.IsActive(item), scratch = item.Id == ThemeLibrary.ScratchId;
        if (scratch)
        {
            if (active && save != null)
                Add("另存为我的主题…", "\uE74E", () =>
                {
                    save();
                    return Task.CompletedTask;
                });
        }
        else if (item.Meta.Source == GalleryThemeSource.Custom)
        {
            if (active)
            {
                Add("恢复到打开时的状态", "\uE7A7", () => gallery.RevertAsync(item)).IsEnabled = gallery.CanRevert(item);
            }
            else
            {
                Add("以当前样式更新主题…", "\uE74E", async () =>
                {
                    if (await AppDialog.ConfirmAsync(owner, "更新主题", $"将用画布上的样式覆盖“{item.Meta.Name}”，无法撤销。", "更新"))
                        await gallery.OverwriteAsync(item);
                });
            }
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
        if (scratch) return;
        menu.Items.Add(new MenuFlyoutSeparator());
        Add("删除…", "\uE74D", async () =>
        {
            if (await GalleryDialogs.ConfirmDeleteAsync(owner.XamlRoot, item.Meta.Name)) await gallery.DeleteAsync(item);
        });
    }
}
