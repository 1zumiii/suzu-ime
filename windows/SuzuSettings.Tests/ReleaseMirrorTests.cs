using SuzuSettings.Services;
using Xunit;

namespace SuzuSettings.Tests;

public class ReleaseMirrorTests
{
    private static readonly string Hex = string.Concat(Enumerable.Repeat("c3", 32));

    private static string Manifest(string version = "v2.1.0", string name = "suzu-windows-v2.1.0-x64.exe", string? sha = null) =>
        "{\"version\":\"" + version + "\",\"files\":{\"mirror-macos\":{\"name\":\"suzu-macos-" + version + ".pkg\",\"sha256\":\"" + Hex +
        "\"},\"mirror-windows\":{\"name\":\"" + name + "\",\"sha256\":\"" + (sha ?? Hex) + "\"}}}";

    [Fact]
    public void ParsesWindowsPackageFromMirrorManifest()
    {
        ReleaseInfo? r = ReleaseMirror.Parse(Manifest(sha: Hex.ToUpperInvariant()));
        Assert.NotNull(r);
        Assert.Equal("2.1.0", r!.Version);
        Assert.Equal("suzu-windows-v2.1.0-x64.exe", r.AssetName);
        Assert.Equal("https://download.suzu-ime.com/suzu-windows-v2.1.0-x64.exe", r.AssetUrl);
        Assert.Equal(Hex, r.AssetSha256);
        Assert.Equal("https://github.com/1zumiii/suzu-ime/releases/tag/Suzu-ime-v2.1.0", r.HtmlUrl);
    }

    [Fact]
    public void CarriesTitleAndNotesWhenTheManifestHasThem()
    {
        Assert.Equal("", ReleaseMirror.Parse(Manifest())!.Notes);
        string withNotes = Manifest().Replace("{\"version\":\"v2.1.0\",", "{\"version\":\"v2.1.0\",\"title\":\"Suzu 2.1\",\"notes\":\"## 新功能\\n- 镜像\",");
        ReleaseInfo r = ReleaseMirror.Parse(withNotes)!;
        Assert.Equal("Suzu 2.1", r.Title);
        Assert.Equal("## 新功能\n- 镜像", r.Notes);
    }

    [Theory]
    [InlineData("v2.1.0", "suzu-windows-v2.0.0-x64.exe", null)]
    [InlineData("v2.1.0", "../evil.exe", null)]
    [InlineData("v2.1.0", "suzu-windows-v2.1.0-x64.exe", "abc")]
    [InlineData("2.1.0", "suzu-windows-v2.1.0-x64.exe", null)]
    public void RejectsManifestsOutsideTheNamingRule(string version, string name, string? sha) =>
        Assert.Null(ReleaseMirror.Parse(Manifest(version, name, sha)));

    [Fact]
    public void MapsHashesAndCatalogsToMirrorAddresses()
    {
        Assert.Equal("https://download.suzu-ime.com/blob/" + Hex, ReleaseMirror.BlobUrl(Hex.ToUpperInvariant()));
        Assert.Equal("https://download.suzu-ime.com/catalog/dicts.json", ReleaseMirror.CatalogUrl("dicts.json"));
        Assert.Equal(new[] { "https://download.suzu-ime.com/blob/" + Hex, "https://mirror.suzu-ime.com/blob/" + Hex },
            ReleaseMirror.Alternates(ReleaseMirror.BlobUrl(Hex)));
        Assert.Equal(new[] { "https://github.com/x" }, ReleaseMirror.Alternates("https://github.com/x"));
    }

    private static Func<CancellationToken, Task<string>> Hang(List<string> started, string name) => async c =>
    {
        lock (started) started.Add(name);
        await Task.Delay(Timeout.Infinite, c);
        return name;
    };

    private static Func<CancellationToken, Task<string>> Ok(List<string> started, string name) => c =>
    {
        lock (started) started.Add(name);
        return Task.FromResult(name);
    };

    private static Func<CancellationToken, Task<string>> Fail(List<string> started, string name) => c =>
    {
        lock (started) started.Add(name);
        return Task.FromException<string>(new HttpRequestException(name + " down"));
    };

    [Fact]
    public async Task HedgedRequestsKeepGitHubFirstAndOnlyCallMirrorsWhenNeeded()
    {
        TimeSpan saved = ReleaseMirror.HedgeDelay;
        ReleaseMirror.HedgeDelay = TimeSpan.FromMilliseconds(300);
        try
        {
            // GitHub 正常：镜像收不到请求
            var started = new List<string>();
            Assert.Equal("github", await ReleaseMirror.HedgedAsync(new[] { Ok(started, "github"), Ok(started, "cf") }, CancellationToken.None));
            Assert.Equal(new[] { "github" }, started);

            // GitHub 卡住：隔一会儿加发镜像，镜像胜出
            started = new List<string>();
            var watch = System.Diagnostics.Stopwatch.StartNew();
            Assert.Equal("cf", await ReleaseMirror.HedgedAsync(new[] { Hang(started, "github"), Ok(started, "cf"), Ok(started, "eo") }, CancellationToken.None));
            Assert.True(watch.Elapsed >= TimeSpan.FromMilliseconds(250));
            Assert.Equal(new[] { "github", "cf" }, started);

            // GitHub 立刻失败：不等间隔，马上发下一路
            started = new List<string>();
            watch.Restart();
            Assert.Equal("cf", await ReleaseMirror.HedgedAsync(new[] { Fail(started, "github"), Ok(started, "cf") }, CancellationToken.None));
            Assert.True(watch.Elapsed < TimeSpan.FromMilliseconds(200));

            // 都失败：报第一路（GitHub）的错误
            started = new List<string>();
            var ex = await Assert.ThrowsAsync<HttpRequestException>(() =>
                ReleaseMirror.HedgedAsync(new[] { Fail(started, "github"), Fail(started, "cf"), Fail(started, "eo") }, CancellationToken.None));
            Assert.Equal("github down", ex.Message);
            Assert.Equal(3, started.Count);
        }
        finally
        {
            ReleaseMirror.HedgeDelay = saved;
        }
    }

    [Fact]
    public async Task FirstOfTriesTheNextLineAfterAFailure()
    {
        string got = await ReleaseMirror.FirstOfAsync(new[] { "a", "b" },
            url => url == "a" ? Task.FromException<string>(new HttpRequestException("down")) : Task.FromResult(url), CancellationToken.None);
        Assert.Equal("b", got);
        await Assert.ThrowsAsync<HttpRequestException>(() => ReleaseMirror.FirstOfAsync(new[] { "a" },
            _ => Task.FromException<string>(new HttpRequestException("down")), CancellationToken.None));
    }

    [Fact]
    public void NetworkRoutesSwitchAutomaticallyAndRespectManualPreference()
    {
        try
        {
            NetworkRoutes.Shared.ResetForTesting();
            // 自动模式：GitHub 不通切 Cloudflare，Cloudflare 也不通切 EdgeOne
            var downGitHub = new Dictionary<RouteEndpoint, RouteProbeStatus>
            {
                [RouteEndpoint.GitHub] = RouteProbeStatus.Unreachable,
                [RouteEndpoint.Cloudflare] = RouteProbeStatus.Reachable(90),
                [RouteEndpoint.EdgeOne] = RouteProbeStatus.Reachable(110),
                [RouteEndpoint.HuggingFace] = RouteProbeStatus.Unreachable,
                [RouteEndpoint.HfMirror] = RouteProbeStatus.Reachable(85),
            };
            NetworkRoutes.Shared.ApplyForTesting(new NetworkRouteConfig(), downGitHub);
            NetworkRouteSnapshot snap = NetworkRoutes.Shared.Snapshot;
            Assert.Equal(new[] { RouteEndpoint.Cloudflare, RouteEndpoint.EdgeOne, RouteEndpoint.GitHub }, snap.OrderedResourceEndpoints());
            Assert.True(snap.PrefersMirrorForResources);
            Assert.Equal(RouteEndpoint.HfMirror, snap.OrderedModelEndpoints()[0]);

            // 手动指定 EdgeOne 与 Cloudflare 模型线路
            NetworkRoutes.Shared.ApplyForTesting(
                new NetworkRouteConfig { ResourceRoute = ResourceRoutePreference.EdgeOne, ModelRoute = ModelRoutePreference.Cloudflare },
                new Dictionary<RouteEndpoint, RouteProbeStatus>
                {
                    [RouteEndpoint.GitHub] = RouteProbeStatus.Reachable(50),
                    [RouteEndpoint.HuggingFace] = RouteProbeStatus.Reachable(50),
                });
            Assert.Equal("https://mirror.suzu-ime.com/blob/" + Hex, ReleaseMirror.Alternates(ReleaseMirror.BlobUrl(Hex))[0]);
            var pairs = NetworkRoutes.Shared.OrderedModelPairs("IzumiThe3rd/Suzu-UER6-PG200", new string('0', 40), "suzu.gguf", "suzu.vocab.txt", Hex, Hex);
            Assert.StartsWith("https://download.suzu-ime.com/blob/", pairs[0].Model);
            Assert.Equal(4, pairs.Count);
        }
        finally
        {
            NetworkRoutes.Shared.ResetForTesting();
        }
    }

    [Theory]
    [InlineData("{}")]
    [InlineData("[]")]
    [InlineData("not json")]
    public void RejectsMalformedManifests(string json) => Assert.Null(ReleaseMirror.Parse(json));
}
