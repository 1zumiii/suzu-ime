using System.IO.Compression;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>
/// 外观包：zip 里是 appearance.json（Mac 的驼峰键，suzuThemeVersion 为 1）和 skins/ 下的图片，与 Mac 的 ThemeArchive 互通。
/// 包里的文件名只按用途分配，导入时不信任包里的路径，统一换成本机的新文件名。
/// </summary>
public static class AppearanceArchive
{
    public const long MaxBytes = 64L * 1024 * 1024;

    public sealed class InvalidArchiveException : Exception
    {
        public InvalidArchiveException(string message) : base(message) { }
    }

    /// <summary>读出的外观包：外观（行为项取默认值，由调用方换成本机的）和要写进 skins 的图片。</summary>
    public sealed record Contents(AppearanceSettings Settings, IReadOnlyDictionary<string, byte[]> Images);

    /// <summary>各个图片字段在包里的文件名前缀，与 Mac 相同。</summary>
    private static IEnumerable<(string Key, string Role)> Roles()
    {
        yield return ("background_image", "01-background");
        yield return ("background_source", "01-background-original");
        yield return ("widget_image", "02-widget");
        yield return ("widget_source", "02-widget-original");
        yield return ("frame_image", "03-frame");
        yield return ("frame_source", "03-frame-original");
        foreach (var (piece, mac) in AppearanceSchema.Pieces)
        {
            yield return ("frame_piece_" + piece, "03-" + mac);
            yield return ("frame_piece_" + piece + "_source", "03-" + mac + "-original");
        }
    }

    /// <summary>导出当前外观。colors 是当前实际显示的配色。包含已关闭的装饰引用的图片和原图。</summary>
    public static void Export(AppearanceSettings s, AppearanceColors colors, string skinsDir, string outputPath)
    {
        Dictionary<string, object> flat = AppearanceFormat.ToFlat(s);
        var names = new Dictionary<string, string>();
        var files = new List<(string Entry, string Path)>();
        long total = 0;
        foreach (var (key, role) in Roles())
        {
            string name = (string)flat[key];
            if (name.Length == 0 || names.ContainsKey(name)) continue;
            if (!AppearanceSchema.IsValidFileName(name)) throw new InvalidArchiveException("外观引用的图片文件名无效");
            string path = Path.Combine(skinsDir, name);
            if (!File.Exists(path)) throw new InvalidArchiveException("找不到外观所需的图片：" + name);
            total += new FileInfo(path).Length;
            if (total > MaxBytes) throw new InvalidArchiveException("外观包或图片过大");
            string entry = role + "." + (SniffExtension(File.ReadAllBytes(path)) ?? "png");
            names[name] = entry;
            files.Add(("skins/" + entry, path));
        }

        JsonObject mac = AppearanceFormat.ToMac(s, colors, names);
        // 用随机后缀临时文件，失败时清理，避免残留 .tmp 导致后续同名导出一直失败（C7）
        string tmp = outputPath + "." + Guid.NewGuid().ToString("N")[..8] + ".tmp";
        try
        {
            using (var zip = ZipFile.Open(tmp, ZipArchiveMode.Create))
            {
                ZipArchiveEntry json = zip.CreateEntry("appearance.json");
                using (var w = new StreamWriter(json.Open(), new UTF8Encoding(false)))
                {
                    w.Write(Sorted(mac).ToJsonString(new JsonSerializerOptions
                    {
                        WriteIndented = true,
                        Encoder = System.Text.Encodings.Web.JavaScriptEncoder.UnsafeRelaxedJsonEscaping,
                    }));
                }
                foreach (var (entry, path) in files) zip.CreateEntryFromFile(path, entry);
            }
            File.Move(tmp, outputPath, overwrite: true);
        }
        catch
        {
            try { if (File.Exists(tmp)) File.Delete(tmp); } catch (IOException) { }
            throw;
        }
    }

    private static JsonObject Sorted(JsonObject o)
    {
        var sorted = new JsonObject();
        foreach (var kv in o.OrderBy(kv => kv.Key, StringComparer.Ordinal))
        {
            sorted[kv.Key] = kv.Value is JsonObject child ? Sorted(child) : kv.Value?.DeepClone();
        }
        return sorted;
    }

    /// <summary>读外观包：校验版本和必需的键，图片换成本机新文件名（用途 + 随机串）。</summary>
    public static Contents Read(string zipPath)
    {
        var info = new FileInfo(zipPath);
        if (!info.Exists || info.Length > MaxBytes) throw new InvalidArchiveException("外观包或图片过大");
        using ZipArchive zip = ZipFile.OpenRead(zipPath);
        ZipArchiveEntry? jsonEntry = zip.GetEntry("appearance.json");
        if (jsonEntry == null || jsonEntry.Length > 256 * 1024) throw new InvalidArchiveException("请选择 Suzu 导出的外观 ZIP 文件");

        JsonElement mac;
        using (Stream js = jsonEntry.Open())
        using (JsonDocument doc = JsonDocument.Parse(js))
        {
            mac = doc.RootElement.Clone();
        }
        bool valid = mac.ValueKind == JsonValueKind.Object &&
                     mac.TryGetProperty("suzuThemeVersion", out JsonElement ver) && ver.ValueKind == JsonValueKind.Number &&
                     ver.TryGetDouble(out double verNum) && verNum == 1 &&
                     mac.TryGetProperty("fontSize", out JsonElement fs) && fs.ValueKind == JsonValueKind.Number &&
                     mac.TryGetProperty("frameMode", out JsonElement fm) && fm.ValueKind == JsonValueKind.String &&
                     mac.TryGetProperty("backgroundImage", out JsonElement bi) && bi.ValueKind == JsonValueKind.String &&
                     mac.TryGetProperty("widgetImage", out JsonElement wi) && wi.ValueKind == JsonValueKind.String;
        if (!valid) throw new InvalidArchiveException("请选择 Suzu 导出的外观 ZIP 文件");

        Dictionary<string, object?> flat = AppearanceFormat.FromMac(mac);
        var images = new Dictionary<string, byte[]>();
        var localByEntry = new Dictionary<string, string>();
        string id = Guid.NewGuid().ToString("N")[..12];
        long remaining = MaxBytes;
        foreach (var (key, role) in Roles())
        {
            if (flat.GetValueOrDefault(key) is not string { Length: > 0 } name) continue;
            if (!AppearanceSchema.IsValidFileName(name)) throw new InvalidArchiveException("请选择 Suzu 导出的外观 ZIP 文件");
            if (!localByEntry.TryGetValue(name, out string? local))
            {
                ZipArchiveEntry entry = zip.GetEntry("skins/" + name) ?? throw new InvalidArchiveException("找不到外观所需的图片");
                if (entry.Length > remaining) throw new InvalidArchiveException("外观包或图片过大");
                byte[] bytes = new byte[entry.Length];
                using (Stream es = entry.Open())
                {
                    es.ReadExactly(bytes);
                }
                remaining -= bytes.Length;
                string? ext = SniffExtension(bytes);
                if (ext == null)
                {
                    // 原图可能是 Mac 支持但 Windows 不认的格式（HEIC、TIFF 等）：丢掉 *_source 键，处理后的图照常导入（C3）
                    if (key.EndsWith("_source", StringComparison.Ordinal))
                    {
                        flat[key] = "";
                        continue;
                    }
                    throw new InvalidArchiveException("无法读取外观包中的图片");
                }
                local = role + "-" + id + "." + ext;
                images[local] = bytes;
                localByEntry[name] = local;
            }
            flat[key] = local;
        }
        return new Contents(AppearanceFormat.FromFlat(flat), images);
    }

    /// <summary>把图片写进 skins 目录。写到一半失败时删掉已写的文件。</summary>
    public static void Install(Contents contents, string skinsDir)
    {
        Directory.CreateDirectory(skinsDir);
        var created = new List<string>();
        try
        {
            foreach (var (name, bytes) in contents.Images)
            {
                string path = Path.Combine(skinsDir, name);
                using (var f = new FileStream(path, FileMode.CreateNew, FileAccess.Write))
                {
                    f.Write(bytes);
                }
                created.Add(path);
            }
        }
        catch
        {
            foreach (string path in created)
            {
                try { File.Delete(path); } catch (IOException) { }
            }
            throw;
        }
    }

    /// <summary>按文件头认图片格式，认不出时返回 null。SVG 不收。</summary>
    public static string? SniffExtension(ReadOnlySpan<byte> b)
    {
        if (b.Length >= 8 && b[0] == 0x89 && b[1] == (byte)'P' && b[2] == (byte)'N' && b[3] == (byte)'G') return "png";
        if (b.Length >= 6 && b[0] == (byte)'G' && b[1] == (byte)'I' && b[2] == (byte)'F') return "gif";
        if (b.Length >= 3 && b[0] == 0xFF && b[1] == 0xD8 && b[2] == 0xFF) return "jpg";
        if (b.Length >= 12 && b[0] == (byte)'R' && b[1] == (byte)'I' && b[2] == (byte)'F' && b[3] == (byte)'F' &&
            b[8] == (byte)'W' && b[9] == (byte)'E' && b[10] == (byte)'B' && b[11] == (byte)'P') return "webp";
        if (b.Length >= 2 && b[0] == (byte)'B' && b[1] == (byte)'M') return "bmp";
        return null;
    }
}
