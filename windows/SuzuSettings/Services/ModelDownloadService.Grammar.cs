using System.Net.Http;
using System.Security.Cryptography;
using System.Text.Json;
using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>万象语法模型的下载、导入与状态（从 ModelDownloadService.cs 拆出）。</summary>
public sealed partial class ModelDownloadService
{
    private static bool IsSha256(string s) => s.Length == 64 && s.All(Uri.IsHexDigit);

    /// <summary>镜像上的 catalog/grammar.json（Sync Catalog Mirror 工作流按 GitHub 发布信息写的）；读不到返回 null。</summary>
    private static async Task<(long Size, string Sha256)?> ReadMirroredGrammarAsync(CancellationToken cancellationToken)
    {
        foreach (string url in ReleaseMirror.Alternates(ReleaseMirror.CatalogUrl("grammar.json")))
        {
            if (await ReadMirroredGrammarAsync(url, cancellationToken) is { } found) return found;
        }
        return null;
    }

    private static async Task<(long Size, string Sha256)?> ReadMirroredGrammarAsync(string url, CancellationToken cancellationToken)
    {
        try
        {
            using var timeout = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
            timeout.CancelAfter(TimeSpan.FromSeconds(15));
            using HttpResponseMessage resp = await Http.GetAsync(url, timeout.Token);
            if (!resp.IsSuccessStatusCode) return null;
            using JsonDocument doc = JsonDocument.Parse(await resp.Content.ReadAsStringAsync(timeout.Token));
            JsonElement r = doc.RootElement;
            return r.ValueKind == JsonValueKind.Object &&
                   r.TryGetProperty("name", out JsonElement n) && n.ValueKind == JsonValueKind.String && n.GetString() == GrammarFileName &&
                   r.TryGetProperty("size", out JsonElement s) && s.TryGetInt64(out long size) && size > 1_048_576 &&
                   r.TryGetProperty("sha256", out JsonElement h) && h.ValueKind == JsonValueKind.String &&
                   h.GetString() is { Length: 64 } sha && sha.All(Uri.IsHexDigit)
                ? (size, sha.ToLowerInvariant())
                : null;
        }
        catch (Exception ex) when (!cancellationToken.IsCancellationRequested && ex is HttpRequestException or JsonException or TaskCanceledException)
        {
            return null;
        }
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
        if (expectedSha256 == null && await ReadMirroredGrammarAsync(cancellationToken) is { } mirrored)
        {
            // 拿不到 GitHub 的发布信息时，用 Suzu 镜像记下的大小和哈希
            (expectedSize, expectedSha256) = mirrored;
        }

        Directory.CreateDirectory(userDir);
        string targetPath = Path.Combine(userDir, GrammarFileName);
        string tmpPath = targetPath + ".download.tmp";

        try
        {
            try
            {
                await DownloadFileAsync(
                    downloadUrl,
                    tmpPath,
                    expectedSize,
                    bytes => progress?.Report(Math.Clamp((double)bytes / Math.Max(1, expectedSize), 0, 1.0)),
                    cancellationToken);
            }
            catch (Exception) when (!cancellationToken.IsCancellationRequested && expectedSha256 != null)
            {
                // GitHub 下载失败时按哈希改从 Suzu 镜像下载，下面照样核对哈希
                await ReleaseMirror.FirstOfAsync(ReleaseMirror.Alternates(ReleaseMirror.BlobUrl(expectedSha256)), async url =>
                {
                    await DownloadFileAsync(
                        url,
                        tmpPath,
                        expectedSize,
                        bytes => progress?.Report(Math.Clamp((double)bytes / Math.Max(1, expectedSize), 0, 1.0)),
                        cancellationToken);
                    return true;
                }, cancellationToken);
            }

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
}
