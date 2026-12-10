namespace SuzuSettings.Models;

public sealed record AppearanceSettings(
    string Layout,
    int FontSize,
    int PageSize,
    bool ShowComment,
    string Theme);

public sealed record SettingFieldMeta(
    string Group,
    string Path,
    string Type,
    double Min,
    double Max,
    double Step,
    string Label,
    string Help,
    bool Safe,
    double Default = 0,
    string DefaultText = "");

public sealed record ModelCatalogItem(
    string Id,
    string Title,
    string File,
    long SizeBytes,
    bool Installed,
    bool Active,
    string Repo = "",
    string Revision = "",
    long VocabSizeBytes = 0,
    bool VocabInstalled = false,
    string VocabFile = "");

public sealed record GrammarStatusInfo(
    bool Installed,
    long SizeBytes,
    string FilePath);

public sealed record MigrationPreviewInfo(
    int TotalFiles,
    int ConflictFiles,
    int LiveUserdbDirs,
    bool NeedsSyncExport,
    long TotalBytes);

public sealed record MigrationExecuteResult(
    bool Ok,
    int CopiedFiles,
    int SkippedFiles,
    string? ErrorMessage);

public sealed record SaveResult(
    bool Ok,
    string? ErrorMessage,
    Dictionary<string, string> FieldErrors);
