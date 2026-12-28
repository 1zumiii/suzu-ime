using System.IO;
using Microsoft.UI;
using Microsoft.Windows.Storage.Pickers;

namespace SuzuSettings.Services;

/// <summary>
/// 文件选择框。用 Windows App SDK 的选择器：以管理员身份运行时也能用，关闭后焦点回到窗口。
/// 每类文件带自己的标识，系统分别记住上次打开的文件夹。窗口句柄在主窗口创建后由组合根注入。
/// </summary>
public sealed class WindowPickerService : IPickerService
{
    /// <summary>主窗口那一份，由 App.OnLaunched 设置。外观页的选择器从这里取，免得为视图模型再加一层接口。</summary>
    public static WindowPickerService? Shared { get; set; }

    public IntPtr WindowHandle { get; set; }

    private WindowId Window => Win32Interop.GetWindowIdFromWindow(WindowHandle);

    public Task<string?> PickModelFileAsync() =>
        OpenAsync("选择模型", "model", ("GGUF 模型", new[] { ".gguf" }), ("所有文件", new[] { "*" }));

    public Task<string?> PickDictFileAsync() =>
        OpenAsync("导入词库", "dict", ("词库文件", new[] { ".yaml", ".scel", ".txt" }));

    public Task<string?> PickBackupSaveFileAsync(string suggestedName) =>
        SaveAsync("导出设置备份", "backup", Path.GetFileNameWithoutExtension(suggestedName), "Suzu 设置备份", ".json");

    public Task<string?> PickDiagnosticsSaveFileAsync(string suggestedName) =>
        SaveAsync("导出诊断日志", "diagnostics", suggestedName, "ZIP 压缩包", ".zip");

    public Task<string?> PickBackupOpenFileAsync() =>
        OpenAsync("导入设置备份", "backup", ("Suzu 设置备份", new[] { ".json" }));

    /// <summary>造词工坊导入规则文件。</summary>
    public Task<string?> PickFormulaOpenFileAsync() =>
        OpenAsync("导入造词规则", "formula", ("规则文件", new[] { ".yaml", ".yml", ".txt" }));

    /// <summary>造词工坊导出规则文件。</summary>
    public Task<string?> PickFormulaSaveFileAsync(string suggestedName) =>
        SaveAsync("导出造词规则", "formula", Path.GetFileNameWithoutExtension(suggestedName), "YAML", ".yaml");

    public async Task<string?> PickFolderAsync() =>
        (await new FolderPicker(Window) { Title = "选择文件夹", SettingsIdentifier = Id("folder") }.PickSingleFolderAsync())?.Path;

    /// <summary>外观页导入背景、挂件和边缘装饰图片。</summary>
    public Task<string?> PickSkinImageAsync() =>
        OpenAsync("选择图片", "image", ("图片", new[] { ".png", ".gif", ".apng", ".jpg", ".jpeg", ".webp", ".bmp" }));

    /// <summary>往场景里导入 3D 模型。</summary>
    public Task<string?> PickModelAsync() =>
        OpenAsync("导入 3D 模型", "scene-model", ("3D 模型", new[] { ".glb" }));

    /// <summary>导入外观包（.zip）。</summary>
    public Task<string?> PickThemeOpenFileAsync() =>
        OpenAsync("导入主题包", "theme", ("Suzu 主题包", new[] { ".zip" }));

    /// <summary>批量导入外观包（可多选 .zip）。</summary>
    public async Task<IReadOnlyList<string>> PickThemeOpenFilesAsync()
    {
        var picked = await Opener("导入主题包", "theme", ("Suzu 主题包", new[] { ".zip" })).PickMultipleFilesAsync();
        return picked.Select(f => f.Path).ToList();
    }

    /// <summary>导出外观包。</summary>
    public Task<string?> PickThemeSaveFileAsync() => PickThemeSaveFileAsync("Suzu 主题");

    /// <summary>导出外观包（指定默认文件名）。</summary>
    public Task<string?> PickThemeSaveFileAsync(string suggestedName) =>
        SaveAsync("导出主题包", "theme", string.IsNullOrWhiteSpace(suggestedName) ? "Suzu 主题" : suggestedName.Trim(), "Suzu 主题包", ".zip");

    /// <summary>导出预览动画：GIF 到处能看，APNG 颜色更准，MP4 是视频。</summary>
    public Task<string?> PickAnimationSaveFileAsync(string suggestedName) =>
        SaveAsync("导出预览动画", "animation", suggestedName.Trim(), ("GIF 动图", ".gif"), ("APNG 动图", ".png"), ("MP4 视频", ".mp4"));

    /// <summary>导出像素画挂件的 SVG。</summary>
    public Task<string?> PickSvgSaveFileAsync() => SaveAsync("导出挂件", "svg", "挂件", "SVG", ".svg");

    private static string Id(string kind) => "suzu." + kind;

    private FileOpenPicker Opener(string title, string kind, params (string Name, string[] Extensions)[] types)
    {
        var picker = new FileOpenPicker(Window) { Title = title, SettingsIdentifier = Id(kind) };
        foreach (var (name, extensions) in types) picker.FileTypeChoices.Add(name, extensions.ToList());
        return picker;
    }

    private async Task<string?> OpenAsync(string title, string kind, params (string Name, string[] Extensions)[] types) =>
        (await Opener(title, kind, types).PickSingleFileAsync())?.Path;

    private Task<string?> SaveAsync(string title, string kind, string name, string typeName, string extension) =>
        SaveAsync(title, kind, name, (typeName, extension));

    /// <summary>types 里第一种是默认的。</summary>
    private async Task<string?> SaveAsync(string title, string kind, string name, params (string Name, string Extension)[] types)
    {
        var picker = new FileSavePicker(Window)
        {
            Title = title, SettingsIdentifier = Id(kind), SuggestedFileName = name, DefaultFileExtension = types[0].Extension,
        };
        foreach (var (type, extension) in types) picker.FileTypeChoices.Add(type, new List<string> { extension });
        return (await picker.PickSaveFileAsync())?.Path;
    }
}
