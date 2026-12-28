using System.IO.Compression;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>
/// 外观包：zip 里是 appearance.json（Mac 的驼峰键，suzuThemeVersion 为 1）和 skins/ 下的图片，与 Mac 的 ThemeArchive 互通。
/// 用的是自制场景时另有 scenes/ 下的场景和模型；不认识它们的版本会忽略，按普通样式显示。
/// 包里的文件名只按用途分配，导入时不信任包里的路径，统一换成本机的新文件名。
/// </summary>
public static class AppearanceArchive
{
    public const long MaxBytes = 64L * 1024 * 1024;

    public sealed class InvalidArchiveException : Exception
    {
        public InvalidArchiveException(string message) : base(message) { }
    }

    /// <summary>
    /// 读出的外观包：外观（行为项取默认值，由调用方换成本机的）和要写进 skins 的图片。
    /// 作者只用于展示（已去掉控制字符）；签名取自包内 signature.txt，未验证，须用 <see cref="ThemeVerification"/> 核对。
    /// PackageFiles 是包里 appearance.json 与它引用的 skins/ 图片的原样字节，画廊存档与原样导出用，PackageDigest 是它们的指纹。
    /// </summary>
    public sealed record Contents(AppearanceSettings Settings, IReadOnlyDictionary<string, byte[]> Images)
    {
        /// <summary>包里带的自制场景；用内置场景或没有场景时为 null。</summary>
        public PackagedScene? Scene { get; init; }
        public string Author { get; init; } = "";
        public string? Signature { get; init; }
        public string? PackageDigest { get; init; }
        public IReadOnlyDictionary<string, byte[]> PackageFiles { get; init; } = new Dictionary<string, byte[]>();
    }

    /// <summary>按包内路径读一个文件；没有这个文件返回 null，超过 maxBytes 时抛出“过大”。</summary>
    private delegate byte[]? EntryReader(string path, long maxBytes);

    /// <summary>各个图片字段在包里的文件名前缀，与 Mac 相同。</summary>
    private static IEnumerable<(string Key, string Role)> Roles()
    {
        yield return ("background_image", "01-background");
        yield return ("background_source", "01-background-original");
        yield return ("widget_image", "02-widget");
        yield return ("widget_source", "02-widget-original");
        yield return ("frame_image", "03-frame");
        yield return ("frame_source", "03-frame-original");
        foreach (string key in AppearanceSchema.FillImages) yield return (key, "04-" + key.Replace("_fill_image", "").Replace('_', '-'));
        foreach (var (piece, mac) in AppearanceSchema.Pieces)
        {
            yield return ("frame_piece_" + piece, "03-" + mac);
            yield return ("frame_piece_" + piece + "_source", "03-" + mac + "-original");
        }
    }

    /// <summary>
    /// 导出当前外观。colors 是当前实际显示的配色。包含已关闭的装饰引用的图片和原图。
    /// author 只在从方寸画廊导出时传入，让作者名随包流转（接收方只用于展示）。
    /// </summary>
    public static void Export(AppearanceSettings s, AppearanceColors colors, string skinsDir, string outputPath, string author = "", PackagedScene? scene = null) =>
        WriteZip(BuildPackage(s, colors, skinsDir, author, scene), null, outputPath);

    /// <summary>把外观打成外观包的文件表（appearance.json 与 skins/ 图片，路径到内容）。</summary>
    public static Dictionary<string, byte[]> BuildPackage(AppearanceSettings s, AppearanceColors colors, string skinsDir, string author = "", PackagedScene? scene = null)
    {
        Dictionary<string, object> flat = AppearanceFormat.ToFlat(s);
        var names = new Dictionary<string, string>();
        var files = new Dictionary<string, byte[]>(StringComparer.Ordinal);
        long total = 0;
        foreach (var (key, role) in Roles())
        {
            string name = (string)flat[key];
            if (name.Length == 0 || names.ContainsKey(name)) continue;
            if (!AppearanceSchema.IsValidFileName(name)) throw new InvalidArchiveException("外观引用的图片文件名无效");
            string path = Path.Combine(skinsDir, name);
            if (!File.Exists(path)) throw new InvalidArchiveException("找不到外观所需的图片：" + name);
            total += new FileInfo(path).Length;
            if (total > MaxBytes) throw new InvalidArchiveException("主题包或图片过大");
            byte[] bytes = File.ReadAllBytes(path);
            string entry = role + "." + (SniffExtension(bytes) ?? "png");
            names[name] = entry;
            files["skins/" + entry] = bytes;
        }

        if (scene != null)
        {
            files[$"scenes/{scene.Id}.json"] = new UTF8Encoding(false).GetBytes(scene.Text);
            foreach (var (name, bytes) in scene.Models)
            {
                total += bytes.Length;
                files["scenes/" + name] = bytes;
            }
            if (total > MaxBytes) throw new InvalidArchiveException("主题包、图片或模型过大");
        }

        JsonObject mac = AppearanceFormat.ToMac(s, colors, names);
        if (scene != null)
        {
            mac["sceneTheme"] = scene.Id;   // 草稿打包后换了编号
            if (SceneDocument.Parse(scene.Id, scene.Text)?.MinAppVersion is { Length: > 0 } needs) mac["minAppVersion"] = needs;
        }
        string cleanAuthor = ThemeVerification.SanitizedAuthor(author);
        if (cleanAuthor.Length > 0) mac["author"] = cleanAuthor;
        files["appearance.json"] = new UTF8Encoding(false).GetBytes(Sorted(mac).ToJsonString(new JsonSerializerOptions
        {
            WriteIndented = true,
            Encoder = System.Text.Encodings.Web.JavaScriptEncoder.UnsafeRelaxedJsonEscaping,
        }));
        return files;
    }

    /// <summary>
    /// 把外观包文件表写成 ZIP。signature 非空时另写 signature.txt（不计入指纹）。
    /// 用随机后缀临时文件，失败时清理，避免残留 .tmp 导致后续同名导出一直失败（C7）。
    /// </summary>
    public static void WriteZip(IReadOnlyDictionary<string, byte[]> files, string? signature, string outputPath)
    {
        string tmp = outputPath + "." + Guid.NewGuid().ToString("N")[..8] + ".tmp";
        try
        {
            using (var zip = ZipFile.Open(tmp, ZipArchiveMode.Create))
            {
                // appearance.json 放最前，其余按路径排序，同样的内容每次打出的包顺序相同
                foreach (string entry in files.Keys.OrderBy(k => k == "appearance.json" ? "" : k, StringComparer.Ordinal))
                {
                    using Stream es = zip.CreateEntry(entry).Open();
                    es.Write(files[entry]);
                }
                if (!string.IsNullOrWhiteSpace(signature))
                {
                    using Stream ss = zip.CreateEntry(ThemeVerification.SignatureFileName).Open();
                    ss.Write(Encoding.UTF8.GetBytes(signature.Trim()));
                }
            }
            if (new FileInfo(tmp).Length > MaxBytes) throw new InvalidArchiveException("主题包或图片过大");
            File.Move(tmp, outputPath, overwrite: true);
        }
        catch
        {
            try { if (File.Exists(tmp)) File.Delete(tmp); } catch (IOException) { }
            throw;
        }
    }

    /// <summary>把外观包原样文件写进文件夹（画廊存档）：appearance.json 与 skins/ 图片。</summary>
    public static void WritePackage(IReadOnlyDictionary<string, byte[]> files, string dir)
    {
        Directory.CreateDirectory(Path.Combine(dir, "skins"));
        if (files.Keys.Any(k => k.StartsWith("scenes/", StringComparison.Ordinal))) Directory.CreateDirectory(Path.Combine(dir, "scenes"));
        foreach (var (entry, bytes) in files)
        {
            if (!IsPackagePath(entry)) throw new InvalidArchiveException("外观引用的图片文件名无效");
            File.WriteAllBytes(Path.Combine(dir, entry.Replace('/', Path.DirectorySeparatorChar)), bytes);
        }
    }

    /// <summary>包内允许的路径：appearance.json、skins/ 下的图片、scenes/ 下的场景和模型，文件名都要合法。</summary>
    private static bool IsPackagePath(string entry) =>
        entry == "appearance.json" ||
        (entry.StartsWith("skins/", StringComparison.Ordinal) && entry.Length > 6 &&
         AppearanceSchema.IsValidFileName(entry[6..])) ||
        (entry.StartsWith("scenes/", StringComparison.Ordinal) && AppearanceSchema.IsValidFileName(entry[7..]) &&
         (entry.EndsWith(".json", StringComparison.Ordinal) || entry.EndsWith(".glb", StringComparison.Ordinal)));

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
        if (!info.Exists || info.Length > MaxBytes) throw new InvalidArchiveException("主题包或图片过大");
        using ZipArchive zip = ZipFile.OpenRead(zipPath);
        return Read((path, max) =>
        {
            ZipArchiveEntry? entry = zip.GetEntry(path);
            if (entry == null) return null;
            if (entry.Length > max) throw new InvalidArchiveException("主题包或图片过大");
            byte[] bytes = new byte[entry.Length];
            using Stream es = entry.Open();
            es.ReadExactly(bytes);
            return bytes;
        });
    }

    /// <summary>读解开放在文件夹里的外观包（方寸画廊的存档：appearance.json 与 skins/）。规则与读 ZIP 相同。</summary>
    public static Contents ReadFolder(string dir)
    {
        return Read((path, max) =>
        {
            if (!IsPackagePath(path) && path != ThemeVerification.SignatureFileName) return null;
            string full = Path.Combine(dir, path.Replace('/', Path.DirectorySeparatorChar));
            var fi = new FileInfo(full);
            if (!fi.Exists) return null;
            if (fi.Length > max) throw new InvalidArchiveException("主题包或图片过大");
            return File.ReadAllBytes(full);
        });
    }

    private static Contents Read(EntryReader read)
    {
        byte[] raw = read("appearance.json", 256 * 1024) ?? throw new InvalidArchiveException("请选择 Suzu 导出的外观 ZIP 文件");

        JsonElement mac;
        using (JsonDocument doc = JsonDocument.Parse(raw))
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

        // 指纹要覆盖包里引用的全部图片（与 Mac ThemeArchive.read 相同），含 Windows 认不出、导入时会丢掉的原图
        var packageFiles = new Dictionary<string, byte[]>(StringComparer.Ordinal) { ["appearance.json"] = raw };
        long remaining = MaxBytes - raw.Length;
        foreach (string name in ReferencedNames(mac))
        {
            if (!AppearanceSchema.IsValidFileName(name)) throw new InvalidArchiveException("请选择 Suzu 导出的外观 ZIP 文件");
            string path = "skins/" + name;
            if (packageFiles.ContainsKey(path)) continue;
            byte[] bytes = read(path, remaining) ?? throw new InvalidArchiveException("找不到外观所需的图片");
            remaining -= bytes.Length;
            packageFiles[path] = bytes;
        }

        Dictionary<string, object?> flat = AppearanceFormat.FromMac(mac);
        PackagedScene? scene = ReadScene(read, flat.GetValueOrDefault("scene_theme") as string ?? "", packageFiles, remaining);
        var images = new Dictionary<string, byte[]>();
        var localByEntry = new Dictionary<string, string>();
        string id = Guid.NewGuid().ToString("N")[..12];
        foreach (var (key, role) in Roles())
        {
            if (flat.GetValueOrDefault(key) is not string { Length: > 0 } name) continue;
            if (!AppearanceSchema.IsValidFileName(name)) throw new InvalidArchiveException("请选择 Suzu 导出的外观 ZIP 文件");
            if (!localByEntry.TryGetValue(name, out string? local))
            {
                byte[] bytes = packageFiles.GetValueOrDefault("skins/" + name) ?? throw new InvalidArchiveException("找不到外观所需的图片");
                string? ext = SniffExtension(bytes);
                if (ext == null)
                {
                    // 原图可能是 Mac 支持但 Windows 不认的格式（HEIC、TIFF 等）：丢掉 *_source 键，处理后的图照常导入（C3）
                    if (key.EndsWith("_source", StringComparison.Ordinal))
                    {
                        flat[key] = "";
                        continue;
                    }
                    throw new InvalidArchiveException("无法读取主题包中的图片");
                }
                local = role + "-" + id + "." + ext;
                images[local] = bytes;
                localByEntry[name] = local;
            }
            flat[key] = local;
        }

        string author = mac.TryGetProperty("author", out JsonElement a) && a.ValueKind == JsonValueKind.String
            ? ThemeVerification.SanitizedAuthor(a.GetString()) : "";
        string? signature = null;
        try
        {
            byte[]? sig = read(ThemeVerification.SignatureFileName, 4096);
            if (sig != null) signature = Encoding.UTF8.GetString(sig).Trim();
        }
        catch (InvalidArchiveException)
        {
            // 签名文件过大：当作没有签名
        }
        return new Contents(AppearanceFormat.FromFlat(flat), images)
        {
            Scene = scene,
            Author = author,
            Signature = string.IsNullOrEmpty(signature) ? null : signature,
            PackageDigest = ThemeVerification.PackageDigest(packageFiles),
            PackageFiles = packageFiles,
        };
    }

    /// <summary>读包里的场景和它的模型，原样字节记进 packageFiles（计入指纹）。包里没有时返回 null。</summary>
    private static PackagedScene? ReadScene(EntryReader read, string id, Dictionary<string, byte[]> packageFiles, long remaining)
    {
        if (id.Length == 0 || !AppearanceSchema.IsValidFileName(id)) return null;
        string path = $"scenes/{id}.json";
        if (read(path, Math.Min(remaining, ScenePackage.MaxSceneBytes)) is not { } raw) return null;
        packageFiles[path] = raw;
        remaining -= raw.Length;
        string text = Encoding.UTF8.GetString(raw).TrimStart('\uFEFF');
        SceneDocument scene = SceneDocument.Parse(id, text) ?? throw new InvalidArchiveException("主题包里的场景有误");
        var models = new Dictionary<string, byte[]>(StringComparer.OrdinalIgnoreCase);
        foreach (string name in scene.ModelFiles())
        {
            if (!AppearanceSchema.IsValidFileName(name) || !name.EndsWith(".glb", StringComparison.Ordinal))
                throw new InvalidArchiveException("主题包里的场景有误");
            // 安装目录自带的模型不在包里，装的时候再确认本机有
            if (read("scenes/" + name, Math.Min(remaining, SceneModels.MaxBytes)) is not { } bytes) continue;
            remaining -= bytes.Length;
            packageFiles["scenes/" + name] = bytes;
            models[name] = bytes;
        }
        return new(id, text, models);
    }

    /// <summary>
    /// appearance.json 引用的全部图片文件名（与 Mac ThemeArchive.remap 的清单相同）。
    /// 分块边框里出现不认识的位置键时拒绝整个包（Mac 同样拒绝），免得两端算出的指纹不同。
    /// </summary>
    private static IEnumerable<string> ReferencedNames(JsonElement mac)
    {
        var known = new HashSet<string>(AppearanceSchema.Pieces.Select(p => p.Mac), StringComparer.Ordinal);
        var names = new List<string>();
        foreach (string key in new[] { "backgroundImage", "backgroundSource", "widgetImage", "widgetSource", "frameImage", "frameSource" })
        {
            if (mac.TryGetProperty(key, out JsonElement v) && v.ValueKind == JsonValueKind.String) names.Add(v.GetString()!);
        }
        if (mac.TryGetProperty("nodeStyles", out JsonElement styles) && styles.ValueKind == JsonValueKind.Object)
        {
            names.AddRange(styles.EnumerateObject().Where(p => p.Name.EndsWith("FillImage", StringComparison.Ordinal) && p.Value.ValueKind == JsonValueKind.String).Select(p => p.Value.GetString()!));
        }
        foreach (string map in new[] { "framePieces", "framePieceSources" })
        {
            if (!mac.TryGetProperty(map, out JsonElement obj) || obj.ValueKind != JsonValueKind.Object) continue;
            foreach (JsonProperty p in obj.EnumerateObject())
            {
                if (!known.Contains(p.Name)) throw new InvalidArchiveException("请选择 Suzu 导出的外观 ZIP 文件");
                if (p.Value.ValueKind == JsonValueKind.String) names.Add(p.Value.GetString()!);
            }
        }
        return names.Where(n => n.Length > 0).Distinct(StringComparer.Ordinal).ToList();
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
