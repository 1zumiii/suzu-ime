using System.IO;
using Windows.Storage.Pickers;
using WinRT.Interop;

namespace SuzuSettings.Services;

/// <summary>基于 WinUI 选择器的实现；需要窗口句柄做初始化，句柄在主窗口创建后由组合根注入。</summary>
public sealed class WindowPickerService : IPickerService
{
    /// <summary>主窗口那一份，由 App.OnLaunched 设置。外观页的选择器从这里取，免得为视图模型再加一层接口。</summary>
    public static WindowPickerService? Shared { get; set; }

    public IntPtr WindowHandle { get; set; }

    public async Task<string?> PickModelFileAsync()
    {
        var picker = new FileOpenPicker();
        InitializeWithWindow.Initialize(picker, WindowHandle);
        picker.FileTypeFilter.Add(".gguf");
        picker.FileTypeFilter.Add("*");
        var picked = await picker.PickSingleFileAsync();
        return picked?.Path;
    }

    public async Task<string?> PickGrammarFileAsync()
    {
        var picker = new FileOpenPicker();
        InitializeWithWindow.Initialize(picker, WindowHandle);
        picker.FileTypeFilter.Add(".gram");
        picker.FileTypeFilter.Add("*");
        var picked = await picker.PickSingleFileAsync();
        return picked?.Path;
    }

    public async Task<string?> PickDictFileAsync()
    {
        var picker = new FileOpenPicker();
        InitializeWithWindow.Initialize(picker, WindowHandle);
        picker.FileTypeFilter.Add(".yaml");
        picker.FileTypeFilter.Add(".scel");
        picker.FileTypeFilter.Add(".txt");
        var picked = await picker.PickSingleFileAsync();
        return picked?.Path;
    }

    public async Task<string?> PickBackupSaveFileAsync(string suggestedName)
    {
        var picker = new FileSavePicker();
        InitializeWithWindow.Initialize(picker, WindowHandle);
        picker.SuggestedFileName = Path.GetFileNameWithoutExtension(suggestedName);
        picker.FileTypeChoices.Add("Suzu 设置备份", new List<string> { ".json" });
        var picked = await picker.PickSaveFileAsync();
        return picked?.Path;
    }

    public async Task<string?> PickBackupOpenFileAsync()
    {
        var picker = new FileOpenPicker();
        InitializeWithWindow.Initialize(picker, WindowHandle);
        picker.FileTypeFilter.Add(".json");
        var picked = await picker.PickSingleFileAsync();
        return picked?.Path;
    }

    /// <summary>造词工坊导入规则文件。</summary>
    public async Task<string?> PickFormulaOpenFileAsync()
    {
        var picker = new FileOpenPicker();
        InitializeWithWindow.Initialize(picker, WindowHandle);
        picker.FileTypeFilter.Add(".yaml");
        picker.FileTypeFilter.Add(".yml");
        picker.FileTypeFilter.Add(".txt");
        var picked = await picker.PickSingleFileAsync();
        return picked?.Path;
    }

    /// <summary>造词工坊导出规则文件。</summary>
    public async Task<string?> PickFormulaSaveFileAsync(string suggestedName)
    {
        var picker = new FileSavePicker();
        InitializeWithWindow.Initialize(picker, WindowHandle);
        picker.SuggestedFileName = Path.GetFileNameWithoutExtension(suggestedName);
        picker.FileTypeChoices.Add("YAML", new List<string> { ".yaml" });
        var picked = await picker.PickSaveFileAsync();
        return picked?.Path;
    }

    public async Task<string?> PickFolderAsync()
    {
        var picker = new FolderPicker();
        InitializeWithWindow.Initialize(picker, WindowHandle);
        picker.FileTypeFilter.Add("*");
        var folder = await picker.PickSingleFolderAsync();
        return folder?.Path;
    }

    /// <summary>外观页导入背景、挂件和边缘装饰图片。</summary>
    public async Task<string?> PickSkinImageAsync()
    {
        var picker = new FileOpenPicker();
        InitializeWithWindow.Initialize(picker, WindowHandle);
        foreach (string ext in new[] { ".png", ".gif", ".apng", ".jpg", ".jpeg", ".webp", ".bmp" })
            picker.FileTypeFilter.Add(ext);
        var picked = await picker.PickSingleFileAsync();
        return picked?.Path;
    }

    /// <summary>往场景里导入 3D 模型。</summary>
    public async Task<string?> PickModelAsync()
    {
        var picker = new FileOpenPicker();
        InitializeWithWindow.Initialize(picker, WindowHandle);
        picker.FileTypeFilter.Add(".glb");
        var picked = await picker.PickSingleFileAsync();
        return picked?.Path;
    }

    /// <summary>导入外观包（.zip）。</summary>
    public async Task<string?> PickThemeOpenFileAsync()
    {
        var picker = new FileOpenPicker();
        InitializeWithWindow.Initialize(picker, WindowHandle);
        picker.FileTypeFilter.Add(".zip");
        var picked = await picker.PickSingleFileAsync();
        return picked?.Path;
    }

    /// <summary>批量导入外观包（可多选 .zip）。</summary>
    public async Task<IReadOnlyList<string>> PickThemeOpenFilesAsync()
    {
        var picker = new FileOpenPicker();
        InitializeWithWindow.Initialize(picker, WindowHandle);
        picker.FileTypeFilter.Add(".zip");
        IReadOnlyList<Windows.Storage.StorageFile> picked = await picker.PickMultipleFilesAsync();
        return picked.Select(f => f.Path).ToList();
    }

    /// <summary>导出外观包。</summary>
    public Task<string?> PickThemeSaveFileAsync() => PickThemeSaveFileAsync("Suzu 外观");

    /// <summary>导出外观包（指定默认文件名）。</summary>
    public async Task<string?> PickThemeSaveFileAsync(string suggestedName)
    {
        var picker = new FileSavePicker();
        InitializeWithWindow.Initialize(picker, WindowHandle);
        picker.SuggestedFileName = string.IsNullOrWhiteSpace(suggestedName) ? "Suzu 外观" : suggestedName.Trim();
        picker.FileTypeChoices.Add("Suzu 外观包", new List<string> { ".zip" });
        var picked = await picker.PickSaveFileAsync();
        return picked?.Path;
    }

    /// <summary>导出像素画挂件的 SVG。</summary>
    public async Task<string?> PickSvgSaveFileAsync()
    {
        var picker = new FileSavePicker();
        InitializeWithWindow.Initialize(picker, WindowHandle);
        picker.SuggestedFileName = "挂件";
        picker.FileTypeChoices.Add("SVG", new List<string> { ".svg" });
        var picked = await picker.PickSaveFileAsync();
        return picked?.Path;
    }
}
