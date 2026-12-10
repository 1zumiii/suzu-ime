using System.Net.Http;
using System.Security.Cryptography;
using System.Text.Json;
using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>
/// 负责 AI 模型（HuggingFace 与 hf-mirror，先测速选快的）与万象语法模型（GitHub Releases）的流式下载与原子落盘。
/// AI 模型下载到暂存目录后仍交由 SuzuServer 执行 SHA-256 完整性校验并原子安装。
/// </summary>
public sealed class ModelDownloadService : IModelDownloadService
{
    public const string GrammarFileName = "wanxiang-lts-zh-hans.gram";
    public const string GrammarReleaseApiUrl = "https://api.github.com/repos/amzxyz/rime-wanxiang-data/releases/tags/LTS";
    public const string GrammarDirectUrl = "https://github.com/amzxyz/rime-wanxiang-data/releases/download/LTS/wanxiang-lts-zh-hans.gram";

    private static readonly HttpClient Http = CreateHttpClient();

    private static HttpClient CreateHttpClient()
    {
        var client = new HttpClient
        {
            Timeout = TimeSpan.FromMinutes(30),
        };
        client.DefaultRequestHeaders.UserAgent.ParseAdd("SuzuSettings/0.1");
        return client;
    }

    /// <summary>
    /// 模型的下载源。正式构建固定为 HuggingFace 与 hf-mirror。Debug 与测试命令行构建可用环境变量 SUZU_DEV_MODEL_HOST
    /// （例如 http://127.0.0.1:8765）换成本机的测试服务，目录结构同 HuggingFace（/{repo}/resolve/{revision}/{file}），
    /// 用于仓库公开前验收下载、校验与安装。
    /// </summary>
    internal static string[] ModelHosts()
    {
#if DEBUG || SUZU_SETTINGS_TEST_CLI
        string? dev = Environment.GetEnvironmentVariable("SUZU_DEV_MODEL_HOST");
        if (!string.IsNullOrWhiteSpace(dev) && Uri.TryCreate(dev.TrimEnd('/'), UriKind.Absolute, out Uri? u) &&
            (u.Scheme == Uri.UriSchemeHttp || u.Scheme == Uri.UriSchemeHttps))
        {
            return new[] { dev.TrimEnd('/') };
        }
#endif
        return new[] { "https://huggingface.co", "https://hf-mirror.com" };
    }

    private static string ResolveStagingDir()
    {
        string localAppData = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        string dir = Path.Combine(localAppData, "Suzu", "staging", "downloads");
        Directory.CreateDirectory(dir);
        return dir;
    }

    /// <summary>
    /// 名录里的 id、文件名会拼进本地路径和下载地址，只接受单个普通文件名：
    /// 不含路径分隔符、“..”、非法字符，防止写到暂存目录以外。
    /// </summary>
    public static bool IsSafeFileName(string? name)
    {
        if (string.IsNullOrWhiteSpace(name) || name.Length > 200) return false;
        if (name == "." || name == ".." || name.Contains("..", StringComparison.Ordinal)) return false;
        if (name.IndexOfAny(new[] { '/', '\\', ':' }) >= 0) return false;
        if (name.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0) return false;
        return name.Trim() == name;
    }

    /// <summary>删掉以前留下的下载目录（失败、取消或已安装完的），只保留最近一小时内的。</summary>
    private static void CleanupStaleRuns(string stagingDir)
    {
        try
        {
            foreach (string dir in Directory.EnumerateDirectories(stagingDir))
            {
                try
                {
                    if (Directory.GetLastWriteTimeUtc(dir) < DateTime.UtcNow.AddHours(-1))
                    {
                        Directory.Delete(dir, recursive: true);
                    }
                }
                catch
                {
                    // 正在被别的进程使用，下次再清
                }
            }
        }
        catch
        {
            // 清理失败不影响下载
        }
    }

    public async Task<(string ModelPath, string VocabPath)> DownloadAiModelAsync(
        ModelCatalogItem item,
        IProgress<double>? progress,
        CancellationToken cancellationToken)
    {
        if (string.IsNullOrWhiteSpace(item.Repo) || string.IsNullOrWhiteSpace(item.Revision))
        {
            throw new InvalidOperationException("模型名录缺少仓库或修订版本信息，无法在线下载。");
        }

        // 远端词表：名录写了就用它（几个模型共用一份词表），缺省为模型文件名 + ".vocab.txt"
        string vocabRemote = string.IsNullOrEmpty(item.VocabFile) ? item.File + ".vocab.txt" : item.VocabFile;
        if (!IsSafeFileName(item.Id) || !IsSafeFileName(item.File) || !IsSafeFileName(vocabRemote))
        {
            throw new InvalidOperationException("模型名录里的模型名或文件名不合法，已拒绝下载。");
        }

        string stagingDir = ResolveStagingDir();
        CleanupStaleRuns(stagingDir);
        string runDir = Path.Combine(stagingDir, $"{item.Id}-{Guid.NewGuid():N}");
        Directory.CreateDirectory(runDir);

        string modelPath = Path.Combine(runDir, item.File);
        string vocabPath = Path.Combine(runDir, item.File + ".vocab.txt");

        long totalExpected = Math.Max(1, item.SizeBytes + item.VocabSizeBytes);
        string[] hosts = await OrderHostsBySpeedAsync(
            ModelHosts(),
            $"/{item.Repo}/resolve/{item.Revision}/{item.File}",
            cancellationToken);

        Exception? lastError = null;
        foreach (string host in hosts)
        {
            try
            {
                string modelUrl = $"{host}/{item.Repo}/resolve/{item.Revision}/{item.File}";
                string vocabUrl = $"{host}/{item.Repo}/resolve/{item.Revision}/{vocabRemote}";

                await DownloadFileAsync(
                    modelUrl,
                    modelPath,
                    item.SizeBytes,
                    bytes => progress?.Report(Math.Clamp((double)bytes / totalExpected, 0, 0.98)),
                    cancellationToken);

                await DownloadFileAsync(
                    vocabUrl,
                    vocabPath,
                    item.VocabSizeBytes,
                    bytes => progress?.Report(Math.Clamp((double)(item.SizeBytes + bytes) / totalExpected, 0, 1.0)),
                    cancellationToken);

                progress?.Report(1.0);
                return (modelPath, vocabPath);
            }
            catch (OperationCanceledException)
            {
                TryDeleteDirectory(runDir);
                throw;
            }
            catch (Exception ex)
            {
                lastError = ex;
            }
        }

        TryDeleteDirectory(runDir);
        throw new InvalidOperationException(
            $"从 HuggingFace 与镜像站下载均失败：{lastError?.Message ?? "网络异常"}", lastError);
    }

    /// <summary>语法模型参考大小：拿不到发布信息时用于进度和兜底的体积检查，安装程序也用它显示大小。</summary>
    public const long GrammarKnownSize = 398_357_548;

    public GrammarStatusInfo GetGrammarStatus(string userDir)
    {
        if (string.IsNullOrWhiteSpace(userDir))
        {
            return new GrammarStatusInfo(false, 0, "");
        }
        string target = Path.Combine(userDir, GrammarFileName);
        try
        {
            if (File.Exists(target))
            {
                var fi = new FileInfo(target);
                if (fi.Length > 0)
                {
                    return new GrammarStatusInfo(true, fi.Length, target);
                }
            }
        }
        catch
        {
            // ignore I/O race
        }
        return new GrammarStatusInfo(false, 0, target);
    }

    public async Task<GrammarStatusInfo> DownloadGrammarAsync(
        string userDir,
        IProgress<double>? progress,
        CancellationToken cancellationToken)
    {
        if (string.IsNullOrWhiteSpace(userDir))
        {
            throw new InvalidOperationException("尚未获取到 Suzu 用户目录，请确认 SuzuServer 在线后重试。");
        }

        string downloadUrl = GrammarDirectUrl;
        const long knownSize = GrammarKnownSize;
        long expectedSize = knownSize;
        string? expectedSha256 = null;

        try
        {
            using var req = new HttpRequestMessage(HttpMethod.Get, GrammarReleaseApiUrl);
            req.Headers.Accept.ParseAdd("application/vnd.github+json");
            using HttpResponseMessage metaResp = await Http.SendAsync(req, cancellationToken);
            if (metaResp.IsSuccessStatusCode)
            {
                string json = await metaResp.Content.ReadAsStringAsync(cancellationToken);
                using JsonDocument doc = JsonDocument.Parse(json);
                if (doc.RootElement.TryGetProperty("assets", out JsonElement assets) &&
                    assets.ValueKind == JsonValueKind.Array)
                {
                    foreach (JsonElement asset in assets.EnumerateArray())
                    {
                        string? name = asset.TryGetProperty("name", out var n) ? n.GetString() : null;
                        if (!string.Equals(name, GrammarFileName, StringComparison.Ordinal)) continue;

                        if (asset.TryGetProperty("browser_download_url", out var u) && !string.IsNullOrEmpty(u.GetString()))
                        {
                            downloadUrl = u.GetString()!;
                        }
                        if (asset.TryGetProperty("size", out var sz) && sz.TryGetInt64(out long s) && s > 0)
                        {
                            expectedSize = s;
                        }
                        if (asset.TryGetProperty("digest", out var dg))
                        {
                            string? d = dg.GetString();
                            if (!string.IsNullOrEmpty(d) && d.StartsWith("sha256:", StringComparison.OrdinalIgnoreCase))
                            {
                                expectedSha256 = d.Substring(7).ToLowerInvariant();
                            }
                        }
                        break;
                    }
                }
            }
        }
        catch (OperationCanceledException)
        {
            throw;
        }
        catch
        {
            // GitHub API 限流或离线时直接回退到固定 LTS 下载地址
        }

        Directory.CreateDirectory(userDir);
        string targetPath = Path.Combine(userDir, GrammarFileName);
        string tmpPath = targetPath + ".download.tmp";

        try
        {
            await DownloadFileAsync(
                downloadUrl,
                tmpPath,
                expectedSize,
                bytes => progress?.Report(Math.Clamp((double)bytes / Math.Max(1, expectedSize), 0, 1.0)),
                cancellationToken);

            if (!string.IsNullOrEmpty(expectedSha256))
            {
                string actualSha = await ComputeSha256Async(tmpPath, cancellationToken);
                if (!string.Equals(actualSha, expectedSha256, StringComparison.OrdinalIgnoreCase))
                {
                    throw new InvalidOperationException("万象语法模型 SHA-256 校验失败，请重试下载。");
                }
            }
            else
            {
                // GitHub 接口限流或离线时拿不到哈希。DownloadFileAsync 已核对 Content-Length，
                // 这里再挡住明显不对的文件（错误页、被截断的半截文件），不让它覆盖现有模型。
                long got = new FileInfo(tmpPath).Length;
                if (got < knownSize / 2)
                {
                    throw new InvalidOperationException("下载到的语法模型大小不对，已放弃，现有模型没有改动。请稍后重试。");
                }
            }

            File.Move(tmpPath, targetPath, overwrite: true);
            progress?.Report(1.0);
            return GetGrammarStatus(userDir);
        }
        finally
        {
            try
            {
                if (File.Exists(tmpPath)) File.Delete(tmpPath);
            }
            catch
            {
                // ignore cleanup error
            }
        }
    }

    public async Task<GrammarStatusInfo> ImportGrammarFileAsync(
        string sourcePath,
        string userDir,
        CancellationToken cancellationToken)
    {
        if (string.IsNullOrWhiteSpace(userDir))
        {
            throw new InvalidOperationException("尚未获取到 Suzu 用户目录，请确认 SuzuServer 在线后重试。");
        }
        if (!File.Exists(sourcePath))
        {
            throw new FileNotFoundException("所选语法模型文件不存在。", sourcePath);
        }

        Directory.CreateDirectory(userDir);
        string targetPath = Path.Combine(userDir, GrammarFileName);
        string tmpPath = targetPath + ".import.tmp";

        try
        {
            await using (var src = new FileStream(sourcePath, FileMode.Open, FileAccess.Read, FileShare.Read, 1024 * 1024, useAsync: true))
            await using (var dst = new FileStream(tmpPath, FileMode.Create, FileAccess.Write, FileShare.None, 1024 * 1024, useAsync: true))
            {
                await src.CopyToAsync(dst, cancellationToken);
            }
            File.Move(tmpPath, targetPath, overwrite: true);
            return GetGrammarStatus(userDir);
        }
        finally
        {
            try
            {
                if (File.Exists(tmpPath)) File.Delete(tmpPath);
            }
            catch
            {
                // ignore cleanup error
            }
        }
    }

    /// <summary>分段下载的段数。实测经代理访问 HuggingFace 单连接约 0.2 MB/s，8 段合计约 1.1 MB/s。</summary>
    private const int MaxSegments = 8;

    /// <summary>每段至少这么大；小文件（词表）不分段。</summary>
    private const long MinSegmentBytes = 4L * 1024 * 1024;

    /// <summary>
    /// 下载前给每个源取 1 MB 测速，快的排前面；测速失败的排最后但仍会尝试。
    /// 原来固定先连 huggingface.co，只有失败才换镜像，慢但没断时会一直慢下去。
    /// </summary>
    private static async Task<string[]> OrderHostsBySpeedAsync(
        string[] hosts, string pathOnHost, CancellationToken cancellationToken)
    {
        async Task<double> ProbeAsync(string host)
        {
            using var cts = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
            cts.CancelAfter(TimeSpan.FromSeconds(5));
            var sw = System.Diagnostics.Stopwatch.StartNew();
            long got = 0;
            try
            {
                using var req = new HttpRequestMessage(HttpMethod.Get, host + pathOnHost);
                req.Headers.Range = new System.Net.Http.Headers.RangeHeaderValue(0, 1024 * 1024 - 1);
                using HttpResponseMessage resp = await Http.SendAsync(req, HttpCompletionOption.ResponseHeadersRead, cts.Token);
                if (!resp.IsSuccessStatusCode) return -1;
                await using Stream s = await resp.Content.ReadAsStreamAsync(cts.Token);
                byte[] buf = new byte[64 * 1024];
                int n;
                while (got < 1024 * 1024 && (n = await s.ReadAsync(buf, cts.Token)) > 0) got += n;
            }
            catch (OperationCanceledException) when (!cancellationToken.IsCancellationRequested)
            {
                // 5 秒没测完：按已收到的字节算速度
            }
            catch (HttpRequestException)
            {
                return -1;
            }
            double secs = Math.Max(sw.Elapsed.TotalSeconds, 0.001);
            return got / secs;
        }

        double[] speeds = await Task.WhenAll(hosts.Select(ProbeAsync));
        cancellationToken.ThrowIfCancellationRequested();
        return hosts
            .Select((h, i) => (h, speed: speeds[i]))
            .OrderByDescending(x => x.speed)
            .Select(x => x.h)
            .ToArray();
    }

    private static async Task DownloadFileAsync(
        string url,
        string destPath,
        long expectedSize,
        Action<long>? onBytes,
        CancellationToken cancellationToken)
    {
        if (expectedSize >= MinSegmentBytes * 2 &&
            await TryDownloadSegmentedAsync(url, destPath, expectedSize, onBytes, cancellationToken))
        {
            return;
        }
        await DownloadSingleAsync(url, destPath, expectedSize, onBytes, cancellationToken);
    }

    /// <summary>服务器不按 Range 返回 206 时抛出，改走单连接。</summary>
    private sealed class RangeNotSupportedException : Exception
    {
    }

    /// <summary>
    /// 按 Range 分段并行下载到同一个文件的不同位置。每段断线后从断点续传，最多重试 3 次。
    /// 服务器不支持分段时返回 false，由调用方改走单连接。
    /// </summary>
    private static async Task<bool> TryDownloadSegmentedAsync(
        string url,
        string destPath,
        long size,
        Action<long>? onBytes,
        CancellationToken cancellationToken)
    {
        int segments = (int)Math.Clamp(size / MinSegmentBytes, 1, MaxSegments);
        long per = (size + segments - 1) / segments;
        long done = 0;
        using var cts = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);

        using (Microsoft.Win32.SafeHandles.SafeFileHandle handle = File.OpenHandle(
                   destPath, FileMode.Create, FileAccess.Write, FileShare.None, FileOptions.Asynchronous, size))
        {
            async Task SegmentAsync(long start, long end)
            {
                long pos = start;
                for (int attempt = 0; ; attempt++)
                {
                    try
                    {
                        using var req = new HttpRequestMessage(HttpMethod.Get, url);
                        req.Headers.Range = new System.Net.Http.Headers.RangeHeaderValue(pos, end);
                        using HttpResponseMessage resp = await Http.SendAsync(req, HttpCompletionOption.ResponseHeadersRead, cts.Token);
                        if (resp.StatusCode != System.Net.HttpStatusCode.PartialContent ||
                            resp.Content.Headers.ContentRange?.From != pos ||
                            resp.Content.Headers.ContentRange?.Length is long total && total != size)
                        {
                            if (resp.IsSuccessStatusCode) throw new RangeNotSupportedException();
                            throw new HttpRequestException($"服务器返回 HTTP {(int)resp.StatusCode}");
                        }
                        await using Stream src = await resp.Content.ReadAsStreamAsync(cts.Token);
                        byte[] buffer = new byte[128 * 1024];
                        int read;
                        while (pos <= end && (read = await src.ReadAsync(buffer, cts.Token)) > 0)
                        {
                            int take = (int)Math.Min(read, end - pos + 1);
                            await RandomAccess.WriteAsync(handle, buffer.AsMemory(0, take), pos, cts.Token);
                            pos += take;
                            onBytes?.Invoke(Interlocked.Add(ref done, take));
                        }
                        if (pos > end) return;
                        throw new IOException("连接中途断开");
                    }
                    catch (Exception ex) when (ex is HttpRequestException or IOException && attempt < 3 &&
                                               !cts.IsCancellationRequested)
                    {
                        await Task.Delay(TimeSpan.FromSeconds(1 + attempt), cts.Token);
                    }
                }
            }

            var tasks = new List<Task>();
            for (int i = 0; i < segments; i++)
            {
                long start = i * per;
                long end = Math.Min(size, start + per) - 1;
                if (start <= end) tasks.Add(SegmentAsync(start, end));
            }
            try
            {
                Task all = Task.WhenAll(tasks);
                // 任何一段失败就取消其余各段，不必等它们跑完
                foreach (Task t in tasks)
                {
                    _ = t.ContinueWith(_ => cts.Cancel(), TaskContinuationOptions.OnlyOnFaulted);
                }
                await all;
            }
            catch when (tasks.Any(t => t.Exception?.InnerException is RangeNotSupportedException) &&
                        !cancellationToken.IsCancellationRequested)
            {
                handle.Dispose();
                File.Delete(destPath);
                return false;
            }
            catch when (cts.IsCancellationRequested && !cancellationToken.IsCancellationRequested)
            {
                // 被兄弟段的失败取消：抛出真正的那个错误
                Exception? first = tasks.Select(t => t.Exception?.InnerException)
                    .FirstOrDefault(e => e is not null and not OperationCanceledException);
                if (first != null) throw first;
                throw;
            }
        }

        if (Interlocked.Read(ref done) != size)
        {
            throw new InvalidOperationException($"下载不完整：收到 {done} 字节，应为 {size} 字节。");
        }
        return true;
    }

    private static async Task DownloadSingleAsync(
        string url,
        string destPath,
        long expectedSize,
        Action<long>? onBytes,
        CancellationToken cancellationToken)
    {
        using HttpResponseMessage response = await Http.GetAsync(url, HttpCompletionOption.ResponseHeadersRead, cancellationToken);
        if (!response.IsSuccessStatusCode)
        {
            throw new HttpRequestException($"服务器返回 HTTP {(int)response.StatusCode}");
        }

        long? declared = response.Content.Headers.ContentLength;
        long total = declared ?? expectedSize;
        await using Stream src = await response.Content.ReadAsStreamAsync(cancellationToken);
        await using var dst = new FileStream(destPath, FileMode.Create, FileAccess.Write, FileShare.None, 128 * 1024, useAsync: true);

        byte[] buffer = new byte[128 * 1024];
        long written = 0;
        int read;
        while ((read = await src.ReadAsync(buffer, cancellationToken)) > 0)
        {
            await dst.WriteAsync(buffer.AsMemory(0, read), cancellationToken);
            written += read;
            if (total > 0 && written > total * 2 && total > 10_000_000)
            {
                throw new InvalidOperationException("下载文件体积超出预期，已中止。");
            }
            onBytes?.Invoke(written);
        }
        await dst.FlushAsync(cancellationToken);

        // 连接中途断开时 ReadAsync 也可能正常返回 0，必须核对长度，否则半截文件会被当成功。
        if (written == 0)
        {
            throw new InvalidOperationException("下载到的文件是空的。");
        }
        if (declared.HasValue && written != declared.Value)
        {
            throw new InvalidOperationException($"下载不完整：收到 {written} 字节，应为 {declared.Value} 字节。");
        }
    }

    private static void TryDeleteDirectory(string dir)
    {
        try
        {
            if (Directory.Exists(dir)) Directory.Delete(dir, recursive: true);
        }
        catch
        {
            // 下次下载时 CleanupStaleRuns 会再清
        }
    }

    private static async Task<string> ComputeSha256Async(string filePath, CancellationToken cancellationToken)
    {
        await using var stream = new FileStream(filePath, FileMode.Open, FileAccess.Read, FileShare.Read, 1024 * 1024, useAsync: true);
        byte[] hash = await SHA256.HashDataAsync(stream, cancellationToken);
        return Convert.ToHexString(hash).ToLowerInvariant();
    }
}
