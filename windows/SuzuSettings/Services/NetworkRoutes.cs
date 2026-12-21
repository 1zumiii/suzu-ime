using System.Diagnostics;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace SuzuSettings.Services;

/// <summary>Suzu 外部资源涉及的五个站点/镜像节点。</summary>
public enum RouteEndpoint
{
    GitHub,
    Cloudflare,
    EdgeOne,
    HuggingFace,
    HfMirror,
}

/// <summary>资源与更新线路偏好（软件更新、词库、语法模型、在线画廊）。</summary>
public enum ResourceRoutePreference
{
    Auto,
    GitHub,
    Cloudflare,
    EdgeOne,
}

/// <summary>模型下载线路偏好（通用模型、Pleroma 模型）。</summary>
public enum ModelRoutePreference
{
    Auto,
    HuggingFace,
    HfMirror,
    Cloudflare,
    EdgeOne,
}

public enum RouteProbeKind
{
    Unknown,
    Probing,
    Reachable,
    Unreachable,
}

public readonly record struct RouteProbeStatus(RouteProbeKind Kind, int LatencyMs = 0)
{
    public static readonly RouteProbeStatus Unknown = new(RouteProbeKind.Unknown);
    public static readonly RouteProbeStatus Probing = new(RouteProbeKind.Probing);
    public static readonly RouteProbeStatus Unreachable = new(RouteProbeKind.Unreachable);

    public static RouteProbeStatus Reachable(int latencyMs) => new(RouteProbeKind.Reachable, Math.Max(1, latencyMs));

    public bool IsReachable => Kind == RouteProbeKind.Reachable;
}

public sealed record NetworkRouteConfig
{
    public ResourceRoutePreference ResourceRoute { get; init; } = ResourceRoutePreference.Auto;
    public ModelRoutePreference ModelRoute { get; init; } = ModelRoutePreference.Auto;
}

public sealed record NetworkRouteSnapshot(
    NetworkRouteConfig Config,
    IReadOnlyDictionary<RouteEndpoint, RouteProbeStatus> Statuses,
    DateTimeOffset? LastProbedAt,
    bool IsProbing)
{
    public static readonly RouteEndpoint[] AllEndpoints =
    {
        RouteEndpoint.GitHub,
        RouteEndpoint.Cloudflare,
        RouteEndpoint.EdgeOne,
        RouteEndpoint.HuggingFace,
        RouteEndpoint.HfMirror,
    };

    public static NetworkRouteSnapshot Initial() => new(
        new NetworkRouteConfig(),
        AllEndpoints.ToDictionary(e => e, _ => RouteProbeStatus.Unknown),
        null,
        false);

    public RouteProbeStatus StatusOf(RouteEndpoint endpoint) =>
        Statuses.TryGetValue(endpoint, out RouteProbeStatus status) ? status : RouteProbeStatus.Unknown;

    /// <summary>两个 Suzu 镜像节点（Cloudflare / EdgeOne）的先后顺序。</summary>
    public RouteEndpoint[] OrderedMirrorEndpoints(RouteEndpoint? preferred = null)
    {
        RouteEndpoint? manual = preferred ?? Config.ResourceRoute switch
        {
            ResourceRoutePreference.EdgeOne => RouteEndpoint.EdgeOne,
            ResourceRoutePreference.Cloudflare => RouteEndpoint.Cloudflare,
            _ => null,
        };
        if (manual == RouteEndpoint.EdgeOne) return new[] { RouteEndpoint.EdgeOne, RouteEndpoint.Cloudflare };
        if (manual == RouteEndpoint.Cloudflare) return new[] { RouteEndpoint.Cloudflare, RouteEndpoint.EdgeOne };

        RouteProbeStatus cf = StatusOf(RouteEndpoint.Cloudflare);
        RouteProbeStatus eo = StatusOf(RouteEndpoint.EdgeOne);
        if (cf.Kind == RouteProbeKind.Unreachable && eo.IsReachable)
            return new[] { RouteEndpoint.EdgeOne, RouteEndpoint.Cloudflare };
        if (cf.IsReachable && eo.IsReachable && eo.LatencyMs + 40 < cf.LatencyMs)
            return new[] { RouteEndpoint.EdgeOne, RouteEndpoint.Cloudflare };
        return new[] { RouteEndpoint.Cloudflare, RouteEndpoint.EdgeOne };
    }

    /// <summary>资源与更新（GitHub / Cloudflare / EdgeOne）的有序尝试队列。</summary>
    public RouteEndpoint[] OrderedResourceEndpoints()
    {
        RouteEndpoint[] mirrors = OrderedMirrorEndpoints();
        return Config.ResourceRoute switch
        {
            ResourceRoutePreference.GitHub => new[] { RouteEndpoint.GitHub, mirrors[0], mirrors[1] },
            ResourceRoutePreference.Cloudflare => new[] { RouteEndpoint.Cloudflare, RouteEndpoint.EdgeOne, RouteEndpoint.GitHub },
            ResourceRoutePreference.EdgeOne => new[] { RouteEndpoint.EdgeOne, RouteEndpoint.Cloudflare, RouteEndpoint.GitHub },
            _ => StatusOf(RouteEndpoint.GitHub).Kind == RouteProbeKind.Unreachable && mirrors.Any(m => StatusOf(m).IsReachable)
                ? new[] { mirrors[0], mirrors[1], RouteEndpoint.GitHub }
                : new[] { RouteEndpoint.GitHub, mirrors[0], mirrors[1] },
        };
    }

    /// <summary>模型下载（Hugging Face / HF-Mirror / Cloudflare / EdgeOne）的有序尝试队列。</summary>
    public RouteEndpoint[] OrderedModelEndpoints()
    {
        RouteEndpoint[] mirrors = OrderedMirrorEndpoints();
        switch (Config.ModelRoute)
        {
            case ModelRoutePreference.HuggingFace:
                return new[] { RouteEndpoint.HuggingFace, RouteEndpoint.HfMirror, mirrors[0], mirrors[1] };
            case ModelRoutePreference.HfMirror:
                return new[] { RouteEndpoint.HfMirror, mirrors[0], mirrors[1], RouteEndpoint.HuggingFace };
            case ModelRoutePreference.Cloudflare:
                return new[] { RouteEndpoint.Cloudflare, RouteEndpoint.EdgeOne, RouteEndpoint.HfMirror, RouteEndpoint.HuggingFace };
            case ModelRoutePreference.EdgeOne:
                return new[] { RouteEndpoint.EdgeOne, RouteEndpoint.Cloudflare, RouteEndpoint.HfMirror, RouteEndpoint.HuggingFace };
            default:
            {
                RouteProbeStatus hf = StatusOf(RouteEndpoint.HuggingFace);
                RouteProbeStatus hfm = StatusOf(RouteEndpoint.HfMirror);
                if (hf.Kind == RouteProbeKind.Unreachable)
                {
                    if (hfm.Kind == RouteProbeKind.Unreachable && mirrors.Any(m => StatusOf(m).IsReachable))
                        return new[] { mirrors[0], mirrors[1], RouteEndpoint.HfMirror, RouteEndpoint.HuggingFace };
                    return new[] { RouteEndpoint.HfMirror, mirrors[0], mirrors[1], RouteEndpoint.HuggingFace };
                }
                if (hfm.Kind == RouteProbeKind.Unreachable)
                    return new[] { RouteEndpoint.HuggingFace, mirrors[0], mirrors[1], RouteEndpoint.HfMirror };
                return new[] { RouteEndpoint.HuggingFace, RouteEndpoint.HfMirror, mirrors[0], mirrors[1] };
            }
        }
    }

    public RouteEndpoint EffectiveResourceEndpoint => OrderedResourceEndpoints()[0];
    public RouteEndpoint EffectiveModelEndpoint => OrderedModelEndpoints()[0];
    public bool PrefersMirrorForResources => EffectiveResourceEndpoint != RouteEndpoint.GitHub;
}

/// <summary>应用级网络线路探测与路由中心（线程安全，供所有下载/更新服务与诊断页共用）。</summary>
public sealed class NetworkRoutes
{
    public static NetworkRoutes Shared { get; } = new();

    public event Action? Changed;

    private static readonly JsonSerializerOptions JsonOptions = new()
    {
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
        WriteIndented = true,
        Converters = { new JsonStringEnumConverter(JsonNamingPolicy.CamelCase) },
    };

    private readonly object _gate = new();
    private NetworkRouteSnapshot _snapshot = NetworkRouteSnapshot.Initial();
    private string? _configPath;
    private Task? _probeTask;

    public NetworkRouteSnapshot Snapshot
    {
        get { lock (_gate) return _snapshot; }
    }

    public static string DefaultConfigPath => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
        "Suzu", "state", "network_routes.json");

    public static string DisplayName(RouteEndpoint endpoint) => endpoint switch
    {
        RouteEndpoint.GitHub => "GitHub",
        RouteEndpoint.Cloudflare => "Cloudflare 镜像",
        RouteEndpoint.EdgeOne => "EdgeOne 镜像",
        RouteEndpoint.HuggingFace => "Hugging Face",
        RouteEndpoint.HfMirror => "HF-Mirror",
        _ => endpoint.ToString(),
    };

    public static string Host(RouteEndpoint endpoint) => endpoint switch
    {
        RouteEndpoint.GitHub => "github.com",
        RouteEndpoint.Cloudflare => "download.suzu-ime.com",
        RouteEndpoint.EdgeOne => "mirror.suzu-ime.com",
        RouteEndpoint.HuggingFace => "huggingface.co",
        RouteEndpoint.HfMirror => "hf-mirror.com",
        _ => "",
    };

    public static string ProbeUrl(RouteEndpoint endpoint) => endpoint switch
    {
        RouteEndpoint.GitHub => "https://github.com/1zumiii/suzu-ime/releases/latest",
        RouteEndpoint.Cloudflare => "https://download.suzu-ime.com/latest.json",
        RouteEndpoint.EdgeOne => "https://mirror.suzu-ime.com/latest.json",
        RouteEndpoint.HuggingFace => "https://huggingface.co/",
        RouteEndpoint.HfMirror => "https://hf-mirror.com/",
        _ => "",
    };

    public void BindDefault() => Bind(DefaultConfigPath);

    public void Bind(string configPath)
    {
        NetworkRouteConfig loaded = LoadConfig(configPath);
        lock (_gate)
        {
            _configPath = configPath;
            _snapshot = _snapshot with { Config = loaded };
        }
        NotifyChanged();
    }

    public void SetResourceRoute(ResourceRoutePreference pref)
    {
        string? path;
        NetworkRouteConfig cfg;
        lock (_gate)
        {
            cfg = _snapshot.Config with { ResourceRoute = pref };
            _snapshot = _snapshot with { Config = cfg };
            path = _configPath;
        }
        if (path != null) SaveConfig(path, cfg);
        NotifyChanged();
    }

    public void SetModelRoute(ModelRoutePreference pref)
    {
        string? path;
        NetworkRouteConfig cfg;
        lock (_gate)
        {
            cfg = _snapshot.Config with { ModelRoute = pref };
            _snapshot = _snapshot with { Config = cfg };
            path = _configPath;
        }
        if (path != null) SaveConfig(path, cfg);
        NotifyChanged();
    }

    internal void ApplyForTesting(NetworkRouteConfig? config = null, IReadOnlyDictionary<RouteEndpoint, RouteProbeStatus>? statuses = null)
    {
        lock (_gate)
        {
            Dictionary<RouteEndpoint, RouteProbeStatus> merged = new(_snapshot.Statuses);
            if (statuses != null)
            {
                foreach (var (k, v) in statuses) merged[k] = v;
            }
            _snapshot = _snapshot with
            {
                Config = config ?? _snapshot.Config,
                Statuses = merged,
            };
        }
        NotifyChanged();
    }

    internal void ResetForTesting()
    {
        lock (_gate)
        {
            _configPath = null;
            _probeTask = null;
            _snapshot = NetworkRouteSnapshot.Initial();
        }
        NotifyChanged();
    }

    // ---------------------------------------------------------------- 路由解析

    public string[] OrderedMirrorBases(RouteEndpoint? preferred = null) =>
        Snapshot.OrderedMirrorEndpoints(preferred)
            .Select(e => e == RouteEndpoint.EdgeOne ? ReleaseMirror.BackupBase : ReleaseMirror.Base)
            .ToArray();

    public string[] OrderedResourceUrls(string githubUrl, string mirrorUrl)
    {
        var list = new List<string>(3);
        foreach (RouteEndpoint endpoint in Snapshot.OrderedResourceEndpoints())
        {
            switch (endpoint)
            {
                case RouteEndpoint.GitHub:
                    list.Add(githubUrl);
                    break;
                case RouteEndpoint.Cloudflare:
                    list.Add(ReplaceMirrorBase(mirrorUrl, ReleaseMirror.Base));
                    break;
                case RouteEndpoint.EdgeOne:
                    list.Add(ReplaceMirrorBase(mirrorUrl, ReleaseMirror.BackupBase));
                    break;
            }
        }
        return list.ToArray();
    }

    public List<(string Model, string Vocab)> OrderedModelPairs(
        string repo, string revision, string modelFile, string vocabFile,
        string? modelSha256, string? vocabSha256)
    {
        bool hasSha = !string.IsNullOrEmpty(modelSha256) && !string.IsNullOrEmpty(vocabSha256);
        string? modelBlob = hasSha ? ReleaseMirror.BlobUrl(modelSha256!) : null;
        string? vocabBlob = hasSha ? ReleaseMirror.BlobUrl(vocabSha256!) : null;
        var list = new List<(string Model, string Vocab)>(4);
        foreach (RouteEndpoint endpoint in Snapshot.OrderedModelEndpoints())
        {
            switch (endpoint)
            {
                case RouteEndpoint.HuggingFace:
                    list.Add(($"https://huggingface.co/{repo}/resolve/{revision}/{modelFile}",
                              $"https://huggingface.co/{repo}/resolve/{revision}/{vocabFile}"));
                    break;
                case RouteEndpoint.HfMirror:
                    list.Add(($"https://hf-mirror.com/{repo}/resolve/{revision}/{modelFile}",
                              $"https://hf-mirror.com/{repo}/resolve/{revision}/{vocabFile}"));
                    break;
                case RouteEndpoint.Cloudflare when modelBlob != null && vocabBlob != null:
                    list.Add((ReplaceMirrorBase(modelBlob, ReleaseMirror.Base),
                              ReplaceMirrorBase(vocabBlob, ReleaseMirror.Base)));
                    break;
                case RouteEndpoint.EdgeOne when modelBlob != null && vocabBlob != null:
                    list.Add((ReplaceMirrorBase(modelBlob, ReleaseMirror.BackupBase),
                              ReplaceMirrorBase(vocabBlob, ReleaseMirror.BackupBase)));
                    break;
            }
        }
        return list;
    }

    public static string ReplaceMirrorBase(string mirrorUrl, string targetBase)
    {
        if (mirrorUrl.StartsWith(ReleaseMirror.Base, StringComparison.Ordinal))
            return targetBase + mirrorUrl[ReleaseMirror.Base.Length..];
        if (mirrorUrl.StartsWith(ReleaseMirror.BackupBase, StringComparison.Ordinal))
            return targetBase + mirrorUrl[ReleaseMirror.BackupBase.Length..];
        return mirrorUrl;
    }

    // ---------------------------------------------------------------- 应用级并发探测

    public Task ProbeIfNeededAsync(TimeSpan? maxAge = null)
    {
        TimeSpan age = maxAge ?? TimeSpan.FromMinutes(10);
        lock (_gate)
        {
            if (_probeTask != null) return _probeTask;
            if (_snapshot.LastProbedAt is { } last && DateTimeOffset.UtcNow - last < age)
                return Task.CompletedTask;
        }
        return ProbeAllAsync();
    }

    public Task ProbeAllAsync(TimeSpan? timeout = null)
    {
        Task task;
        lock (_gate)
        {
            if (_probeTask != null) return _probeTask;
            Dictionary<RouteEndpoint, RouteProbeStatus> probing =
                NetworkRouteSnapshot.AllEndpoints.ToDictionary(e => e, _ => RouteProbeStatus.Probing);
            _snapshot = _snapshot with { Statuses = probing, IsProbing = true };
            task = Task.Run(() => RunProbesAsync(timeout ?? TimeSpan.FromMilliseconds(3500)));
            _probeTask = task;
        }
        NotifyChanged();
        return task;
    }

    private async Task RunProbesAsync(TimeSpan timeout)
    {
        using var handler = new HttpClientHandler { AllowAutoRedirect = false };
        using var http = new HttpClient(handler) { Timeout = timeout };
        string ver = UpdateService.InstalledVersion()?.ToString() ?? "0.0.0";
        http.DefaultRequestHeaders.UserAgent.ParseAdd($"Suzu-Windows/{ver}");

        Task[] tasks = NetworkRouteSnapshot.AllEndpoints.Select(async endpoint =>
        {
            RouteProbeStatus status = await ProbeOneAsync(http, endpoint, timeout);
            lock (_gate)
            {
                Dictionary<RouteEndpoint, RouteProbeStatus> next = new(_snapshot.Statuses)
                {
                    [endpoint] = status,
                };
                _snapshot = _snapshot with { Statuses = next };
            }
            NotifyChanged();
        }).ToArray();

        await Task.WhenAll(tasks);

        lock (_gate)
        {
            _snapshot = _snapshot with { IsProbing = false, LastProbedAt = DateTimeOffset.UtcNow };
            _probeTask = null;
        }
        NotifyChanged();
    }

    private static async Task<RouteProbeStatus> ProbeOneAsync(HttpClient http, RouteEndpoint endpoint, TimeSpan timeout)
    {
        using var cts = new CancellationTokenSource(timeout);
        var sw = Stopwatch.StartNew();
        try
        {
            using var req = new HttpRequestMessage(HttpMethod.Head, ProbeUrl(endpoint));
            using HttpResponseMessage resp = await http.SendAsync(req, HttpCompletionOption.ResponseHeadersRead, cts.Token);
            int code = (int)resp.StatusCode;
            if (code >= 200 && code < 400)
                return RouteProbeStatus.Reachable((int)Math.Max(1, sw.ElapsedMilliseconds));
            return RouteProbeStatus.Unreachable;
        }
        catch (Exception ex) when (ex is HttpRequestException or TaskCanceledException or IOException)
        {
            return RouteProbeStatus.Unreachable;
        }
    }

    private void NotifyChanged() => Changed?.Invoke();

    private static NetworkRouteConfig LoadConfig(string path)
    {
        try
        {
            if (File.Exists(path))
                return JsonSerializer.Deserialize<NetworkRouteConfig>(File.ReadAllText(path), JsonOptions) ?? new NetworkRouteConfig();
        }
        catch (Exception ex) when (ex is IOException or JsonException or UnauthorizedAccessException)
        {
        }
        return new NetworkRouteConfig();
    }

    private static void SaveConfig(string path, NetworkRouteConfig config)
    {
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(path)!);
            string tmp = path + ".tmp";
            File.WriteAllText(tmp, JsonSerializer.Serialize(config, JsonOptions), new UTF8Encoding(false));
            File.Move(tmp, path, overwrite: true);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
        }
    }
}
