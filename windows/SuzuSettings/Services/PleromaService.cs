using System.Text.Json;
using SuzuSettings.Models;

namespace SuzuSettings.Services;

// 模型库与 Syzygy 组合推理（Pleroma）。模型库是用户目录下 pleroma/library.json 列出的模型，
// 可以单独使用，也可以两个按权重组合打分。清单、校验、写入与融合都在输入核心里（C API suzu_pleroma_*），
// 设置程序经服务的控制通道调用（pleroma.* 动作）。输入核心每次按键检查选择文件，改完下一次按键生效，不用部署。
// 界面照 Mac 端 macos/SuzuSettings/Sources/Models/PleromaView.swift。

public sealed class PleromaModel
{
    public string Id { get; init; } = "";
    public string Title { get; init; } = "";
    public string Note { get; init; } = "";
    /// <summary>generalist：通才，可以单独使用；expert：领域专家，只在组合里用；refiner：精排模型，只在汇流里用，没有词表。</summary>
    public string Role { get; init; } = "generalist";
    public bool Available { get; init; }
    /// <summary>库目录里的文件名（模型与词表）。</summary>
    public string File { get; init; } = "";
    public string Vocab { get; init; } = "";
    /// <summary>下载来源，写法同仓库里的 models.json。还没发布的模型为空。</summary>
    public string Repo { get; init; } = "";
    public string Revision { get; init; } = "";
    public string Sha256 { get; init; } = "";
    public long SizeBytes { get; init; }
    /// <summary>远端词表文件名（名录的 vocab_remote，缺省为 File + ".vocab.txt"），下载后按 Vocab 命名。</summary>
    public string VocabRemote { get; init; } = "";
    public string VocabSha256 { get; init; } = "";
    public long VocabSizeBytes { get; init; }
    /// <summary>false：引用的是“模型”页下载的同一文件，删除要去“模型”页。</summary>
    public bool Owned { get; init; } = true;

    /// <summary>
    /// 下拉列表、模型管理里的名字：短名加说明，如“Sophia（通用模型）”“PG200（6 层通用模型）”，新旧模型一样（同 Mac pickerTitle）。
    /// 名录的 note 在括号前写模型名称或用途，括号内的使用场景不放进来。
    /// </summary>
    public string DisplayTitle
    {
        get
        {
            string code = ShortTitle;
            int detail = Note.AsSpan().IndexOfAny('（', '(');
            string label = (detail < 0 ? Note : Note[..detail]).Trim();
            if (code == Title || label.Length == 0) return code;
            return $"{code}（{label}）";
        }
    }

    /// <summary>
    /// 卡片上、选中后的名字：去掉“Suzu-Pleroma-”“Suzu-UER6-”这类前缀，不带括号说明（同 Mac shortTitle）。
    /// </summary>
    public string ShortTitle
    {
        get
        {
            const string prefix = "Suzu-Pleroma-";
            if (Title.StartsWith(prefix, StringComparison.OrdinalIgnoreCase) && Title.Length > prefix.Length)
                return Title[prefix.Length..];
            int dash = Title.LastIndexOf('-');
            if (Title.StartsWith("Suzu-UER", StringComparison.OrdinalIgnoreCase) && dash >= 0 && dash < Title.Length - 1)
                return Title[(dash + 1)..];
            int cut = Title.AsSpan().IndexOfAny('（', '(');
            return (cut < 0 ? Title : Title[..cut]).Trim();
        }
    }

    public bool IsGeneralist => Role != "expert";

    /// <summary>清单里写了下载来源。</summary>
    public bool CanDownload => Repo.Length > 0 && Revision.Length > 0;

    /// <summary>组合的下拉框里，没下载的模型旁边显示下载图标。</summary>
    public bool NeedsDownload => !Available;

    public string SizeText => SizeBytes > 0 ? $"{SizeBytes / (1024.0 * 1024.0):F1} MB" : "";
}

public sealed class PleromaPreset
{
    /// <summary>稳定标识（名录的 id），不随显示名变化。</summary>
    public string Id { get; init; } = "";
    /// <summary>名录写的显示名；为空时从 Title 的冒号前取。</summary>
    public string DisplayName { get; init; } = "";
    public string Title { get; init; } = "";
    public string A { get; init; } = "";
    public string B { get; init; } = "";
    public double WeightA { get; init; } = 0.5;

    /// <summary>清单里的标题形如“综合增强：PG200 20% + V2-pg 80%”，菜单里只显示冒号前的名字。</summary>
    public string Name
    {
        get
        {
            if (DisplayName.Length > 0) return DisplayName;
            int i = Title.IndexOf('：');
            if (i < 0) i = Title.IndexOf(':');
            return i < 0 ? Title : Title[..i];
        }
    }
}

public sealed class PleromaLibrary
{
    public string Dir { get; init; } = "";
    public List<PleromaModel> Models { get; init; } = new();
    /// <summary>精排模型（Ennoia）。单独一项，不进组合的下拉框。</summary>
    public List<PleromaModel> Refiners { get; init; } = new();
    public List<PleromaPreset> Presets { get; init; } = new();
    public string? Error { get; init; }

    public PleromaModel? Refiner => Refiners.FirstOrDefault();
}

/// <summary>输入法写的加载状态（suzu_pleroma_status.json）。</summary>
public sealed class PleromaStatus
{
    /// <summary>loading / ready / failed</summary>
    public string State { get; init; } = "";
    public string? LoadedMode { get; init; }
    public string? LoadedModel { get; init; }
    public string? LoadedModelB { get; init; }
    /// <summary>已加载的精排模型，没有时为空。</summary>
    public string? LoadedRefiner { get; init; }
    public string? Error { get; init; }
}

public sealed class PleromaSelection
{
    public bool Enabled { get; init; }
    /// <summary>fused：Syzygy 组合；single：单独使用模型库里的一个模型（IdSingle 为空时用下载的模型）。</summary>
    public string Mode { get; init; } = "fused";
    public string IdA { get; init; } = "";
    public string IdB { get; init; } = "";
    public double WeightA { get; init; } = 0.5;
    public string ModelA { get; init; } = "";
    public string ModelB { get; init; } = "";
    public string IdSingle { get; init; } = "";
    public string ModelSingle { get; init; } = "";
    /// <summary>已启用精排，且文件在本机。</summary>
    public bool Refine { get; init; }
    public PleromaStatus? Status { get; init; }
}

/// <summary>写选择的结果。校验失败时 Errors 是核心给的 {键: 原因}；通道失败时 Errors 为空、Message 有说明。</summary>
public sealed record PleromaWriteResult(bool Ok, IReadOnlyDictionary<string, string> Errors, string? Message);

public interface IPleromaService
{
    /// <summary>读模型库清单。通道不通或核心太旧时返回 null。</summary>
    Task<PleromaLibrary?> LibraryAsync();
    Task<PleromaSelection?> ReadAsync();
    /// <summary>changes 是 enabled、mode、id_a、id_b、id_single、weight_a、schedule、refine 的任意子集。</summary>
    Task<PleromaWriteResult> WriteAsync(IReadOnlyDictionary<string, object> changes);
    /// <summary>删除模型库里一个模型的文件（清单不动）。正在使用的模型由核心拒绝，Error 是给用户看的原因。</summary>
    Task<(bool Ok, string? Error)> RemoveAsync(string id);
}

public static class PleromaJson
{
    public static PleromaLibrary? ParseLibrary(string json)
    {
        try
        {
            using JsonDocument doc = JsonDocument.Parse(json);
            JsonElement root = doc.RootElement;
            List<PleromaModel> models = ParseModels(root, "models"), refiners = ParseModels(root, "refiners");
            var presets = new List<PleromaPreset>();
            if (root.TryGetProperty("presets", out JsonElement ps) && ps.ValueKind == JsonValueKind.Array)
            {
                foreach (JsonElement p in ps.EnumerateArray())
                {
                    presets.Add(new PleromaPreset
                    {
                        Id = Str(p, "id"),
                        DisplayName = Str(p, "name"),
                        Title = Str(p, "title"),
                        A = Str(p, "a"),
                        B = Str(p, "b"),
                        WeightA = Num(p, "weight_a", 0.5),
                    });
                }
            }
            string? error = root.TryGetProperty("error", out JsonElement e) && e.ValueKind == JsonValueKind.String
                ? e.GetString()
                : null;
            return new PleromaLibrary { Dir = Str(root, "dir"), Models = models, Refiners = refiners, Presets = presets, Error = error };
        }
        catch (JsonException)
        {
            return null;
        }
    }

    private static List<PleromaModel> ParseModels(JsonElement root, string key)
    {
        var models = new List<PleromaModel>();
        if (!root.TryGetProperty(key, out JsonElement ms) || ms.ValueKind != JsonValueKind.Array) return models;
        foreach (JsonElement m in ms.EnumerateArray())
        {
            string id = Str(m, "id");
            if (id.Length == 0) continue;
            models.Add(new PleromaModel
            {
                Id = id,
                Title = Str(m, "title") is { Length: > 0 } t ? t : id,
                Note = Str(m, "note"),
                Role = Str(m, "role") is { Length: > 0 } r ? r : "generalist",
                Available = Bool(m, "available"),
                File = Str(m, "file"),
                Vocab = Str(m, "vocab"),
                Repo = Str(m, "repo"),
                Revision = Str(m, "revision"),
                Sha256 = Str(m, "sha256"),
                SizeBytes = (long)Math.Max(0, Num(m, "size", 0)),
                VocabRemote = Str(m, "vocab_remote"),
                VocabSha256 = Str(m, "vocab_sha256"),
                VocabSizeBytes = (long)Math.Max(0, Num(m, "vocab_size", 0)),
                Owned = !(m.TryGetProperty("owned", out JsonElement ow) && ow.ValueKind == JsonValueKind.False),
            });
        }
        return models;
    }

    public static PleromaSelection? ParseSelection(string json)
    {
        try
        {
            using JsonDocument doc = JsonDocument.Parse(json);
            JsonElement root = doc.RootElement;
            PleromaStatus? status = null;
            if (root.TryGetProperty("status", out JsonElement s) && s.ValueKind == JsonValueKind.Object)
            {
                JsonElement loaded = s.TryGetProperty("loaded", out JsonElement l) && l.ValueKind == JsonValueKind.Object
                    ? l
                    : default;
                bool hasLoaded = loaded.ValueKind == JsonValueKind.Object;
                status = new PleromaStatus
                {
                    State = Str(s, "state"),
                    LoadedMode = hasLoaded ? Str(loaded, "mode") : null,
                    LoadedModel = hasLoaded ? Str(loaded, "model") : null,
                    LoadedModelB = hasLoaded && loaded.TryGetProperty("model_b", out _) ? Str(loaded, "model_b") : null,
                    LoadedRefiner = hasLoaded && loaded.TryGetProperty("refiner", out _) ? Str(loaded, "refiner") : null,
                    Error = s.TryGetProperty("error", out JsonElement se) && se.ValueKind == JsonValueKind.String ? se.GetString() : null,
                };
            }
            return new PleromaSelection
            {
                Enabled = Bool(root, "enabled"),
                Mode = Str(root, "mode") == "single" ? "single" : "fused",
                IdA = Str(root, "id_a"),
                IdB = Str(root, "id_b"),
                WeightA = Math.Clamp(Num(root, "weight_a", 0.5), 0, 1),
                ModelA = Str(root, "model_a"),
                ModelB = Str(root, "model_b"),
                IdSingle = Str(root, "id_single"),
                ModelSingle = Str(root, "model_single"),
                Refine = Bool(root, "refine"),
                Status = status,
            };
        }
        catch (JsonException)
        {
            return null;
        }
    }

    public static Dictionary<string, string> ParseErrors(string json)
    {
        var errors = new Dictionary<string, string>(StringComparer.Ordinal);
        try
        {
            using JsonDocument doc = JsonDocument.Parse(json);
            if (doc.RootElement.ValueKind != JsonValueKind.Object) return errors;
            foreach (JsonProperty p in doc.RootElement.EnumerateObject())
            {
                if (p.Value.ValueKind == JsonValueKind.String) errors[p.Name] = p.Value.GetString() ?? "";
            }
        }
        catch (JsonException)
        {
        }
        return errors;
    }

    private static string Str(JsonElement e, string key) =>
        e.ValueKind == JsonValueKind.Object && e.TryGetProperty(key, out JsonElement v) && v.ValueKind == JsonValueKind.String
            ? v.GetString() ?? ""
            : "";

    private static bool Bool(JsonElement e, string key) =>
        e.ValueKind == JsonValueKind.Object && e.TryGetProperty(key, out JsonElement v) && v.ValueKind == JsonValueKind.True;

    private static double Num(JsonElement e, string key, double def)
    {
        if (e.ValueKind == JsonValueKind.Object && e.TryGetProperty(key, out JsonElement v) &&
            v.ValueKind == JsonValueKind.Number && v.TryGetDouble(out double d) && double.IsFinite(d))
        {
            return d;
        }
        return def;
    }
}

/// <summary>
/// 下载模型库里的一个模型：来源与目录模型同一套下载器（HuggingFace 与镜像，repo/revision/file；
/// 词表为名录的 vocab_remote，缺省 file + ".vocab.txt"），模型与词表都按名录的 SHA-256 校验，
/// 通过后放进模型库目录：模型按 file、词表按 vocab 命名；共用的词表已在且校验通过时不覆盖，损坏时替换。
/// 下载失败或取消时抛出，已下的部分留在暂存目录，再调用接着下；下完以后（装好或校验失败）暂存都会清掉。
/// </summary>
public static class PleromaDownloads
{
    public static async Task InstallAsync(
        IModelDownloadService downloader, PleromaModel m, string libraryDir,
        IProgress<double>? progress, CancellationToken cancellationToken)
    {
        bool hasVocab = m.Role != "refiner";
        if (!ModelDownloadService.IsSafeFileName(m.File) || (hasVocab && !ModelDownloadService.IsSafeFileName(m.Vocab)))
        {
            throw new InvalidOperationException("模型库清单里的文件名不合法，已拒绝下载。");
        }
        ModelCatalogItem item = ToCatalogItem(m);
        var (modelPath, vocabPath) = await downloader.DownloadAiModelAsync(item, progress, cancellationToken);
        try
        {
            if (m.Sha256.Length > 0 && !string.Equals(await Sha256Async(modelPath), m.Sha256, StringComparison.OrdinalIgnoreCase))
            {
                throw new InvalidOperationException("文件不完整，请重新下载。");
            }
            if (hasVocab && m.VocabSha256.Length > 0 && !string.Equals(await Sha256Async(vocabPath), m.VocabSha256, StringComparison.OrdinalIgnoreCase))
            {
                throw new InvalidOperationException("文件不完整，请重新下载。");
            }
            Directory.CreateDirectory(libraryDir);
            if (hasVocab)
            {
                string vocabDst = Path.Combine(libraryDir, m.Vocab);
                if (!File.Exists(vocabDst))
                {
                    File.Move(vocabPath, vocabDst);
                }
                else if (m.VocabSha256.Length > 0 &&
                         !string.Equals(await Sha256Async(vocabDst), m.VocabSha256, StringComparison.OrdinalIgnoreCase))
                {
                    // 已在的共享词表校验不通过（核心此时显示为需下载）：换上这份校验过的
                    File.Move(vocabPath, vocabDst, overwrite: true);
                }
            }
            File.Move(modelPath, Path.Combine(libraryDir, m.File), overwrite: true);
        }
        finally
        {
            try
            {
                string? dir = Path.GetDirectoryName(modelPath);
                if (dir != null && Directory.Exists(dir)) Directory.Delete(dir, recursive: true);
            }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
        }
    }

    /// <summary>
    /// 安装时用：补齐一个预设缺的模型和精排模型，启用汇流。已经下好的不重复下载，全部到位后才写选择。
    /// report 收到（已下载字节，总字节），只算缺的部分。
    /// </summary>
    public static async Task InstallPresetAsync(
        IPleromaService pleroma, IModelDownloadService downloader, string presetId,
        Action<long, long>? report, CancellationToken cancellationToken)
    {
        PleromaLibrary library = await pleroma.LibraryAsync() ?? throw new InvalidOperationException("没有读到模型列表");
        PleromaPreset preset = library.Presets.FirstOrDefault(p => p.Id == presetId)
            ?? throw new InvalidOperationException($"模型列表里没有 {presetId}");
        List<PleromaModel> missing = new[] { preset.A, preset.B }
            .Select(id => library.Models.FirstOrDefault(m => m.Id == id)
                ?? throw new InvalidOperationException($"模型列表里没有 {id}"))
            .Where(m => !m.Available).ToList();
        PleromaModel? refiner = library.Refiner is { Available: false } r ? r : null;

        long total = missing.Sum(TotalBytes) + (refiner == null ? 0 : TotalBytes(refiner)), done = 0;
        foreach (PleromaModel m in missing) await DownloadAsync(m);

        // 两个模型到齐就先启用，Ennoia 没下完也能用；它下完再打开精排
        var changes = new Dictionary<string, object>
        {
            ["enabled"] = true, ["mode"] = "fused",
            ["id_a"] = preset.A, ["id_b"] = preset.B, ["weight_a"] = preset.WeightA,
        };
        if (library.Refiner != null && refiner == null) changes["refine"] = true;
        await EnableAsync(changes);
        if (refiner == null) return;
        await DownloadAsync(refiner);
        await EnableAsync(new Dictionary<string, object> { ["refine"] = true });

        async Task DownloadAsync(PleromaModel m)
        {
            long start = done, size = TotalBytes(m);
            var progress = new Progress<double>(p => report?.Invoke(start + (long)(p * size), total));
            await InstallAsync(downloader, m, library.Dir, progress, cancellationToken);
            done += size;
        }

        async Task EnableAsync(Dictionary<string, object> values)
        {
            PleromaWriteResult written = await pleroma.WriteAsync(values);
            if (!written.Ok)
            {
                throw new InvalidOperationException(written.Message ?? written.Errors.Values.FirstOrDefault() ?? "没能启用模型");
            }
        }
    }

    private static long TotalBytes(PleromaModel m) => m.SizeBytes + m.VocabSizeBytes;

    /// <summary>交给下载器的条目（与“模型”页同一套下载、暂存与续传）。</summary>
    public static ModelCatalogItem ToCatalogItem(PleromaModel m) =>
        new(m.Id, m.Title, m.File, m.SizeBytes, false, false, m.Repo, m.Revision,
            VocabSizeBytes: m.VocabSizeBytes, VocabFile: m.VocabRemote, Sha256: m.Sha256, VocabSha256: m.VocabSha256,
            HasVocab: m.Role != "refiner");

    private static async Task<string> Sha256Async(string path)
    {
        await using FileStream fs = File.OpenRead(path);
        byte[] hash = await System.Security.Cryptography.SHA256.HashDataAsync(fs);
        return Convert.ToHexString(hash).ToLowerInvariant();
    }
}

public sealed class PleromaService : IPleromaService
{
    private const uint TimeoutMs = 10000;

    private readonly string? _pipeName;

    public PleromaService(string? pipeName)
    {
        _pipeName = pipeName;
    }

    public async Task<PleromaLibrary?> LibraryAsync()
    {
        ControlInvokeReply reply = await ControlClient.InvokeAsync(_pipeName, "pleroma.library", "{}", TimeoutMs);
        if (reply.Status != ControlStatus.Ok || reply.ActionStatus != 0) return null;
        return PleromaJson.ParseLibrary(reply.ResultJson ?? "");
    }

    public async Task<PleromaSelection?> ReadAsync()
    {
        ControlInvokeReply reply = await ControlClient.InvokeAsync(_pipeName, "pleroma.read", "{}", TimeoutMs);
        if (reply.Status != ControlStatus.Ok || reply.ActionStatus != 0) return null;
        return PleromaJson.ParseSelection(reply.ResultJson ?? "");
    }

    public async Task<PleromaWriteResult> WriteAsync(IReadOnlyDictionary<string, object> changes)
    {
        string body = JsonSerializer.Serialize(new { changes = JsonSerializer.Serialize(changes) });
        ControlInvokeReply reply = await ControlClient.InvokeAsync(_pipeName, "pleroma.write", body, TimeoutMs);
        if (reply.Status != ControlStatus.Ok)
        {
            return new PleromaWriteResult(false, new Dictionary<string, string>(), "没有连上输入法服务");
        }
        if (reply.ActionStatus != 0)
        {
            Dictionary<string, string> errors = PleromaJson.ParseErrors(reply.ResultJson ?? "");
            errors.Remove("error", out string? message);
            return new PleromaWriteResult(false, errors, message);
        }
        return new PleromaWriteResult(true, new Dictionary<string, string>(), null);
    }

    public async Task<(bool Ok, string? Error)> RemoveAsync(string id)
    {
        string body = JsonSerializer.Serialize(new { id });
        ControlInvokeReply reply = await ControlClient.InvokeAsync(_pipeName, "pleroma.remove", body, TimeoutMs);
        if (reply.Status != ControlStatus.Ok) return (false, "没有连上输入法服务");
        if (reply.ActionStatus == 0) return (true, null);
        // 核心给 {"_": 原因}，服务给 {"error": 原因}
        Dictionary<string, string> errors = PleromaJson.ParseErrors(reply.ResultJson ?? "");
        return (false, errors.Values.FirstOrDefault(v => v.Length > 0) ?? "删除失败");
    }
}
