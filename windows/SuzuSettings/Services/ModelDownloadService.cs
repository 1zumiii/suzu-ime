using System.Net.Http;
using System.Security.Cryptography;
using System.Text.Json;
using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>
/// 负责 AI 模型（HuggingFace / hf-mirror 兜底）与万象语法模型（GitHub Releases）的流式下载与原子落盘。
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

    private static string ResolveStagingDir()
    {
        string localAppData = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        string dir = Path.Combine(localAppData, "Suzu", "staging", "downloads");
        Directory.CreateDirectory(dir);
        return dir;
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

        string stagingDir = ResolveStagingDir();
        string runDir = Path.Combine(stagingDir, $"{item.Id}-{Guid.NewGuid():N}");
        Directory.CreateDirectory(runDir);

        string modelPath = Path.Combine(runDir, item.File);
        string vocabPath = Path.Combine(runDir, item.File + ".vocab.txt");

        long totalExpected = Math.Max(1, item.SizeBytes + item.VocabSizeBytes);
        string[] hosts = { "https://huggingface.co", "https://hf-mirror.com" };

        Exception? lastError = null;
        foreach (string host in hosts)
        {
            try
            {
                string modelUrl = $"{host}/{item.Repo}/resolve/{item.Revision}/{item.File}";
                string vocabUrl = $"{host}/{item.Repo}/resolve/{item.Revision}/{item.File}.vocab.txt";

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
                throw;
            }
            catch (Exception ex)
            {
                lastError = ex;
            }
        }

        throw new InvalidOperationException(
            $"从 HuggingFace 与镜像站下载均失败：{lastError?.Message ?? "网络异常"}", lastError);
    }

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
        long expectedSize = 398_357_548;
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

    private static async Task DownloadFileAsync(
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

        long total = response.Content.Headers.ContentLength ?? expectedSize;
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
    }

    private static async Task<string> ComputeSha256Async(string filePath, CancellationToken cancellationToken)
    {
        await using var stream = new FileStream(filePath, FileMode.Open, FileAccess.Read, FileShare.Read, 1024 * 1024, useAsync: true);
        byte[] hash = await SHA256.HashDataAsync(stream, cancellationToken);
        return Convert.ToHexString(hash).ToLowerInvariant();
    }
}
