using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Views;

/// <summary>一个场景能做的事：恢复默认、另存为、重命名、删除。属性栏的“···”和资源库卡片的右键菜单共用。</summary>
public static class SceneMenu
{
    /// <summary>
    /// 建好第 index 个场景的菜单项，没有能做的事时为空。除了删除都作用在当前场景上，所以先换到这一个。
    /// </summary>
    public static IReadOnlyList<MenuFlyoutItem> Items(FrameworkElement owner, AppearanceViewModel vm, int index)
    {
        var items = new List<MenuFlyoutItem>();
        if (vm.SceneAt(index) is not { } scene || !vm.CanChangeTheme) return items;

        void Add(string text, string glyph, Func<Task> run)
        {
            var item = new MenuFlyoutItem { Text = text, Icon = new FontIcon { Glyph = glyph } };
            item.Click += async (_, _) =>
            {
                try
                {
                    await run();
                }
                catch (Exception ex)
                {
                    vm.ReportError("场景没有改动", ex.Message);
                }
            };
            items.Add(item);
        }

        if (scene.DraftId != null) Add("恢复默认", "\uE7A7", () =>
        {
            vm.SceneIndex = index;
            vm.RestoreScene();
            return Task.CompletedTask;
        });
        if (scene.Target.Length > 0) Add("另存为…", "\uE792", async () =>
        {
            vm.SceneIndex = index;
            if (await AskNameAsync(owner, "另存为", vm.SuggestedSceneName, "保存") is { } name) vm.SaveSceneAs(name);
        });
        if (!scene.CanDelete) return items;
        if (vm.CanRename(scene)) Add("重命名…", "\uE8AC", async () =>
        {
            vm.SceneIndex = index;
            if (await AskNameAsync(owner, "重命名场景", vm.SceneName, "确定") is { } name) vm.SceneName = name;
        });
        Add("删除…", "\uE74D", async () =>
        {
            if (await AppDialog.ConfirmAsync(owner, "删除场景", $"将删除“{scene.Name}”，无法撤销。已存进画廊的外观不受影响。", "删除", danger: true))
                await vm.DeleteSceneAsync(scene.Id);
        });
        return items;
    }

    private static async Task<string?> AskNameAsync(FrameworkElement owner, string title, string name, string confirm)
    {
        var box = new TextBox { Header = "名称", Text = name, MaxLength = 40, MinWidth = 300 };
        ContentDialog dialog = AppDialog.CreateForm(owner, title, box, confirm);
        box.TextChanged += (_, _) => dialog.IsPrimaryButtonEnabled = !string.IsNullOrWhiteSpace(box.Text);
        dialog.Opened += (_, _) => { box.SelectAll(); box.Focus(FocusState.Programmatic); };
        return await AppDialog.ShowAsync(dialog) == ContentDialogResult.Primary && box.Text.Trim() is { Length: > 0 } text ? text : null;
    }
}
