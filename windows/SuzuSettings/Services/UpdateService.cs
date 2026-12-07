using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;
using System.Text.RegularExpressions;

namespace SuzuSettings.Services;

/// <summary>语义化版本号（主.次.修订）。</summary>
public readonly record struct SemVer(int Major, int Minor, int Patch) : IComparable<SemVer>
{
    private static readonly Regex Pattern = new(@"(?:^|[^0-9])v?(\d+)\.(\d+)(?:\.(\d+))?(?:$|[^0-9])");

    /// <summary>从版本串、tag 或安装包名里取第一组版本号，例如 suzu-windows-v0.1.22-preview-x64.msi 取 0.1.22。</summary>
    public static SemVer? Parse(string? raw)
    {
        if (string.IsNullOrEmpty(raw)) return null;
        Match m = Pattern.Match(raw);
        if (!m.Success) return null;
        int patch = m.Groups[3].Success ? int.Parse(m.Groups[3].Value) : 0;
        return new SemVer(int.Parse(m.Groups[1].Value), int.Parse(m.Groups[2].Value), patch);
    }

    public int CompareTo(SemVer other) =>
        Major != other.Major ? Major.CompareTo(other.Major)
        : Minor != other.Minor ? Minor.CompareTo(other.Minor)
        : Patch.CompareTo(other.Patch);

    public static bool operator >(SemVer a, SemVer b) => a.CompareTo(b) > 0;
    public static bool operator <(SemVer a, SemVer b) => a.CompareTo(b) < 0;

    public override string ToString() => $"{Major}.{Minor}.{Patch}";
}

/// <summary>GitHub Release 里的一个 Windows 安装包。</summary>
public sealed record ReleaseInfo(
    string TagName,
    string Version,
    string Title,
    string Notes,
    string HtmlUrl,
    string AssetName,
    string AssetUrl,
    long AssetSize,
    string? AssetSha256);

/// <summary>
/// 更新状态，存在 %LOCALAPPDATA%\Suzu\state\update_state.json。设置应用与 SuzuServer 的后台检查共用；
/// SuzuServer 只读 lastNotifiedVersion。
/// </summary>
public sealed record UpdateState
{
    public bool AutoCheckEnabled { get; init; } = true;
    public DateTimeOffset? LastCheckedAt { get; init; }
    public string? LastNotifiedVersion { get; init; }
    public DateTimeOffset? LastNotifiedAt { get; init; }
    public string? SkippedVersion { get; init; }
    public ReleaseInfo? CachedLatest { get; init; }
}

/// <summary>
/// 低频更新检查，规则与 macOS 的 AppUpdater 相同：自动检查每 3 天最多一次；同一新版本每 7 天最多提醒一次；
/// 用户可以跳过某个版本或关掉自动检查。下载后按 GitHub 给出的 SHA-256 摘要校验，再交给 msiexec 安装（带 /norestart）。
/// </summary>
public static class UpdateService
{
    public const string ReleasesApi = "https://api.github.com/repos/1zumiii/suzu-ime/releases?per_page=20";
    public const string ReleasesPage = "https://github.com/1zumiii/suzu-ime/releases";
    public static readonly TimeSpan CheckInterval = TimeSpan.FromDays(3);
    public static readonly TimeSpan NotifyInterval = TimeSpan.FromDays(7);

    /// <summary>后台检查要提醒时的退出码（SuzuServer 据此弹托盘通知）。</summary>
    public const int ExitNotify = 10;

    // 与 windows/Installer/Package.wxs 的 UpgradeCode 一致
    private const string UpgradeCode = "{8E4A6D53-9F72-4C6B-9E8F-3C2A1B5E7D99}";

    private static readonly JsonSerializerOptions JsonOptions = new()
    {
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
        DefaultIgnoreCondition = JsonIgnoreCondition.WhenWritingNull,
        WriteIndented = true,
        // 状态文件只在本机读写，中文直接写出，便于排查
        Encoder = System.Text.Encodings.Web.JavaScriptEncoder.UnsafeRelaxedJsonEscaping,
    };

    public static string DefaultStatePath => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Suzu", "state", "update_state.json");

    public static string DownloadDir => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Suzu", "staging", "updates");

    // ---------------------------------------------------------------- 规则

    public static bool ShouldAutoCheck(UpdateState state, DateTimeOffset now) =>
        state.AutoCheckEnabled && (state.LastCheckedAt is not { } last || now - last >= CheckInterval);

    public static bool ShouldNotify(ReleaseInfo release, SemVer current, UpdateState state, DateTimeOffset now)
    {
        if (SemVer.Parse(release.Version) is not { } v || !(v > current)) return false;
        if (state.SkippedVersion == release.Version) return false;
        if (state.LastNotifiedVersion == release.Version && state.LastNotifiedAt is { } at)
        {
            return now - at >= NotifyInterval;
        }
        return true;
    }

    public static ReleaseInfo? AvailableUpdate(UpdateState state, SemVer? current)
    {
        if (current is not { } cur || state.CachedLatest is not { } latest) return null;
        if (SemVer.Parse(latest.Version) is not { } v || !(v > cur)) return null;
        return state.SkippedVersion == latest.Version ? null : latest;
    }

    /// <summary>从 GitHub Releases 列表里选出版本号最高的 Windows x64 安装包（跳过草稿与预发布）。</summary>
    public static ReleaseInfo? SelectLatestWindowsRelease(string json)
    {
        using JsonDocument doc = JsonDocument.Parse(json);
        if (doc.RootElement.ValueKind != JsonValueKind.Array) return null;
        ReleaseInfo? best = null;
        SemVer bestVer = default;
        foreach (JsonElement rel in doc.RootElement.EnumerateArray())
        {
            if (Bool(rel, "draft") || Bool(rel, "prerelease")) continue;
            if (!rel.TryGetProperty("assets", out JsonElement assets) || assets.ValueKind != JsonValueKind.Array) continue;
            string tag = Str(rel, "tag_name");
            foreach (JsonElement a in assets.EnumerateArray())
            {
                string name = Str(a, "name");
                string lower = name.ToLowerInvariant();
                if (!lower.EndsWith(".msi") || !lower.Contains("windows") || lower.Contains("arm64")) continue;
                if (SemVer.Parse(name) is not { } ver) continue;
                if (best != null && !(ver > bestVer)) continue;
                string digest = Str(a, "digest");
                string? sha = digest.StartsWith("sha256:", StringComparison.OrdinalIgnoreCase) && digest.Length == 7 + 64
                    ? digest[7..].ToLowerInvariant()
                    : null;
                string title = Str(rel, "name");
                best = new ReleaseInfo(
                    tag,
                    ver.ToString(),
                    title.Length > 0 ? title : tag,
                    Str(rel, "body").Trim(),
                    Str(rel, "html_url"),
                    name,
                    Str(a, "browser_download_url"),
                    a.TryGetProperty("size", out JsonElement sz) && sz.ValueKind == JsonValueKind.Number ? sz.GetInt64() : 0,
                    sha);
                bestVer = ver;
            }
        }
        return best;
    }

    private static string Str(JsonElement e, string name) =>
        e.TryGetProperty(name, out JsonElement v) && v.ValueKind == JsonValueKind.String ? v.GetString() ?? "" : "";

    private static bool Bool(JsonElement e, string name) =>
        e.TryGetProperty(name, out JsonElement v) && v.ValueKind == JsonValueKind.True;

    // ---------------------------------------------------------------- 状态文件

    public static UpdateState LoadState(string path)
    {
        try
        {
            if (File.Exists(path))
            {
                return JsonSerializer.Deserialize<UpdateState>(File.ReadAllText(path), JsonOptions) ?? new UpdateState();
            }
        }
        catch (Exception ex) when (ex is IOException or JsonException or UnauthorizedAccessException)
        {
        }
        return new UpdateState();
    }

    public static void SaveState(string path, UpdateState state)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        string tmp = path + ".tmp";
        File.WriteAllText(tmp, JsonSerializer.Serialize(state, JsonOptions), new UTF8Encoding(false));
        File.Move(tmp, path, overwrite: true);
    }

    // ---------------------------------------------------------------- 网络

    private static HttpClient CreateClient(SemVer? current)
    {
        var http = new HttpClient { Timeout = TimeSpan.FromSeconds(30) };
        http.DefaultRequestHeaders.UserAgent.ParseAdd($"Suzu-Windows/{current?.ToString() ?? "0.0.0"}");
        return http;
    }

    public static async Task<ReleaseInfo?> FetchLatestAsync(SemVer? current, CancellationToken ct)
    {
        using HttpClient http = CreateClient(current);
        using var req = new HttpRequestMessage(HttpMethod.Get, ReleasesApi);
        req.Headers.Accept.ParseAdd("application/vnd.github+json");
        using HttpResponseMessage resp = await http.SendAsync(req, ct);
        if (!resp.IsSuccessStatusCode)
        {
            throw new HttpRequestException($"GitHub 返回 HTTP {(int)resp.StatusCode}，请稍后重试。");
        }
        return SelectLatestWindowsRelease(await resp.Content.ReadAsStringAsync(ct));
    }

    /// <summary>下载安装包到 %LOCALAPPDATA%\Suzu\staging\updates，有摘要时校验 SHA-256。</summary>
    public static async Task<string> DownloadAsync(
        ReleaseInfo release, SemVer? current, IProgress<double>? progress, CancellationToken ct)
    {
        Directory.CreateDirectory(DownloadDir);
        string dest = Path.Combine(DownloadDir, Path.GetFileName(release.AssetName));
        string part = dest + ".part";
        using HttpClient http = CreateClient(current);
        http.Timeout = Timeout.InfiniteTimeSpan;
        using HttpResponseMessage resp = await http.GetAsync(release.AssetUrl, HttpCompletionOption.ResponseHeadersRead, ct);
        if (!resp.IsSuccessStatusCode)
        {
            throw new HttpRequestException($"GitHub 返回 HTTP {(int)resp.StatusCode}，请稍后重试。");
        }
        long total = release.AssetSize > 0 ? release.AssetSize : resp.Content.Headers.ContentLength ?? 0;
        using var sha = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        long received = 0;
        try
        {
            await using (Stream src = await resp.Content.ReadAsStreamAsync(ct))
            await using (var dst = new FileStream(part, FileMode.Create, FileAccess.Write, FileShare.None))
            {
                byte[] buf = new byte[128 * 1024];
                int n;
                while ((n = await src.ReadAsync(buf, ct)) > 0)
                {
                    await dst.WriteAsync(buf.AsMemory(0, n), ct);
                    sha.AppendData(buf, 0, n);
                    received += n;
                    if (total > 0) progress?.Report((double)received / total);
                }
            }
            if (received == 0) throw new InvalidDataException("下载的安装包不完整，请重试。");
            if (release.AssetSha256 is { } expected &&
                !string.Equals(Convert.ToHexString(sha.GetHashAndReset()), expected, StringComparison.OrdinalIgnoreCase))
            {
                throw new InvalidDataException("安装包校验失败，请重新下载。");
            }
            File.Move(part, dest, overwrite: true);
            return dest;
        }
        catch
        {
            try { File.Delete(part); } catch (IOException) { }
            throw;
        }
    }

    /// <summary>用 msiexec 打开安装界面。必须带 /norestart：安装输入法不许重启电脑。</summary>
    public static void LaunchInstaller(string msiPath)
    {
        Process.Start(new ProcessStartInfo
        {
            FileName = "msiexec.exe",
            Arguments = $"/i \"{msiPath}\" /norestart",
            UseShellExecute = true,
        });
    }

    // ---------------------------------------------------------------- 本机版本

    /// <summary>已安装的 Suzu 版本（按 MSI 的 UpgradeCode 查）。没装（例如开发时直接运行）返回 null。</summary>
    public static SemVer? InstalledVersion()
    {
        try
        {
            var product = new StringBuilder(39);
            if (MsiEnumRelatedProducts(UpgradeCode, 0, 0, product) != 0) return null;
            var buf = new StringBuilder(64);
            int len = buf.Capacity;
            if (MsiGetProductInfo(product.ToString(), "VersionString", buf, ref len) != 0) return null;
            return SemVer.Parse(buf.ToString());
        }
        catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException)
        {
            return null;
        }
    }

    [DllImport("msi.dll", CharSet = CharSet.Unicode, EntryPoint = "MsiEnumRelatedProductsW")]
    private static extern uint MsiEnumRelatedProducts(string upgradeCode, int reserved, int index, StringBuilder productCode);

    [DllImport("msi.dll", CharSet = CharSet.Unicode, EntryPoint = "MsiGetProductInfoW")]
    private static extern uint MsiGetProductInfo(string product, string property, StringBuilder value, ref int len);

    // ---------------------------------------------------------------- 后台检查

    /// <summary>
    /// SuzuServer 定时调起的无界面检查（SuzuSettings.exe --background-update-check）。到检查时间才联网；
    /// 要提醒时记下提醒时间并返回 <see cref="ExitNotify"/>，否则返回 0。联网失败静默返回 1。
    /// </summary>
    public static async Task<int> RunBackgroundCheckAsync(string statePath, SemVer? current, Func<SemVer?, CancellationToken, Task<ReleaseInfo?>> fetch, DateTimeOffset now)
    {
        if (current is not { } cur) return 0;
        UpdateState state = LoadState(statePath);
        if (!ShouldAutoCheck(state, now)) return 0;
        ReleaseInfo? latest;
        try
        {
            using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(60));
            latest = await fetch(cur, cts.Token);
        }
        catch (Exception ex) when (ex is HttpRequestException or TaskCanceledException or JsonException)
        {
            return 1;
        }
        state = state with { LastCheckedAt = now, CachedLatest = latest };
        bool notify = latest != null && ShouldNotify(latest, cur, state, now);
        if (notify) state = state with { LastNotifiedVersion = latest!.Version, LastNotifiedAt = now };
        SaveState(statePath, state);
        return notify ? ExitNotify : 0;
    }
}

/// <summary>状态页用到的更新操作。默认实现见 <see cref="GitHubUpdater"/>，单测用假实现。</summary>
public interface IUpdater
{
    SemVer? InstalledVersion { get; }
    UpdateState LoadState();
    void SaveState(UpdateState state);
    Task<ReleaseInfo?> FetchLatestAsync(CancellationToken ct);
    Task<string> DownloadAsync(ReleaseInfo release, IProgress<double>? progress, CancellationToken ct);
    void LaunchInstaller(string msiPath);
    void OpenUrl(string url);
}

public sealed class GitHubUpdater : IUpdater
{
    private readonly Lazy<SemVer?> _installed = new(UpdateService.InstalledVersion);

    public SemVer? InstalledVersion => _installed.Value;
    public UpdateState LoadState() => UpdateService.LoadState(UpdateService.DefaultStatePath);
    public void SaveState(UpdateState state) => UpdateService.SaveState(UpdateService.DefaultStatePath, state);
    public Task<ReleaseInfo?> FetchLatestAsync(CancellationToken ct) => UpdateService.FetchLatestAsync(InstalledVersion, ct);
    public Task<string> DownloadAsync(ReleaseInfo release, IProgress<double>? progress, CancellationToken ct) =>
        UpdateService.DownloadAsync(release, InstalledVersion, progress, ct);
    public void LaunchInstaller(string msiPath) => UpdateService.LaunchInstaller(msiPath);
    public void OpenUrl(string url) => Process.Start(new ProcessStartInfo { FileName = url, UseShellExecute = true });
}
