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
    Task<(bool Ok, string? Error)> TriggerDeployAsync();
    Task<(bool Ok, string? Error)> TriggerSyncAsync();
}
