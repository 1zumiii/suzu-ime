using System.Text.Json;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.Tests;

/// <summary>可编程的假服务：每个字段可替换为需要的返回值，并记录调用。</summary>
internal sealed class FakeSettingsService : ISettingsService
{
    public List<string> Calls { get; } = new();

    public (ControlStatus, ServerStatusInfo?) Status { get; set; } = (ControlStatus.Ok, Info("writer"));
    public AppearanceSettings? Appearance { get; set; }
    public (bool Ok, string? Error) AppearanceSaveResult { get; set; } = (true, null);
    public AppearanceSettings? SavedAppearance { get; private set; }
    public int AppearanceSaveCount { get; private set; }
    public (List<SettingFieldMeta>, Dictionary<string, JsonElement>) Settings { get; set; } = (new(), new());
    public SaveResult SettingsSaveResult { get; set; } = new(true, null, new());
    /// <summary>设了就按每次保存的内容决定结果（模拟核心逐项校验）。</summary>
    public Func<Dictionary<string, object?>, SaveResult>? SaveResponder { get; set; }
    public Dictionary<string, object?>? SavedChanges { get; set; }
    public MigrationPreviewInfo? Preview { get; set; }
    public MigrationExecuteResult ExecuteResult { get; set; } = new(true, 0, 0, null);
    public (string Dir, bool Overwrite)? ExecutedWith { get; private set; }
    public Exception? ThrowOnPreview { get; set; }
    public (bool Ok, string? Error) AiResult { get; set; } = (true, null);
    public List<ModelCatalogItem>? Models { get; set; } = new();

    public static ServerStatusInfo Info(string role, int aiState = 3) =>
        new("inst-1", role, true, 0, aiState, "shared", "user", "models", "logs");

    public Task<(ControlStatus Status, ServerStatusInfo? Info)> GetStatusAsync() => Task.FromResult(Status);
    public Task<AppearanceSettings?> ReadAppearanceAsync() => Task.FromResult(Appearance);

    public Task<(bool Ok, string? Error)> SaveAppearanceAsync(AppearanceSettings settings)
    {
        SavedAppearance = settings;
        AppearanceSaveCount++;
        return Task.FromResult(AppearanceSaveResult);
    }

    /// <summary>读取设置的次数。</summary>
    public int LoadCount { get; private set; }

    /// <summary>设了就在读取设置时等它完成，用来模拟慢的 IPC。</summary>
    public Func<Task>? LoadBlocker { get; set; }

    public async Task<(List<SettingFieldMeta> Fields, Dictionary<string, JsonElement> Values)> LoadSettingsAsync()
    {
        LoadCount++;
        if (LoadBlocker != null) await LoadBlocker();
        return Settings;
    }

    /// <summary>设了就在保存时等它完成，用来模拟慢的 IPC。</summary>
    public Func<Task>? SaveBlocker { get; set; }
    public int SavesInFlight { get; private set; }
    public int MaxSavesInFlight { get; private set; }
    public List<Dictionary<string, object?>> SaveHistory { get; } = new();

    public async Task<SaveResult> SaveSettingsAsync(Dictionary<string, object?> changes)
    {
        SavesInFlight++;
        MaxSavesInFlight = Math.Max(MaxSavesInFlight, SavesInFlight);
        try
        {
            if (SaveBlocker != null) await SaveBlocker();
            SavedChanges = changes;
            SaveHistory.Add(changes);
            return SaveResponder?.Invoke(changes) ?? SettingsSaveResult;
        }
        finally
        {
            SavesInFlight--;
        }
    }

    public Task<(bool Ok, string? Error)> SetAiEnabledAsync(bool enabled)
    {
        Calls.Add($"ai.set_enabled:{enabled}");
        return Task.FromResult(AiResult);
    }

    public Task<(bool Ok, string? Error)> ResetAiBreakerAsync()
    {
        Calls.Add("ai.reset_breaker");
        return Task.FromResult(AiResult);
    }

    public Task<List<ModelCatalogItem>?> ListModelsAsync() => Task.FromResult(Models);
    public Task<(bool Ok, string? Error)> InstallStagedModelAsync(string modelId, string stagedPath, string? stagedVocabPath = null) => Task.FromResult((true, (string?)null));
    public Task<(bool Ok, string? Error)> ActivateModelAsync(string modelId)
    {
        Calls.Add($"models.activate:{modelId}");
        return Task.FromResult((true, (string?)null));
    }

    public Task<(bool Ok, string? Error)> RemoveModelAsync(string modelId)
    {
        Calls.Add($"models.remove:{modelId}");
        if (Models?.FirstOrDefault(m => m.Id == modelId) is { Active: true })
        {
            return Task.FromResult((false, (string?)"请先停用或切换当前模型，再删除文件。"));
        }
        if (Models != null)
        {
            Models = Models.Select(m => m.Id == modelId ? m with { Installed = false, VocabInstalled = false } : m).ToList();
        }
        return Task.FromResult((true, (string?)null));
    }

    public Task<MigrationPreviewInfo?> PreviewMigrationAsync(string sourceDir)
    {
        if (ThrowOnPreview != null) throw ThrowOnPreview;
        return Task.FromResult(Preview);
    }

    public Task<MigrationExecuteResult> ExecuteMigrationAsync(string sourceDir, bool overwriteExisting)
    {
        ExecutedWith = (sourceDir, overwriteExisting);
        return Task.FromResult(ExecuteResult);
    }

    public string? RebuildError { get; set; }
    public Task<(bool Ok, string? Error)> RebuildIndexAsync()
    {
        Calls.Add("rebuild_index");
        return Task.FromResult((RebuildError is null, RebuildError));
    }

    public Task<(bool Ok, string? Error)> TriggerDeployAsync()
    {
        Calls.Add("deploy");
        return Task.FromResult((true, (string?)null));
    }
    public Task<(bool Ok, string? Error)> TriggerSyncAsync() => Task.FromResult((true, (string?)null));

    /// <summary>设了就按请求决定 skin.import 的结果；默认按用途生成新文件名。</summary>
    public Func<SkinImportRequest, SkinImportResult>? SkinImporter { get; set; }
    public List<SkinImportRequest> SkinImports { get; } = new();
    public List<(string Role, string Path, bool Pixelated)> SkinNormalizes { get; } = new();
    public Func<string, string, bool, SkinImportResult>? SkinNormalizer { get; set; }
    public List<string> RemovedSkins { get; } = new();
    public SkinSlices? Slices { get; set; } = new(4, 5, 6, 7);
    private int _skinSerial;

    public Task<SkinImportResult> NormalizeSkinAsync(string role, string path, bool pixelated)
    {
        SkinNormalizes.Add((role, path, pixelated));
        if (SkinNormalizer != null) return Task.FromResult(SkinNormalizer(role, path, pixelated));
        string name = $"{role}-norm-{++_skinSerial}.png";
        if (Status.Item2?.UserDir is { Length: > 0 } userDir && File.Exists(path))
        {
            string dir = Path.Combine(userDir, "skins");
            Directory.CreateDirectory(dir);
            File.Copy(path, Path.Combine(dir, name), overwrite: true);
        }
        return Task.FromResult(new SkinImportResult(true, null, name, "", pixelated, 32, 16, 1, null));
    }

    public Task<SkinImportResult> ImportSkinAsync(SkinImportRequest request)
    {
        SkinImports.Add(request);
        if (SkinImporter != null) return Task.FromResult(SkinImporter(request));
        _skinSerial++;
        string source = request.Source ?? $"{request.Role}-original-{_skinSerial}.png";
        return Task.FromResult(new SkinImportResult(true, null, $"{request.Role}-{_skinSerial}.png", source,
            Pixelated: request.RestorePixels, Width: 32, Height: 16, Frames: 1,
            Slices: request.Role == "frame" ? new SkinSlices(1, 2, 3, 4) : null));
    }

    public Task<(SkinSlices? Slices, string? Error)> ReadSkinSlicesAsync(string image)
    {
        Calls.Add("skin.slices:" + image);
        return Task.FromResult((Slices, Slices == null ? "无法读取这张图片" : (string?)null));
    }

    public Task<(bool Ok, string? Error)> RemoveSkinsAsync(IReadOnlyCollection<string> names)
    {
        RemovedSkins.AddRange(names);
        return Task.FromResult((true, (string?)null));
    }
}

internal sealed class RecordingFeedback : IFeedbackService
{
    public List<(FeedbackSeverity Severity, string Title, string Message)> Items { get; } = new();
    public (FeedbackSeverity Severity, string Title, string Message) Last => Items[^1];

    public Func<Task>? Action { get; private set; }

    public void Show(FeedbackSeverity severity, string title, string message)
    {
        Items.Add((severity, title, message));
        Action = null;
    }

    public void Show(FeedbackSeverity severity, string title, string message, string actionText, Func<Task> action)
    {
        Items.Add((severity, title, message));
        Action = action;
    }
}

internal sealed class CountingBusy : IBusyService
{
    public int Active { get; private set; }
    public int MaxActive { get; private set; }
    public int Begun { get; private set; }

    public IDisposable Begin()
    {
        Active++;
        Begun++;
        MaxActive = Math.Max(MaxActive, Active);
        return new Scope(this);
    }

    private sealed class Scope : IDisposable
    {
        private CountingBusy? _owner;
        public Scope(CountingBusy owner) => _owner = owner;

        public void Dispose()
        {
            if (_owner == null) return;
            _owner.Active--;
            _owner = null;
        }
    }
}

internal sealed class FakeStatusSource : IStatusSource
{
    public ServerStatusInfo? CurrentStatus { get; set; }
    public Task RefreshStatusAsync() => Task.CompletedTask;
}

internal sealed class FakePickers : IPickerService
{
    public string? Folder { get; set; }
    public string? ModelFile { get; set; }
    public string? GrammarFile { get; set; }
    public Task<string?> PickModelFileAsync() => Task.FromResult(ModelFile);
    public Task<string?> PickGrammarFileAsync() => Task.FromResult(GrammarFile);
    public Task<string?> PickFolderAsync() => Task.FromResult(Folder);
    public string? DictFile { get; set; }
    public Task<string?> PickDictFileAsync() => Task.FromResult(DictFile);
}

internal sealed class FakeModelDownloadService : IModelDownloadService
{
    public (string ModelPath, string VocabPath) DownloadedModel { get; set; } = ("C:\\staged\\m.gguf", "C:\\staged\\m.vocab.txt");
    public GrammarStatusInfo GrammarStatus { get; set; } = new(false, 0, "C:\\user\\wanxiang-lts-zh-hans.gram");
    public int DownloadModelCalls { get; private set; }
    public int DownloadGrammarCalls { get; private set; }
    public int ImportGrammarCalls { get; private set; }
    public Func<CancellationToken, Task>? ModelDownloadBlocker { get; set; }

    public async Task<(string ModelPath, string VocabPath)> DownloadAiModelAsync(
        ModelCatalogItem item, IProgress<double>? progress, CancellationToken cancellationToken)
    {
        DownloadModelCalls++;
        if (ModelDownloadBlocker != null) await ModelDownloadBlocker(cancellationToken);
        progress?.Report(1.0);
        return DownloadedModel;
    }

    public GrammarStatusInfo GetGrammarStatus(string userDir) => GrammarStatus;

    public Task<GrammarStatusInfo> DownloadGrammarAsync(
        string userDir, IProgress<double>? progress, CancellationToken cancellationToken)
    {
        DownloadGrammarCalls++;
        progress?.Report(1.0);
        GrammarStatus = new(true, 398_000_000, Path.Combine(userDir, "wanxiang-lts-zh-hans.gram"));
        return Task.FromResult(GrammarStatus);
    }

    public Task<GrammarStatusInfo> ImportGrammarFileAsync(
        string sourcePath, string userDir, CancellationToken cancellationToken)
    {
        ImportGrammarCalls++;
        GrammarStatus = new(true, 123_456, Path.Combine(userDir, "wanxiang-lts-zh-hans.gram"));
        return Task.FromResult(GrammarStatus);
    }
}
