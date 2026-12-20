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
    private static readonly Regex VersionPattern = new(@"^v\d+\.\d+\.\d+$");

    /// <summary>清单里的 Windows 安装包。文件名必须由版本号按命名规则拼出，哈希必须是 64 位十六进制；清单里没有更新说明。</summary>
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
            return new ReleaseInfo(tag, ver.ToString(), tag, "", $"{UpdateService.RepoWeb}/releases/tag/{tag}", name, Base + name, 0, sha);
        }
        catch (JsonException)
        {
            return null;
        }
    }

    /// <summary>读镜像清单；读不到返回 null，由调用方沿用 GitHub 的错误。</summary>
    public static async Task<ReleaseInfo?> FetchAsync(SemVer? current, CancellationToken ct)
    {
        try
        {
            using var http = new HttpClient { Timeout = TimeSpan.FromSeconds(15) };
            http.DefaultRequestHeaders.UserAgent.ParseAdd($"Suzu-Windows/{current?.ToString() ?? "0.0.0"}");
            using HttpResponseMessage resp = await http.GetAsync(ManifestUrl, ct);
            return resp.IsSuccessStatusCode ? Parse(await resp.Content.ReadAsStringAsync(ct)) : null;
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
