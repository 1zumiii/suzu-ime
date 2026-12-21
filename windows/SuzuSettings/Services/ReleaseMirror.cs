using System.Text.Json;
using System.Text.RegularExpressions;

namespace SuzuSettings.Services;

/// <summary>
/// Cloudflare R2 上的下载镜像（download.suzu-ime.com）。GitHub 连不上时，检查更新和下载安装包改走这里。
/// 镜像由仓库的 Sync Release Mirror 工作流维护：四个安装包都对过 GitHub 发布的 SHA-256，才更新 latest.json。
/// </summary>
public static class ReleaseMirror
{
    public const string Base = "https://download.suzu-ime.com/";
    public const string ManifestUrl = Base + "latest.json";

    /// <summary>第二个镜像：腾讯云 EdgeOne 全球加速，回源到同一个 R2，内容相同。Cloudflare 那条线不通时再试它。</summary>
    public const string BackupBase = "https://mirror.suzu-ime.com/";

    /// <summary>镜像地址依次可试的线路：按应用级线路偏好与探测结果排序（Cloudflare / EdgeOne）。不是镜像的地址原样返回。</summary>
    public static string[] Alternates(string url)
    {
        if (!url.StartsWith(Base, StringComparison.Ordinal) && !url.StartsWith(BackupBase, StringComparison.Ordinal))
            return new[] { url };
        return NetworkRoutes.Shared.OrderedMirrorBases()
            .Select(b => NetworkRoutes.ReplaceMirrorBase(url, b))
            .ToArray();
    }

    /// <summary>按应用级资源线路策略对「GitHub 直连」与「镜像」做延迟竞速。</summary>
    public static Task<T> HedgedResourceAsync<T>(
        Func<CancellationToken, Task<T>> github,
        Func<CancellationToken, Task<T>> mirror,
        CancellationToken ct)
    {
        var attempts = NetworkRoutes.Shared.Snapshot.PrefersMirrorForResources
            ? new[] { mirror, github }
            : new[] { github, mirror };
        return HedgedAsync(attempts, ct);
    }

    /// <summary>延迟竞速时，前一路还没结果，隔多久加发下一路。</summary>
    public static TimeSpan HedgeDelay { get; set; } = TimeSpan.FromSeconds(1);

    /// <summary>
    /// 延迟竞速（hedged requests），用于读名录、清单这类小请求：先发第一路（通常是 GitHub），
    /// 还没结果时每隔 <see cref="HedgeDelay"/> 加发下一路，某一路失败就立刻发下一路。
    /// 先拿到有效结果的那路胜出，其余取消；都失败时抛出第一路的错误。GitHub 正常时镜像收不到请求。
    /// </summary>
    public static async Task<T> HedgedAsync<T>(IReadOnlyList<Func<CancellationToken, Task<T>>> attempts, CancellationToken ct)
    {
        using var race = CancellationTokenSource.CreateLinkedTokenSource(ct);
        using var timers = CancellationTokenSource.CreateLinkedTokenSource(ct);
        var running = new List<Task<T>>();
        var all = new List<Task<T>>();
        int next = 0;
        void Launch()
        {
            Task<T> t;
            try
            {
                t = attempts[next](race.Token);
            }
            catch (Exception ex)
            {
                t = Task.FromException<T>(ex);
            }
            next++;
            running.Add(t);
            all.Add(t);
        }
        try
        {
            Launch();
            while (running.Count > 0)
            {
                var waits = running.Cast<Task>().ToList();
                Task? delay = next < attempts.Count ? Task.Delay(HedgeDelay, timers.Token) : null;
                if (delay != null) waits.Add(delay);
                Task done = await Task.WhenAny(waits);
                if (done == delay)
                {
                    Launch();
                    continue;
                }
                var finished = (Task<T>)done;
                running.Remove(finished);
                if (finished.IsCompletedSuccessfully)
                {
                    race.Cancel();
                    return finished.Result;
                }
                if (next < attempts.Count) Launch();
            }
            ct.ThrowIfCancellationRequested();
            return await all[0];
        }
        finally
        {
            timers.Cancel();
        }
    }

    /// <summary>同上，每一路是一个地址。</summary>
    public static Task<T> HedgedAsync<T>(IEnumerable<string> urls, Func<string, CancellationToken, Task<T>> attempt, CancellationToken ct) =>
        HedgedAsync(urls.Select(u => (Func<CancellationToken, Task<T>>)(c => attempt(u, c))).ToList(), ct);

    /// <summary>依次试每个地址，返回第一个成功的结果；用户取消时不再换线路，都失败时抛出最后一个错误。</summary>
    public static async Task<T> FirstOfAsync<T>(IEnumerable<string> urls, Func<string, Task<T>> body, CancellationToken ct)
    {
        Exception? last = null;
        foreach (string url in urls)
        {
            try
            {
                return await body(url);
            }
            catch (Exception ex) when (!ct.IsCancellationRequested)
            {
                last = ex;
            }
        }
        System.Runtime.ExceptionServices.ExceptionDispatchInfo.Throw(last ?? new HttpRequestException("没有可用的镜像"));
        throw null!;
    }
    private static readonly Regex VersionPattern = new(@"^v\d+\.\d+\.\d+$");

    /// <summary>清单里的 Windows 安装包。文件名必须由版本号按命名规则拼出，哈希必须是 64 位十六进制；标题和更新说明取清单里的（旧清单没有时为空）。</summary>
    public static ReleaseInfo? Parse(string json)
    {
        try
        {
            using JsonDocument doc = JsonDocument.Parse(json);
            JsonElement root = doc.RootElement;
            if (root.ValueKind != JsonValueKind.Object ||
                !root.TryGetProperty("version", out JsonElement v) || v.ValueKind != JsonValueKind.String ||
                v.GetString() is not { } tagVersion || !VersionPattern.IsMatch(tagVersion) || SemVer.Parse(tagVersion) is not { } ver)
            {
                return null;
            }
            if (!root.TryGetProperty("files", out JsonElement files) || files.ValueKind != JsonValueKind.Object ||
                !files.TryGetProperty("mirror-windows", out JsonElement file) || file.ValueKind != JsonValueKind.Object)
            {
                return null;
            }
            string name = $"suzu-windows-v{ver}-x64.exe";
            if (!file.TryGetProperty("name", out JsonElement n) || n.ValueKind != JsonValueKind.String || n.GetString() != name ||
                !file.TryGetProperty("sha256", out JsonElement s) || s.ValueKind != JsonValueKind.String ||
                s.GetString() is not { Length: 64 } hex || UpdateService.Sha256FromChecksumFile(hex) is not { } sha)
            {
                return null;
            }
            string tag = $"Suzu-ime-v{ver}";
            string? Text(string key) =>
                root.TryGetProperty(key, out JsonElement t) && t.ValueKind == JsonValueKind.String ? t.GetString() : null;
            string title = Text("title") is { Length: > 0 } tt ? tt : tag;
            return new ReleaseInfo(tag, ver.ToString(), title, Text("notes") ?? "", $"{UpdateService.RepoWeb}/releases/tag/{tag}", name, Base + name, 0, sha);
        }
        catch (JsonException)
        {
            return null;
        }
    }

    /// <summary>词库包、模型等按 SHA-256 存放的文件（Sync Catalog Mirror 工作流上传前已核对哈希，下载方仍要自己核对）。</summary>
    public static string BlobUrl(string sha256) => Base + "blob/" + sha256.ToLowerInvariant();

    /// <summary>词库与模型目录的镜像，内容与仓库 main 分支上的相同。</summary>
    public static string CatalogUrl(string name) => Base + "catalog/" + name;

    /// <summary>上游提交的提交时间。GitHub API 连不上时读镜像上的 catalog/commits.json（工作流记下的词库各版本提交时间）。</summary>
    public static async Task<string> CommitDateAsync(HttpClient http, string sha, CancellationToken ct)
    {
        string json = await FirstOfAsync(Alternates(CatalogUrl("commits.json")), async url =>
        {
            using var timeout = CancellationTokenSource.CreateLinkedTokenSource(ct);
            timeout.CancelAfter(TimeSpan.FromSeconds(15));
            using HttpResponseMessage resp = await http.GetAsync(url, timeout.Token);
            resp.EnsureSuccessStatusCode();
            return await resp.Content.ReadAsStringAsync(timeout.Token);
        }, ct);
        using JsonDocument doc = JsonDocument.Parse(json);
        return doc.RootElement.ValueKind == JsonValueKind.Object && doc.RootElement.TryGetProperty(sha, out JsonElement d) &&
               d.ValueKind == JsonValueKind.String && d.GetString() is { } date && date.EndsWith('Z')
            ? date
            : throw new InvalidDataException("读不到上游提交");
    }

    /// <summary>读镜像清单；读不到返回 null，由调用方沿用 GitHub 的错误。</summary>
    public static async Task<ReleaseInfo?> FetchAsync(SemVer? current, CancellationToken ct)
    {
        try
        {
            using var http = new HttpClient { Timeout = TimeSpan.FromSeconds(15) };
            http.DefaultRequestHeaders.UserAgent.ParseAdd($"Suzu-Windows/{current?.ToString() ?? "0.0.0"}");
            foreach (string url in Alternates(ManifestUrl))
            {
                try
                {
                    using HttpResponseMessage resp = await http.GetAsync(url, ct);
                    if (resp.IsSuccessStatusCode) return Parse(await resp.Content.ReadAsStringAsync(ct));
                }
                catch (Exception ex) when (!ct.IsCancellationRequested && ex is HttpRequestException or TaskCanceledException)
                {
                }
            }
            return null;
        }
        catch (HttpRequestException)
        {
            return null;
        }
        catch (TaskCanceledException) when (!ct.IsCancellationRequested)
        {
            return null;
        }
    }
}
