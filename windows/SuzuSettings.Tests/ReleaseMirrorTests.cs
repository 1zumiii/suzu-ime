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

    [Fact]
    public async Task FirstOfTriesTheNextLineAfterAFailure()
    {
        string got = await ReleaseMirror.FirstOfAsync(new[] { "a", "b" },
            url => url == "a" ? Task.FromException<string>(new HttpRequestException("down")) : Task.FromResult(url), CancellationToken.None);
        Assert.Equal("b", got);
        await Assert.ThrowsAsync<HttpRequestException>(() => ReleaseMirror.FirstOfAsync(new[] { "a" },
            _ => Task.FromException<string>(new HttpRequestException("down")), CancellationToken.None));
    }

    [Theory]
    [InlineData("{}")]
    [InlineData("[]")]
    [InlineData("not json")]
    public void RejectsMalformedManifests(string json) => Assert.Null(ReleaseMirror.Parse(json));
}
