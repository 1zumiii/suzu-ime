using Microsoft.UI.Xaml.Controls;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Views;

/// <summary>一个图层的右键菜单，图层列表和画布共用。没有能做的事时为空。</summary>
public static class LayerMenu
{
    public static MenuFlyout? Create(AppearanceViewModel vm, CanvasTarget target)
    {
        if (!vm.CanChangeTheme || vm.Structure.FirstOrDefault(i => i.Target == target) is not { } item) return null;
        var menu = new MenuFlyout();
        void Add(string text, string glyph, Action run, string keys = "", bool enabled = true)
        {
            var entry = new MenuFlyoutItem { Text = text, Icon = new FontIcon { Glyph = glyph }, KeyboardAcceleratorTextOverride = keys, IsEnabled = enabled };
            entry.Click += (_, _) => run();
            menu.Items.Add(entry);
        }
        if (item.CanHide) Add(item.Shown ? "隐藏" : "显示", item.Shown ? "\uED1A" : "\uE7B3", item.Toggle);
        if (target.Element == CanvasElement.ScenePart)
        {
            if (item.CanDrag)
            {
                void Move(string text, string glyph, LayerMove to) =>
                    Add(text, glyph, () => vm.MoveLayer(target.Part, to), enabled: vm.CanMoveLayer(target.Part, to));
                menu.Items.Add(new MenuFlyoutSeparator());
                Move("置于顶层", "\uE898", LayerMove.Front);
                Move("上移一层", "\uE70E", LayerMove.Forward);
                Move("下移一层", "\uE70D", LayerMove.Backward);
                Move("置于底层", "\uE896", LayerMove.Back);
                menu.Items.Add(new MenuFlyoutSeparator());
            }
            Add("复制", "\uE8C8", vm.DuplicatePart, "Ctrl+D");
            menu.Items.Add(new MenuFlyoutSeparator());
            Add("删除", "\uE74D", vm.DeletePart, "Delete");
        }
        return menu.Items.Count > 0 ? menu : null;
    }
}
