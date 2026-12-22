using System.Text.Json;
using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>对 SuzuServer 控制通道的异步封装；视图模型只依赖该接口，便于用假实现做单元测试。</summary>
public interface ISettingsService
{
    Task<(ControlStatus Status, ServerStatusInfo? Info)> GetStatusAsync();
    Task<AppearanceSettings?> ReadAppearanceAsync();
    Task<(bool Ok, string? Error)> SaveAppearanceAsync(AppearanceSettings settings);
    Task<(List<SettingFieldMeta> Fields, Dictionary<string, JsonElement> Values)> LoadSettingsAsync();
    Task<SaveResult> SaveSettingsAsync(Dictionary<string, object?> changes);
    Task<(bool Ok, string? Error)> SetAiEnabledAsync(bool enabled);
    Task<(bool Ok, string? Error)> ResetAiBreakerAsync();
    Task<List<ModelCatalogItem>?> ListModelsAsync();
    Task<(bool Ok, string? Error)> InstallStagedModelAsync(string modelId, string stagedPath, string? stagedVocabPath = null);
    Task<(bool Ok, string? Error)> ActivateModelAsync(string modelId);
    /// <summary>删除一个已下载模型的文件。正在使用的模型由核心拒绝；Error 是给用户看的原因。</summary>
    Task<(bool Ok, string? Error)> RemoveModelAsync(string modelId);
    Task<MigrationPreviewInfo?> PreviewMigrationAsync(string sourceDir);
    Task<MigrationExecuteResult> ExecuteMigrationAsync(string sourceDir, bool overwriteExisting);
    /// <summary>让输入核心现在就换上磁盘上的改动，不等下一次按键时检查。</summary>
    Task<(bool Ok, string? Error)> RebuildIndexAsync();
    Task<(bool Ok, string? Error)> TriggerDeployAsync();
    Task<(bool Ok, string? Error)> TriggerSyncAsync();

    // ---------------------------------------------------------------- 方寸绘境的图片（skins 目录）

    /// <summary>导入或重新处理一张装饰图片（skin.import）。服务端只写图片文件，不改外观、不删旧图。</summary>
    Task<SkinImportResult> ImportSkinAsync(SkinImportRequest request);

    /// <summary>归一化外观包里已处理过的展示图片（skin.normalize）：按用途上限缩放重编码进 skins，像素画挂件顺便生成 SVG。</summary>
    Task<SkinImportResult> NormalizeSkinAsync(string role, string path, bool pixelated);

    /// <summary>自动识别边框图片的九宫格切线（skin.slices）。</summary>
    Task<(SkinSlices? Slices, string? Error)> ReadSkinSlicesAsync(string image);

    /// <summary>删除 skins 里不再引用的图片（skin.remove），不存在的文件跳过。</summary>
    Task<(bool Ok, string? Error)> RemoveSkinsAsync(IReadOnlyCollection<string> names);
}
