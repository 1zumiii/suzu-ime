namespace SuzuSettings.Models;

/// <summary>
/// 候选框外观（suzu_appearance.json）。前五项是最早的设置，其余与 Mac 的外观设置对应，
/// 尺寸单位是 96 DPI 下的像素，取值范围与服务端校验一致。Theme 为 "custom" 时用 <see cref="Colors"/>。
/// </summary>
public sealed record AppearanceSettings(
    string Layout,
    double FontSize,
    int PageSize,
    bool ShowComment,
    string Theme)
{
    public string FontFamily { get; init; } = "";
    public double LabelFontSize { get; init; } = 16;
    public bool BoldHighlight { get; init; }
    public AppearanceColors Colors { get; init; } = AppearanceColors.Light;
    public int CornerRadius { get; init; } = 6;
    public int ItemHeight { get; init; } = 24;
    public int ItemPaddingX { get; init; } = 8;
    public int ItemSpacing { get; init; } = 6;
    public int PanelPaddingX { get; init; } = 8;
    public int PanelPaddingY { get; init; } = 7;
    public bool ShowPagination { get; init; } = true;

    /// <summary>上面没有单独列出的字段（描边、阴影、AI 标志、个性装饰、另一套基础样式），键名见 <see cref="AppearanceSchema"/>。</summary>
    public AppearanceExtras Extras { get; init; } = AppearanceExtras.Empty;
}

/// <summary>
/// 外观的其余字段。只存与默认值不同的项，按内容比较相等，便于记录类型整体比较。
/// 值的类型：数是 double，开关是 bool，其余是字符串。
/// </summary>
public sealed class AppearanceExtras : IEquatable<AppearanceExtras>
{
    public static readonly AppearanceExtras Empty = new(new Dictionary<string, object>());

    private readonly IReadOnlyDictionary<string, object> _values;

    public AppearanceExtras(IReadOnlyDictionary<string, object> values)
    {
        _values = values;
    }

    /// <summary>与默认值不同的项。</summary>
    public IReadOnlyDictionary<string, object> Values => _values;

    public object Get(string key) =>
        _values.TryGetValue(key, out object? v) ? v : DefaultOf(key);

    /// <summary>换掉一项（等于默认值时去掉），返回新的一份。</summary>
    public AppearanceExtras With(string key, object value)
    {
        var next = new Dictionary<string, object>(_values);
        if (Equals(DefaultOf(key), value)) next.Remove(key);
        else next[key] = value;
        return new AppearanceExtras(next);
    }

    public double Number(string key) => Get(key) is double d ? d : 0;
    public bool Flag(string key) => Get(key) is true;
    public string Text(string key) => Get(key) as string ?? "";

    /// <summary>other_* 的默认值与对应的基础样式键相同。</summary>
    public static object DefaultOf(string key)
    {
        if (key == "other_style_saved") return false;
        string bare = key.StartsWith("other_", StringComparison.Ordinal) ? key["other_".Length..] : key;
        return AppearanceSchema.Find(bare)?.Default ?? "";
    }

    /// <summary>从完整的键值表建一份：去掉与默认值相同的项。</summary>
    public static AppearanceExtras From(IEnumerable<KeyValuePair<string, object>> values)
    {
        var sparse = new Dictionary<string, object>();
        foreach (var (k, v) in values)
        {
            if (!Equals(DefaultOf(k), v)) sparse[k] = v;
        }
        return sparse.Count == 0 ? Empty : new AppearanceExtras(sparse);
    }

    public bool Equals(AppearanceExtras? other) =>
        other != null && other._values.Count == _values.Count &&
        _values.All(kv => other._values.TryGetValue(kv.Key, out object? v) && Equals(v, kv.Value));

    public override bool Equals(object? obj) => Equals(obj as AppearanceExtras);

    public override int GetHashCode() =>
        _values.Aggregate(0, (h, kv) => h ^ HashCode.Combine(kv.Key, kv.Value));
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
    // 跟设备走的字段：设置备份与设备同步不带
    bool Device = false,
    // 快捷键可以清空（不用按键）
    bool Clearable = false,
    // 快捷键可以是单独的 Shift 或 Ctrl（中英切换）
    bool LoneModifier = false,
    // 输入工具的触发词示例
    IReadOnlyList<string>? Keys = null,
    // 下拉框各选项的取值，与 Options 一一对应；没有时取值是下标
    IReadOnlyList<string>? Values = null);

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
    string VocabFile = "",
    string Sha256 = "",
    string VocabSha256 = "",
    bool HasVocab = true);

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
