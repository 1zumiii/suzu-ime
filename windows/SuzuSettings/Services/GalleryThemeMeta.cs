using System.Globalization;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;
using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>方寸画廊里一项外观的来源（与 Mac GalleryThemeSource 的取值相同）。</summary>
public enum GalleryThemeSource { Imported, Custom, Gallery }

/// <summary>画廊页的筛选栏。</summary>
public enum GalleryFilter { All, Official, Scene, Favorites, Imported, Custom }

/// <summary>
/// 一项本地外观的元数据，存在外观文件夹的 meta.json 里。键名、取值和日期格式（ISO 8601，到秒，UTC）与 Mac 的 GalleryThemeMeta 相同。
/// Mac 的 contentDigest 与 legacyOfficial 只为认出 Mac 本机的旧外观，Windows 读到时原样保留、不使用。
/// </summary>
public sealed class GalleryThemeMeta
{
    public const string FileName = "meta.json";

    public string Id { get; set; } = "";
    public string Name { get; set; } = "";
    public string Author { get; set; } = "";
    public GalleryThemeSource Source { get; set; } = GalleryThemeSource.Custom;
    public string Version { get; set; } = "1.0.0";
    public DateTimeOffset CreatedAt { get; set; } = DateTimeOffset.UtcNow;
    public DateTimeOffset UpdatedAt { get; set; } = DateTimeOffset.UtcNow;
    /// <summary>在线画廊里的外观 id；不是从在线画廊下载的为 null。</summary>
    public string? GalleryId { get; set; }
    public bool Favorite { get; set; }
    public string? ContentDigest { get; set; }
    /// <summary>官方私钥对 PackageDigest 的 Base64 签名（来自外观包或画廊索引），未验证。</summary>
    public string? Signature { get; set; }
    /// <summary>收入画廊时算出的外观包指纹（见 <see cref="ThemeVerification.PackageDigest"/>）。</summary>
    public string? PackageDigest { get; set; }
    /// <summary>收入画廊时文件夹内各文件的 SHA-256（相对路径到十六进制），与 Mac 相同。</summary>
    public Dictionary<string, string>? FileHashes { get; set; }
    public bool LegacyOfficial { get; set; }

    public GalleryThemeMeta Clone() => (GalleryThemeMeta)MemberwiseClone();

    private static readonly JsonSerializerOptions Options = new()
    {
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
        WriteIndented = true,
        DefaultIgnoreCondition = JsonIgnoreCondition.WhenWritingNull,
        Encoder = System.Text.Encodings.Web.JavaScriptEncoder.UnsafeRelaxedJsonEscaping,
        Converters = { new JsonStringEnumConverter(JsonNamingPolicy.CamelCase, allowIntegerValues: false), new IsoSecondsConverter() },
    };

    /// <summary>读 meta.json。缺 id 或 name、格式不对时返回 null（与 Mac 的解码一样：这一项不显示）。</summary>
    public static GalleryThemeMeta? Read(string dir)
    {
        try
        {
            string path = Path.Combine(dir, FileName);
            if (!File.Exists(path)) return null;
            GalleryThemeMeta? m = JsonSerializer.Deserialize<GalleryThemeMeta>(File.ReadAllBytes(path), Options);
            if (m == null || string.IsNullOrEmpty(m.Id) || m.Name == null) return null;
            m.Author ??= "";
            m.Version ??= "1.0.0";
            return m;
        }
        catch (Exception ex) when (ex is JsonException or IOException or UnauthorizedAccessException or NotSupportedException)
        {
            return null;
        }
    }

    /// <summary>写 meta.json（键按字母排序，先写临时文件再替换）。</summary>
    public void Write(string dir)
    {
        JsonElement el = JsonSerializer.SerializeToElement(this, Options);
        var sorted = new SortedDictionary<string, JsonElement>(StringComparer.Ordinal);
        foreach (JsonProperty p in el.EnumerateObject()) sorted[p.Name] = p.Value;
        byte[] bytes = JsonSerializer.SerializeToUtf8Bytes(sorted, Options);
        string path = Path.Combine(dir, FileName);
        string tmp = path + "." + Guid.NewGuid().ToString("N")[..8] + ".tmp";
        File.WriteAllBytes(tmp, bytes);
        File.Move(tmp, path, overwrite: true);
    }

    /// <summary>Swift JSONEncoder 的 .iso8601：yyyy-MM-ddTHH:mm:ssZ。读时也接受带小数秒和时区偏移的写法。</summary>
    private sealed class IsoSecondsConverter : JsonConverter<DateTimeOffset>
    {
        public override DateTimeOffset Read(ref Utf8JsonReader reader, Type typeToConvert, JsonSerializerOptions options)
        {
            string? s = reader.GetString();
            return DateTimeOffset.TryParse(s, CultureInfo.InvariantCulture, DateTimeStyles.AssumeUniversal, out DateTimeOffset v)
                ? v : DateTimeOffset.UtcNow;
        }

        public override void Write(Utf8JsonWriter writer, DateTimeOffset value, JsonSerializerOptions options) =>
            writer.WriteStringValue(value.UtcDateTime.ToString("yyyy-MM-dd'T'HH:mm:ss'Z'", CultureInfo.InvariantCulture));
    }
}

/// <summary>
/// 画廊里的一项外观。文件夹就是解开的外观包（appearance.json 与 skins/，与导入的 ZIP 逐字节相同）加上 meta.json，
/// 所以原样导出时签名仍然有效。Settings 只供卡片预览，行为项取默认值。
/// </summary>
public sealed record GalleryThemeItem(GalleryThemeMeta Meta, string Folder, AppearanceSettings Settings)
{
    public string Id => Meta.Id;

    /// <summary>外观引用的图片在文件夹里的完整路径；没有这张图时为空串。</summary>
    public string ImagePath(string name) =>
        name.Length == 0 || !AppearanceSchema.IsValidFileName(name) ? "" : Path.Combine(Folder, "skins", name);

    /// <summary>卡片预览要用的三张图（背景、挂件、顶边），装饰关闭时都为空串。卡片须自行按尺寸缩小解码（Mac 背景 1024、挂件 512 像素）。</summary>
    public (string Background, string Widget, string FrameTop) PreviewImages
    {
        get
        {
            Dictionary<string, object> f = AppearanceFormat.ToFlat(Settings);
            if (f.GetValueOrDefault("decorations_enabled") is not true) return ("", "", "");
            return (ImagePath((string)f["background_image"]), ImagePath((string)f["widget_image"]),
                ImagePath((string)f["frame_piece_top"]));
        }
    }
}
