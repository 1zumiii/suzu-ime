namespace SuzuSettings.Models;

/// <summary>
/// 候选框外观（suzu_appearance.json）。前五项是最早的设置，其余与 Mac 的外观设置对应，
/// 尺寸单位是 96 DPI 下的像素，取值范围与服务端校验一致。Theme 为 "custom" 时用 <see cref="Colors"/>。
/// </summary>
public sealed record AppearanceSettings(
    string Layout,
    int FontSize,
    int PageSize,
    bool ShowComment,
    string Theme)
{
    public string FontFamily { get; init; } = "";
    public int LabelFontSize { get; init; } = 16;
    public bool BoldHighlight { get; init; }
    public AppearanceColors Colors { get; init; } = AppearanceColors.Light;
    public int CornerRadius { get; init; } = 6;
    public int ItemHeight { get; init; } = 24;
    public int ItemPaddingX { get; init; } = 8;
    public int ItemSpacing { get; init; } = 6;
    public int PanelPaddingX { get; init; } = 8;
    public int PanelPaddingY { get; init; } = 7;
    public bool ShowPagination { get; init; } = true;
}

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
    string DefaultText = "",
    bool Available = true,
    bool Experimental = false,
    IReadOnlyList<string>? Options = null,
    IReadOnlyList<string>? OptionHelp = null,
    // 跟设备走的字段（如 GPU 加速）：设置备份与设备同步不带
    bool Device = false);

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
