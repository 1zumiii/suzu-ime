using System.IO.Compression;
using System.Net.Http;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace SuzuSettings.Services;

// 用户导入词库（ime-151、ime-152）。词库的解析、合并都在输入核心里（C API suzu_dicts_*），
// 设置程序经服务的控制通道调用（dicts.* 动作）。改动类调用成功后服务会请求部署：输入核心部署时
// 装上新词库，验证通过才切换，失败保留上一份。界面按 memdb-docs ime/2026-12-09-dict-page-ui-spec.md。

public sealed class DictCounts
{
    public int Total { get; init; }
    public int WithReading { get; init; }
    public int FromFile { get; init; }
    public int Inferred { get; init; }
    public int LowConfidence { get; init; }
    public int NoReading { get; init; }
    public int BadFileReading { get; init; }
    public int AiLimited { get; init; }
    public int DupMain { get; init; }
    public int Certain { get; init; }
}

public sealed class DictInfo
{
    public string Id { get; init; } = "";
    public string Name { get; init; } = "";
    public string Format { get; init; } = "";
    public string Source { get; init; } = "";
    public string Mode { get; init; } = "supplement";
    /// <summary>skip：待确认读音的词条先不导入；include：按推断读音导入。</summary>
    public string Pending { get; init; } = "skip";
    public bool Enabled { get; init; }
    public long ImportedAt { get; init; }
    public DictCounts Counts { get; init; } = new();

    /// <summary>还没校对、也没被导入的待确认词条数。</summary>
    public int PendingReview => Pending == "skip" ? Counts.LowConfidence : 0;
}

public sealed class DictBuild
{
    /// <summary>ok / building / waiting</summary>
    public string State { get; init; } = "";
    /// <summary>ok / failed / 空</summary>
    public string Last { get; init; } = "";
    public string Message { get; init; } = "";
    public long Time { get; init; }
    public long ActiveEntries { get; init; }
    public long NextEntries { get; init; }
    /// <summary>生效词条里来自外部导入的条数（不含内置附加词库）。旧核心没有这一项时为 -1。</summary>
    public long ActiveUserEntries { get; init; } = -1;
    public string ComposeError { get; init; } = "";
}

public sealed class DictEntry
{
    public string Word { get; init; } = "";
    public string Reading { get; init; } = "";
    public string Source { get; init; } = "";
    public bool Low { get; init; }
    public string Flags { get; init; } = "";
}

public sealed class DictPreview
{
    public string Token { get; init; } = "";
    public string Name { get; init; } = "";
    public string Format { get; init; } = "";
    public int BadLines { get; init; }
    public int DupInFile { get; init; }
    public DictCounts Counts { get; init; } = new();
}

/// <summary>名录（dicts.json）里的附加词库：和安卓、Mac 共用一份，按需下载，可以关掉。</summary>
public sealed class DictAddon
{
    public string Id { get; init; } = "";
    public string Title { get; init; } = "";
    public string Source { get; init; } = "";
    public string License { get; init; } = "";
    public string Url { get; init; } = "";
    public string Sha256 { get; init; } = "";
    public long Size { get; init; }
    /// <summary>uniform：统一按补充档；preserve：保留文件里的权重。</summary>
    public string Weight { get; init; } = "uniform";
}

/// <summary>主词库的状态：内置的那份，或者盖住它的下载版本。</summary>
public sealed class DictPackStatus
{
    public string Pack { get; init; } = "";
    public string Commit { get; init; } = "";
    public string BundledCommit { get; init; } = "";
    public bool Downloaded { get; init; }
}

/// <summary>在线名录里的词库包；名录由 rime-suzu 的同步任务在上游有新提交时更新。</summary>
public sealed class DictRemotePack
{
    public string Id { get; init; } = "";
    public string Repo { get; init; } = "";
    public string Commit { get; init; } = "";
    public string Url { get; init; } = "";
    public string Sha256 { get; init; } = "";
    public long Size { get; init; }
}

public sealed class DictListResult
{
    public List<DictInfo> Dicts { get; init; } = new();
    public DictBuild Build { get; init; } = new();
}

public sealed class DictEntriesResult
{
    public List<DictEntry> Entries { get; init; } = new();
    public int Matched { get; init; }
}

public sealed class DeletedWordEntry
{
    public string Dict { get; init; } = "";
    public string Code { get; init; } = "";
    public string RawCode { get; init; } = "";
    public string Text { get; init; } = "";
    public bool Readonly { get; init; }
}

public sealed class DeletedDictInfo
{
    public string Name { get; init; } = "";
    public bool Readonly { get; init; }
    public bool Readable { get; init; } = true;
    public int DeletedCount { get; init; }
}

public sealed class DeletedWordsListResult
{
    public List<DeletedWordEntry> Entries { get; init; } = new();
    public int Total { get; init; }
    public int AllTotal { get; init; }
    public int Offset { get; init; }
    public int Limit { get; init; }
    public bool Readonly { get; init; }
    public bool AnyReadonly { get; init; }
    public List<DeletedDictInfo> Dicts { get; init; } = new();
}

public sealed class DeletedWordRestoreResult
{
    public bool Restored { get; init; }
    public bool AlreadyRestored { get; init; }
    public bool Readonly { get; init; }
    public string Dict { get; init; } = "";
    public string Code { get; init; } = "";
    public string Text { get; init; } = "";
    public string? Error { get; init; }
}

/// <summary>一次调用的结果：成功时 Json 是核心返回的内容；失败时 Error 是核心的原因代码或通道错误。</summary>
public sealed record DictReply(bool Ok, string Json, string? Error, uint Status);

public interface IDictService
{
    Task<List<DictAddon>> CatalogAsync();
    Task<DictReply> ListAsync();
    Task<DictReply> PreviewAsync(string path);
    Task<DictReply> CommitAsync(string token, string optionsJson);
    Task<DictReply> UpdateAsync(string id, string changesJson);
    Task<DictReply> EntriesAsync(string scope, string filter, string query, int offset, int limit);
    Task<DictReply> SetReadingAsync(string scope, string word, string oldReading, string newReading);
    /// <summary>下载附加词库到临时目录并核对大小和 SHA-256，返回文件路径（调用方删掉所在目录）。</summary>
    Task<string> DownloadAddonAsync(DictAddon addon, CancellationToken cancellationToken);
    Task<DictReply> PackStatusAsync();
    /// <summary>读在线名录里的这个词库包；名录里没有时为 null。</summary>
    Task<DictRemotePack?> FetchRemotePackAsync(string id, CancellationToken cancellationToken);
    /// <summary>名录里的提交是否比 localCommit 新（按上游仓库里的提交时间）；查不到时抛出异常。</summary>
    Task<bool> IsNewerAsync(DictRemotePack remote, string localCommit, CancellationToken cancellationToken);
    /// <summary>下载词库包、核对大小和 SHA-256 并解压，返回解压目录（调用方删掉它的上一级）。</summary>
    Task<string> DownloadPackAsync(DictRemotePack remote, CancellationToken cancellationToken);
    /// <summary>由核心把解压好的词库包换进用户目录；成功后服务请求部署。</summary>
    Task<DictReply> InstallPackAsync(string dir);
    /// <summary>查询用户词库里仍保留删除标记（commits &lt; 0）的词条。</summary>
    Task<DictReply> ListDeletedWordsAsync(string query, int offset, int limit);
    /// <summary>按词库 + 原始编码 + 文本精确恢复一条已删除的用户词条。</summary>
    Task<DictReply> RestoreDeletedWordAsync(string dict, string rawCode, string text);
}

public static class DictJson
{
    public static readonly JsonSerializerOptions Options = new()
    {
        PropertyNamingPolicy = JsonNamingPolicy.SnakeCaseLower,
        PropertyNameCaseInsensitive = true,
        DefaultIgnoreCondition = JsonIgnoreCondition.WhenWritingNull,
    };

    public static T? Decode<T>(string json) where T : class
    {
        if (string.IsNullOrWhiteSpace(json)) return null;
        try
        {
            return JsonSerializer.Deserialize<T>(json, Options);
        }
        catch (JsonException)
        {
            return null;
        }
    }

    /// <summary>{"error": 原因} 里的原因代码；没有时为 null。</summary>
    public static string? ErrorCode(string json)
    {
        if (string.IsNullOrWhiteSpace(json)) return null;
        try
        {
            using JsonDocument doc = JsonDocument.Parse(json);
            return doc.RootElement.ValueKind == JsonValueKind.Object &&
                   doc.RootElement.TryGetProperty("error", out JsonElement e) &&
                   e.ValueKind == JsonValueKind.String
                ? e.GetString()
                : null;
        }
        catch (JsonException)
        {
            return null;
        }
    }

    /// <summary>在线名录里指定 id 的词库包；字段不合规的条目不认。</summary>
    public static DictRemotePack? ParseRemotePack(string json, string id)
    {
        try
        {
            using JsonDocument doc = JsonDocument.Parse(json);
            if (!doc.RootElement.TryGetProperty("packs", out JsonElement packs) || packs.ValueKind != JsonValueKind.Array)
            {
                return null;
            }
            var list = packs.Deserialize<List<DictRemotePack>>(Options) ?? new List<DictRemotePack>();
            return list.FirstOrDefault(p => p.Id == id && IsHex(p.Commit, 40) && IsHex(p.Sha256.ToLowerInvariant(), 64) &&
                                            GitHubSlug(p.Repo) != null &&
                                            p.Url.StartsWith("https://github.com/1zumiii/", StringComparison.Ordinal) &&
                                            p.Size is >= 1_048_576 and <= 512_000_000);
        }
        catch (JsonException)
        {
            return null;
        }
    }

    /// <summary>上游仓库 https://github.com/&lt;owner&gt;/&lt;repo&gt;.git 的 owner/repo；格式不对时为 null。</summary>
    public static string? GitHubSlug(string repo)
    {
        const string prefix = "https://github.com/", suffix = ".git";
        if (!repo.StartsWith(prefix, StringComparison.Ordinal) || !repo.EndsWith(suffix, StringComparison.Ordinal)) return null;
        string slug = repo[prefix.Length..^suffix.Length];
        string[] parts = slug.Split('/');
        bool ok = parts.Length == 2 && parts.All(p => p.Length > 0 && p != ".." &&
                                                     p.All(c => char.IsAsciiLetterOrDigit(c) || c is '-' or '_' or '.'));
        return ok ? slug : null;
    }

    private static bool IsHex(string s, int length) =>
        s.Length == length && s.All(c => c is >= '0' and <= '9' or >= 'a' and <= 'f');

    public static List<DictAddon> ParseCatalog(string json)
    {
        try
        {
            using JsonDocument doc = JsonDocument.Parse(json);
            if (!doc.RootElement.TryGetProperty("addons", out JsonElement addons) ||
                addons.ValueKind != JsonValueKind.Array)
            {
                return new List<DictAddon>();
            }
            return addons.Deserialize<List<DictAddon>>(Options) ?? new List<DictAddon>();
        }
        catch (JsonException)
        {
            return new List<DictAddon>();
        }
    }
}

public sealed class DictService : IDictService
{
    private const uint QuickTimeoutMs = 10000;
    // 解析十几万条的词库要一两秒，合并、改读音也可能慢；给足时间，避免界面误报失败
    private const uint SlowTimeoutMs = 120000;

    private static readonly HttpClient Http = CreateHttpClient();

    private readonly string? _pipeName;

    public DictService(string? pipeName)
    {
        _pipeName = pipeName;
    }

    private static HttpClient CreateHttpClient()
    {
        var client = new HttpClient { Timeout = TimeSpan.FromMinutes(10) };
        client.DefaultRequestHeaders.UserAgent.ParseAdd("SuzuSettings/0.1");
        return client;
    }

    private async Task<DictReply> InvokeAsync(string action, object payload, uint timeoutMs)
    {
        string body = JsonSerializer.Serialize(payload);
        ControlInvokeReply reply = await ControlClient.InvokeAsync(_pipeName, action, body, timeoutMs);
        string json = reply.ResultJson ?? "";
        if (reply.Status != ControlStatus.Ok)
        {
            return new DictReply(false, json, reply.ErrorDetail ?? reply.Status.ToString(), 0);
        }
        if (reply.ActionStatus != 0)
        {
            return new DictReply(false, json, DictJson.ErrorCode(json), reply.ActionStatus);
        }
        return new DictReply(true, json, null, 0);
    }

    public async Task<List<DictAddon>> CatalogAsync()
    {
        DictReply r = await InvokeAsync("dicts.catalog", new { }, QuickTimeoutMs);
        return r.Ok ? DictJson.ParseCatalog(r.Json) : new List<DictAddon>();
    }

    public Task<DictReply> ListAsync() => InvokeAsync("dicts.list", new { }, QuickTimeoutMs);

    public Task<DictReply> PreviewAsync(string path) =>
        InvokeAsync("dicts.preview", new { path }, SlowTimeoutMs);

    public Task<DictReply> CommitAsync(string token, string optionsJson) =>
        InvokeAsync("dicts.commit", new { token, options = optionsJson }, SlowTimeoutMs);

    public Task<DictReply> UpdateAsync(string id, string changesJson) =>
        InvokeAsync("dicts.update", new { id, changes = changesJson }, SlowTimeoutMs);

    public Task<DictReply> EntriesAsync(string scope, string filter, string query, int offset, int limit) =>
        InvokeAsync("dicts.entries", new { scope, filter, query, offset, limit }, QuickTimeoutMs);

    public Task<DictReply> SetReadingAsync(string scope, string word, string oldReading, string newReading) =>
        InvokeAsync("dicts.set_reading",
            new { scope, word, old_reading = oldReading, new_reading = newReading }, QuickTimeoutMs);

    public const string CatalogUrl = "https://raw.githubusercontent.com/1zumiii/suzu-ime/main/dicts.json";

    public Task<DictReply> PackStatusAsync() => InvokeAsync("dicts.pack_status", new { }, QuickTimeoutMs);

    public Task<DictReply> InstallPackAsync(string dir) =>
        InvokeAsync("dicts.pack_install", new { dir }, SlowTimeoutMs);

    public Task<DictReply> ListDeletedWordsAsync(string query, int offset, int limit) =>
        InvokeAsync("user_dict.deleted.list", new { query = query ?? "", offset, limit }, QuickTimeoutMs);

    public Task<DictReply> RestoreDeletedWordAsync(string dict, string rawCode, string text) =>
        InvokeAsync("user_dict.deleted.restore", new { dict, raw_code = rawCode, text }, QuickTimeoutMs);

    public async Task<DictRemotePack?> FetchRemotePackAsync(string id, CancellationToken cancellationToken)
    {
        // raw.githubusercontent.com 由 CDN 缓存 5 分钟；带上时间参数取最新的名录，避免同步刚完成时还拿到旧版本
        string json;
        try
        {
            json = await GetTextAsync(CatalogUrl + "?t=" + DateTimeOffset.UtcNow.ToUnixTimeSeconds(), cancellationToken);
        }
        catch (Exception ex) when (!cancellationToken.IsCancellationRequested && ex is HttpRequestException or TaskCanceledException)
        {
            // raw.githubusercontent.com 连不上时读 Suzu 镜像上的同一份名录
            json = await ReleaseMirror.FirstOfAsync(ReleaseMirror.Alternates(ReleaseMirror.CatalogUrl("dicts.json")),
                url => GetTextAsync(url, cancellationToken), cancellationToken);
        }
        if (json.Length > 256 * 1024) throw new InvalidDataException("名录太大");
        return DictJson.ParseRemotePack(json, id);
    }

    private static async Task<string> GetTextAsync(string url, CancellationToken cancellationToken)
    {
        using var request = new HttpRequestMessage(HttpMethod.Get, url);
        request.Headers.CacheControl = new System.Net.Http.Headers.CacheControlHeaderValue { NoCache = true };
        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
        timeout.CancelAfter(TimeSpan.FromSeconds(15));
        using HttpResponseMessage resp = await Http.SendAsync(request, timeout.Token);
        resp.EnsureSuccessStatusCode();
        return await resp.Content.ReadAsStringAsync(timeout.Token);
    }

    // 名录和本机谁先谁后都可能（同步刚完成、装的是开发构建），只比较是否相同会把旧版本当更新装回去
    public async Task<bool> IsNewerAsync(DictRemotePack remote, string localCommit, CancellationToken cancellationToken)
    {
        string? slug = DictJson.GitHubSlug(remote.Repo);
        if (slug == null || remote.Commit == localCommit) return false;
        Task<string> remoteDate = CommitDateAsync(slug, remote.Commit, cancellationToken);
        Task<string> localDate = CommitDateAsync(slug, localCommit, cancellationToken);
        return string.CompareOrdinal(await remoteDate, await localDate) > 0;
    }

    /// <summary>提交时间（ISO 8601，UTC，可以按字符串比较）。GitHub API 连不上时读 Suzu 镜像记下的提交时间。</summary>
    private static async Task<string> CommitDateAsync(string slug, string sha, CancellationToken cancellationToken)
    {
        try
        {
            return await GitHubCommitDateAsync(slug, sha, cancellationToken);
        }
        catch (Exception ex) when (!cancellationToken.IsCancellationRequested && ex is HttpRequestException or TaskCanceledException)
        {
            return await ReleaseMirror.CommitDateAsync(Http, sha, cancellationToken);
        }
    }

    /// <summary>用提交列表接口，响应里不带改动内容。</summary>
    private static async Task<string> GitHubCommitDateAsync(string slug, string sha, CancellationToken cancellationToken)
    {
        using var request = new HttpRequestMessage(HttpMethod.Get, $"https://api.github.com/repos/{slug}/commits?sha={sha}&per_page=1");
        request.Headers.Accept.ParseAdd("application/vnd.github+json");
        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
        timeout.CancelAfter(TimeSpan.FromSeconds(15));
        using HttpResponseMessage resp = await Http.SendAsync(request, timeout.Token);
        resp.EnsureSuccessStatusCode();
        using JsonDocument doc = JsonDocument.Parse(await resp.Content.ReadAsStringAsync(timeout.Token));
        JsonElement first = doc.RootElement.ValueKind == JsonValueKind.Array && doc.RootElement.GetArrayLength() > 0
            ? doc.RootElement[0]
            : throw new InvalidDataException("读不到上游提交");
        string? date = first.GetProperty("commit").GetProperty("committer").GetProperty("date").GetString();
        if (first.GetProperty("sha").GetString() != sha || date == null || !date.EndsWith('Z'))
        {
            throw new InvalidDataException("读不到上游提交");
        }
        return date;
    }

    public async Task<string> DownloadPackAsync(DictRemotePack remote, CancellationToken cancellationToken)
    {
        if (!Uri.TryCreate(remote.Url, UriKind.Absolute, out Uri? uri) || uri.Scheme != Uri.UriSchemeHttps)
        {
            throw new InvalidDataException("文件校验没有通过，请重试");
        }
        string localAppData = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        string dir = Path.Combine(localAppData, "Suzu", "staging", "downloads", "pack-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(dir);
        string zip = Path.Combine(dir, "pack.zip");
        try
        {
            await FetchToFileAsync(uri, remote.Sha256, zip, cancellationToken);
            string digest;
            await using (var stream = new FileStream(zip, FileMode.Open, FileAccess.Read, FileShare.Read, 1024 * 1024, useAsync: true))
            {
                digest = Convert.ToHexString(await SHA256.HashDataAsync(stream, cancellationToken)).ToLowerInvariant();
            }
            if (new FileInfo(zip).Length != remote.Size || !string.Equals(digest, remote.Sha256, StringComparison.OrdinalIgnoreCase))
            {
                throw new InvalidDataException("文件校验没有通过，请重试");
            }
            // ExtractToDirectory 拒绝解压到目标目录以外的条目
            string extracted = Path.Combine(dir, "pack");
            ZipFile.ExtractToDirectory(zip, extracted);
            File.Delete(zip);
            return extracted;
        }
        catch
        {
            TryDeleteDirectory(dir);
            throw;
        }
    }

    public async Task<string> DownloadAddonAsync(DictAddon addon, CancellationToken cancellationToken)
    {
        if (!IsPlainId(addon.Id) || !Uri.TryCreate(addon.Url, UriKind.Absolute, out Uri? uri) ||
            uri.Scheme != Uri.UriSchemeHttps)
        {
            throw new InvalidDataException("文件校验没有通过，请重试");
        }
        string localAppData = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        string dir = Path.Combine(localAppData, "Suzu", "staging", "downloads", "dict-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(dir);
        string file = Path.Combine(dir, addon.Id + ".dict.yaml");
        try
        {
            await FetchToFileAsync(uri, addon.Sha256, file, cancellationToken);
            var info = new FileInfo(file);
            string digest;
            await using (var stream = new FileStream(file, FileMode.Open, FileAccess.Read, FileShare.Read, 1024 * 1024, useAsync: true))
            {
                digest = Convert.ToHexString(await SHA256.HashDataAsync(stream, cancellationToken)).ToLowerInvariant();
            }
            if (info.Length != addon.Size || !string.Equals(digest, addon.Sha256, StringComparison.OrdinalIgnoreCase))
            {
                throw new InvalidDataException("文件校验没有通过，请重试");
            }
            return file;
        }
        catch
        {
            TryDeleteDirectory(dir);
            throw;
        }
    }

    /// <summary>GitHub 连不上（含中途断开）时，按哈希改从 Suzu 的 Cloudflare 镜像重下一次；下完照样核对大小与哈希。</summary>
    private static async Task FetchToFileAsync(Uri uri, string sha256, string path, CancellationToken cancellationToken)
    {
        try
        {
            await CopyToFileAsync(uri, path, cancellationToken);
        }
        catch (Exception ex) when (!cancellationToken.IsCancellationRequested &&
                                   ex is HttpRequestException or IOException or TaskCanceledException)
        {
            await ReleaseMirror.FirstOfAsync(ReleaseMirror.Alternates(ReleaseMirror.BlobUrl(sha256)), async url =>
            {
                await CopyToFileAsync(new Uri(url), path, cancellationToken);
                return true;
            }, cancellationToken);
        }
    }

    private static async Task CopyToFileAsync(Uri uri, string path, CancellationToken cancellationToken)
    {
        using HttpResponseMessage resp = await Http.GetAsync(uri, HttpCompletionOption.ResponseHeadersRead, cancellationToken);
        resp.EnsureSuccessStatusCode();
        await using Stream src = await resp.Content.ReadAsStreamAsync(cancellationToken);
        await using var dst = new FileStream(path, FileMode.Create, FileAccess.Write, FileShare.None, 1024 * 1024, useAsync: true);
        await src.CopyToAsync(dst, cancellationToken);
    }

    public static void TryDeleteDirectory(string dir)
    {
        try
        {
            if (Directory.Exists(dir)) Directory.Delete(dir, recursive: true);
        }
        catch (IOException)
        {
        }
        catch (UnauthorizedAccessException)
        {
        }
    }

    private static bool IsPlainId(string id) =>
        id.Length > 0 && id.Length <= 64 && id.All(c => char.IsAsciiLetterOrDigit(c) || c == '_' || c == '-');
}
