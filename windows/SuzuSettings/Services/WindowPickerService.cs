using System.IO;
using Windows.Storage.Pickers;
using WinRT.Interop;

namespace SuzuSettings.Services;

/// <summary>基于 WinUI 选择器的实现；需要窗口句柄做初始化，句柄在主窗口创建后由组合根注入。</summary>
public sealed class WindowPickerService : IPickerService
{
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
}
