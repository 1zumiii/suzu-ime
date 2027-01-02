using Microsoft.UI.Xaml;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Views;

/// <summary>绘境里对当前主题的操作，顶栏和主题库共用。出错时用通知说明，不抛出。</summary>
public static class ThemeActions
{
    /// <summary>把画布上的样子存进“我的主题”。</summary>
    public static async Task SaveAsync(AppearanceViewModel vm, XamlRoot root)
    {
        if (vm.SaveToGallery is not { } save) return;
        string defaultName = vm.DefaultGallerySaveName?.Invoke() ?? "我的主题";
        await RunAsync(vm, async () =>
        {
            if (await GalleryDialogs.ShowSaveAsync(root, defaultName) is { } res) await save(res.Name, res.Author);
        }, "保存失败");
    }

    public static async Task ImportAsync(AppearanceViewModel vm)
    {
        if (WindowPickerService.Shared is not { } pickers) return;
        await RunAsync(vm, async () =>
        {
            if (await pickers.PickThemeOpenFileAsync() is not string path) return;
            // 收进“主题包”再套用，主题库里才找得到它
            if (vm.Gallery is { } gallery) await gallery.ImportFromEditorAsync(path);
            else await vm.ImportThemeAsync(path);
        }, "导入失败");
    }

    public static async Task ExportAsync(AppearanceViewModel vm)
    {
        if (WindowPickerService.Shared is not { } pickers) return;
        await RunAsync(vm, async () =>
        {
            if (await pickers.PickThemeSaveFileAsync() is string path) await vm.ExportThemeAsync(path);
        }, "导出失败");
    }

    public static async Task ExportAnimationAsync(AppearanceViewModel vm)
    {
        if (WindowPickerService.Shared is not { } pickers) return;
        await RunAsync(vm, async () =>
        {
            if (await pickers.PickAnimationSaveFileAsync(vm.DefaultGallerySaveName?.Invoke() ?? "Suzu 主题") is string path) await vm.ExportAnimationAsync(path);
        }, "导出失败");
    }

    public static Task RestoreAsync(AppearanceViewModel vm) => RunAsync(vm, () => vm.RestorePreviousAsync(), "恢复失败");

    private static async Task RunAsync(AppearanceViewModel vm, Func<Task> action, string title)
    {
        try
        {
            await action();
        }
        catch (Exception ex)
        {
            System.Diagnostics.Trace.TraceError($"{title}：{ex}");
            vm.ReportError(title, ex.Message);
        }
    }
}
