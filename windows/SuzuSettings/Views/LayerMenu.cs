using Microsoft.UI.Xaml.Controls;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Views;

/// <summary>一个图层的右键菜单，图层列表和画布共用。没有能做的事时为空。</summary>
public static class LayerMenu
{
    public static MenuFlyout? Create(AppearanceViewModel vm, CanvasTarget target)
    {
        if (!vm.CanChangeTheme || vm.Structure.FirstOrDefault(i => i.Target == target) is not { } item) return null;
        var menu = new MenuFlyout();
        void Add(string text, string glyph, Action run, string keys = "")
        {
            var entry = new MenuFlyoutItem { Text = text, Icon = new FontIcon { Glyph = glyph }, KeyboardAcceleratorTextOverride = keys };
            entry.Click += (_, _) => run();
            menu.Items.Add(entry);
        }
        if (item.CanHide) Add(item.Shown ? "隐藏" : "显示", item.Shown ? "\uED1A" : "\uE7B3", item.Toggle);
        if (target.Element == CanvasElement.ScenePart)
        {
            Add("复制", "\uE8C8", vm.DuplicatePart, "Ctrl+D");
            menu.Items.Add(new MenuFlyoutSeparator());
            Add("删除", "\uE74D", vm.DeletePart, "Delete");
        }
        return menu.Items.Count > 0 ? menu : null;
    }
}
