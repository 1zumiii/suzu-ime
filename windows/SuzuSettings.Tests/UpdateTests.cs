using System.Text.Json;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

public class UpdateServiceTests
{
    // 与 GitHub Releases 接口返回的结构一致（字段删减）：多平台共用一个 Release，安装包名里带各端版本号
    private const string ReleasesJson = """
    [
      {"tag_name":"Suzu-ime-v1.3.0-rc1","name":"rc","draft":false,"prerelease":true,"html_url":"https://x/rc",
       "assets":[{"name":"suzu-windows-v0.1.30-preview-x64.msi","size":1,"digest":null,"browser_download_url":"https://x/rc.msi"}]},
      {"tag_name":"Suzu-ime-v1.2.2","name":"","draft":true,"prerelease":false,"html_url":"https://x/draft",
       "assets":[{"name":"suzu-windows-v0.1.29-preview-x64.msi","size":1,"browser_download_url":"https://x/d.msi"}]},
      {"tag_name":"Suzu-ime-v1.2.1","name":"Suzu IME v1.2.1","draft":false,"prerelease":false,
       "html_url":"https://github.com/1zumiii/suzu-ime/releases/tag/Suzu-ime-v1.2.1","body":" 说明 ",
       "assets":[
         {"name":"suzu-android-v1.2.1-arm64.apk","size":5,"browser_download_url":"https://x/a.apk"},
         {"name":"suzu-macos-v0.2.1-preview.pkg","size":5,"browser_download_url":"https://x/m.pkg"},
         {"name":"suzu-windows-v0.1.21-preview-x64.msi","size":77247428,
          "digest":"sha256:3a4aaa0b4a12cf73d0dfda07aeb1c739fc1a4f254b9802d8fd2aced2a470f2a1",
          "browser_download_url":"https://x/w121.msi"},
         {"name":"suzu-windows-v0.1.21-preview-x64.msi.sha256","size":90,"browser_download_url":"https://x/w121.sha"}
       ]},
      {"tag_name":"Suzu-ime-v1.2.0","name":"Suzu IME v1.2.0","draft":false,"prerelease":false,"html_url":"https://x/120",
       "assets":[{"name":"suzu-windows-v0.1.20-preview-x64.msi","size":1,"browser_download_url":"https://x/w120.msi"}]}
    ]
    """;

    [Theory]
    [InlineData("suzu-windows-v0.1.22-preview-x64.msi", "0.1.22")]
    [InlineData("0.1.22.0", "0.1.22")]
    [InlineData("Suzu-ime-v1.2", "1.2.0")]
    public void SemVer_parses_first_version(string raw, string expected)
    {
        Assert.Equal(expected, SemVer.Parse(raw)?.ToString());
    }

    [Fact]
    public void Selects_highest_stable_windows_msi()
    {
        ReleaseInfo? r = UpdateService.SelectLatestWindowsRelease(ReleasesJson);
        Assert.NotNull(r);
        Assert.Equal("0.1.21", r!.Version);
        Assert.Equal("suzu-windows-v0.1.21-preview-x64.msi", r.AssetName);
        Assert.Equal("https://x/w121.msi", r.AssetUrl);
        Assert.Equal(77247428, r.AssetSize);
        Assert.Equal("3a4aaa0b4a12cf73d0dfda07aeb1c739fc1a4f254b9802d8fd2aced2a470f2a1", r.AssetSha256);
        Assert.Equal("Suzu IME v1.2.1", r.Title);
        Assert.Equal("说明", r.Notes);
    }

    [Theory]
    [InlineData("https://github.com/1zumiii/suzu-ime/releases/tag/Suzu-ime-v1.9.0", "Suzu-ime-v1.9.0")]
    [InlineData("https://github.com/other/repo/releases/tag/v9.0.0", null)]
    [InlineData("https://github.com/1zumiii/suzu-ime/releases", null)]
    [InlineData("http://github.com/1zumiii/suzu-ime/releases/tag/Suzu-ime-v1.9.0", null)]
    [InlineData(null, null)]
    public void Reads_tag_from_latest_release_redirect(string? url, string? tag)
    {
        Assert.Equal(tag, UpdateService.TagOfReleaseUrl(url));
    }

    [Fact]
    public void Builds_fallback_release_from_tag_and_checksum_file()
    {
        string hex = string.Concat(Enumerable.Repeat("ab", 32));
        Assert.Equal(hex, UpdateService.Sha256FromChecksumFile(hex.ToUpperInvariant() + "  suzu-windows-v1.9.0-x64.exe\n"));
        Assert.Null(UpdateService.Sha256FromChecksumFile("not-a-hash  x.exe"));
        Assert.Null(UpdateService.Sha256FromChecksumFile(""));

        ReleaseInfo? r = UpdateService.FallbackRelease(
            "Suzu-ime-v1.9.0", "https://github.com/1zumiii/suzu-ime/releases/tag/Suzu-ime-v1.9.0", hex, 42);
        Assert.NotNull(r);
        Assert.Equal("1.9.0", r!.Version);
        Assert.Equal("suzu-windows-v1.9.0-x64.exe", r.AssetName);
        Assert.Equal("https://github.com/1zumiii/suzu-ime/releases/download/Suzu-ime-v1.9.0/suzu-windows-v1.9.0-x64.exe", r.AssetUrl);
        Assert.Equal(hex, r.AssetSha256);
        Assert.Equal(42, r.AssetSize);
        Assert.Equal("", r.Notes);
    }

    private static ReleaseInfo Rel(string v) =>
        new("t", v, "t", "", "https://x", $"suzu-windows-v{v}-preview-x64.msi", "https://x/a.msi", 1, null);

    [Fact]
    public void Prefers_the_exe_installer_and_newer_versions()
    {
        const string json = """
            [
              {"tag_name":"Suzu-ime-v1.3.1","name":"v1.3.1","draft":false,"prerelease":false,"html_url":"h","body":"",
               "assets":[
                 {"name":"suzu-windows-v0.1.29-preview-x64.exe.sha256","size":1,"browser_download_url":"https://x/s"},
                 {"name":"suzu-windows-v0.1.29-preview-x64.msi","size":1,"browser_download_url":"https://x/m"},
                 {"name":"suzu-windows-v0.1.29-preview-x64.exe","size":2,"browser_download_url":"https://x/e"}
               ]},
              {"tag_name":"Suzu-ime-v1.3.0","name":"v1.3.0","draft":false,"prerelease":false,"html_url":"h","body":"",
               "assets":[{"name":"suzu-windows-v0.1.28-preview-x64.msi","size":1,"browser_download_url":"https://x/o"}]}
            ]
            """;
        ReleaseInfo? r = UpdateService.SelectLatestWindowsRelease(json);
        Assert.Equal("0.1.29", r!.Version);
        Assert.Equal("suzu-windows-v0.1.29-preview-x64.exe", r.AssetName);
        Assert.Equal("https://x/e", r.AssetUrl);
    }

    [Fact]
    public void Throttling_rules()
    {
        var now = new DateTimeOffset(2026, 12, 7, 12, 0, 0, TimeSpan.Zero);
        var cur = new SemVer(0, 1, 22);
        Assert.True(UpdateService.ShouldAutoCheck(new UpdateState(), now));
        Assert.False(UpdateService.ShouldAutoCheck(new UpdateState { LastCheckedAt = now.AddHours(-5) }, now));
        Assert.True(UpdateService.ShouldAutoCheck(new UpdateState { LastCheckedAt = now.AddHours(-6) }, now));
        Assert.False(UpdateService.ShouldAutoCheck(new UpdateState { LastCheckedAt = now.AddMinutes(-30) }, now, UpdateService.SettingsLaunchCheckInterval));
        Assert.True(UpdateService.ShouldAutoCheck(new UpdateState { LastCheckedAt = now.AddHours(-1) }, now, UpdateService.SettingsLaunchCheckInterval));
        Assert.False(UpdateService.ShouldAutoCheck(new UpdateState { AutoCheckEnabled = false }, now));

        Assert.False(UpdateService.ShouldNotify(Rel("0.1.22"), cur, new UpdateState(), now));
        Assert.True(UpdateService.ShouldNotify(Rel("0.1.23"), cur, new UpdateState(), now));
        Assert.False(UpdateService.ShouldNotify(Rel("0.1.23"), cur, new UpdateState { SkippedVersion = "0.1.23" }, now));
        var notified = new UpdateState { LastNotifiedVersion = "0.1.23", LastNotifiedAt = now.AddDays(-2) };
        Assert.False(UpdateService.ShouldNotify(Rel("0.1.23"), cur, notified, now));
        Assert.True(UpdateService.ShouldNotify(Rel("0.1.24"), cur, notified, now));   // 新版本号不受旧版冷却限制
        Assert.True(UpdateService.ShouldNotify(Rel("0.1.23"), cur, notified with { LastNotifiedAt = now.AddDays(-3) }, now));
    }

    [Fact]
    public async Task Background_check_writes_state_and_notifies_once()
    {
        string dir = Path.Combine(Path.GetTempPath(), "suzu-update-test-" + Guid.NewGuid().ToString("N"));
        string path = Path.Combine(dir, "update_state.json");
        try
        {
            var now = new DateTimeOffset(2026, 12, 7, 12, 0, 0, TimeSpan.Zero);
            var cur = new SemVer(0, 1, 22);
            int fetches = 0;
            Func<SemVer?, CancellationToken, Task<ReleaseInfo?>> fetch = (_, _) =>
            {
                fetches++;
                return Task.FromResult<ReleaseInfo?>(Rel("0.1.23"));
            };

            Assert.Equal(0, await UpdateService.RunBackgroundCheckAsync(path, null, fetch, now));   // 没安装：不查
            Assert.Equal(0, fetches);
            Assert.Equal(UpdateService.ExitNotify, await UpdateService.RunBackgroundCheckAsync(path, cur, fetch, now));
            UpdateState s = UpdateService.LoadState(path);
            Assert.Equal("0.1.23", s.LastNotifiedVersion);
            Assert.Equal("0.1.23", s.CachedLatest?.Version);
            // 服务进程按这个字段名读版本号（update_check.cpp）
            Assert.Contains("\"lastNotifiedVersion\": \"0.1.23\"", File.ReadAllText(path));

            Assert.Equal(0, await UpdateService.RunBackgroundCheckAsync(path, cur, fetch, now.AddHours(4)));   // 未到 6 小时，不联网
            Assert.Equal(1, fetches);
            Assert.Equal(0, await UpdateService.RunBackgroundCheckAsync(path, cur, fetch, now.AddHours(6)));   // 查了，但 3 天内不再通知
            Assert.Equal(2, fetches);
            Assert.Equal(now.AddHours(6), UpdateService.LoadState(path).LastCheckedAt);
            Assert.Equal(UpdateService.ExitNotify, await UpdateService.RunBackgroundCheckAsync(path, cur, fetch, now.AddDays(3)));

            Func<SemVer?, CancellationToken, Task<ReleaseInfo?>> failing = (_, _) => throw new HttpRequestException("offline");
            Assert.Equal(1, await UpdateService.RunBackgroundCheckAsync(path, cur, failing, now.AddDays(30)));
        }
        finally
        {
            try { Directory.Delete(dir, true); } catch (IOException) { }
        }
    }
}

internal sealed class FakeUpdater : IUpdater
{
    public SemVer? InstalledVersion { get; set; } = new SemVer(0, 1, 22);
    public UpdateState State { get; set; } = new();
    public ReleaseInfo? Latest { get; set; }
    public string? Launched { get; private set; }
    public string? Opened { get; private set; }

    public UpdateState LoadState() => State;
    public void SaveState(UpdateState state) => State = state;
    public Task<ReleaseInfo?> FetchLatestAsync(CancellationToken ct) => Task.FromResult(Latest);

    public Task<string> DownloadAsync(ReleaseInfo release, IProgress<double>? progress, CancellationToken ct)
    {
        progress?.Report(1.0);
        return Task.FromResult(@"C:\dl\" + release.AssetName);
    }

    public void LaunchInstaller(string msiPath) => Launched = msiPath;
    public void OpenUrl(string url) => Opened = url;
}

internal sealed class NullLauncher : IFolderLauncher
{
    public bool TryOpenFolder(string? path) => true;
}

public class StatusUpdateViewModelTests
{
    private readonly RecordingFeedback _feedback = new();
    private readonly FakeUpdater _updater = new();

    private AboutViewModel Create() =>
        new(_feedback, new CountingBusy(), _updater);

    private static ReleaseInfo Rel(string v) =>
        new("t", v, "t", "", "https://x/notes", $"suzu-windows-v{v}-preview-x64.msi", "https://x/a.msi", 1, null);

    [Fact]
    public async Task Check_then_install_downloads_and_launches_msiexec()
    {
        AboutViewModel vm = Create();
        await vm.ActivateAsync(CancellationToken.None);
        Assert.Equal("0.1.22", vm.VersionText);
        Assert.False(vm.HasUpdate);

        _updater.Latest = Rel("0.1.23");
        await vm.CheckUpdateCommand.ExecuteAsync(null);
        Assert.True(vm.HasUpdate);
        Assert.True(vm.CanInstall);
        Assert.NotNull(_updater.State.LastCheckedAt);

        await vm.InstallUpdateCommand.ExecuteAsync(null);
        Assert.Equal(@"C:\dl\suzu-windows-v0.1.23-preview-x64.msi", _updater.Launched);
        Assert.False(vm.IsDownloading);

        vm.OpenReleaseNotesCommand.Execute(null);
        Assert.Equal("https://x/notes", _updater.Opened);
    }

    [Fact]
    public async Task Skip_hides_update_and_manual_check_clears_skip()
    {
        _updater.State = new UpdateState { CachedLatest = Rel("0.1.23") };
        AboutViewModel vm = Create();
        await vm.ActivateAsync(CancellationToken.None);
        Assert.True(vm.HasUpdate);

        vm.SkipUpdateCommand.Execute(null);
        Assert.False(vm.HasUpdate);
        Assert.Equal("0.1.23", _updater.State.SkippedVersion);

        _updater.Latest = Rel("0.1.23");
        await vm.CheckUpdateCommand.ExecuteAsync(null);
        Assert.True(vm.HasUpdate);
        Assert.Null(_updater.State.SkippedVersion);
    }

    [Fact]
    public async Task Up_to_date_and_auto_check_toggle_saved()
    {
        AboutViewModel vm = Create();
        await vm.ActivateAsync(CancellationToken.None);
        _updater.Latest = Rel("0.1.22");
        await vm.CheckUpdateCommand.ExecuteAsync(null);
        Assert.False(vm.HasUpdate);
        Assert.StartsWith("已是最新版本", _feedback.Last.Title);

        vm.AutoCheck = false;
        Assert.False(_updater.State.AutoCheckEnabled);
    }

    [Fact]
    public async Task Not_installed_disables_updates()
    {
        _updater.InstalledVersion = null;
        _updater.State = new UpdateState { CachedLatest = Rel("0.1.23") };
        AboutViewModel vm = Create();
        await vm.ActivateAsync(CancellationToken.None);
        Assert.False(vm.CanUpdate);
        Assert.False(vm.HasUpdate);
    }
}

public class ShortcutsPageFilterTests
{
    [Fact]
    public async Task Only_and_exclude_group_split_fields_between_pages()
    {
        var service = new FakeSettingsService
        {
            Settings = (new List<SettingFieldMeta>
            {
                new("候选", "a", "bool", 0, 1, 1, "A", "", true),
                new("快捷键", "key_binder/drop_cand", "key", 0, 0, 0, "删词", "", true, DefaultText: "Control+d"),
                new("输入工具", "suzu_tools/date", "bool", 0, 1, 1, "日期与时间", "", true, Default: 1, Keys: new[] { "rq", "sj" }),
                new("AI", "c", "int", 0, 5, 1, "C", "", false),
            }, new Dictionary<string, JsonElement>()),
        };
        var feedback = new RecordingFeedback();
        var busy = new CountingBusy();
        var status = new FakeStatusSource();

        var features = new DynamicSettingsViewModel(service, feedback, busy, status, safeOnly: true, excludeGroups: new[] { "快捷键", "输入工具" });
        await features.ActivateAsync(CancellationToken.None);
        Assert.Equal(new[] { "a" }, features.Fields.Select(f => f.Path));
        Assert.False(features.HasReference);

        var shortcuts = new DynamicSettingsViewModel(service, feedback, busy, status, safeOnly: true, onlyGroups: new[] { "快捷键", "输入工具" })
        {
            ReferenceGroups = ShortcutReference.Groups,
        };
        await shortcuts.ActivateAsync(CancellationToken.None);
        Assert.Equal(2, shortcuts.Fields.Count);
        Assert.IsType<KeyFieldViewModel>(shortcuts.Fields[0]);
        Assert.Equal("rq  sj", Assert.IsType<BoolFieldViewModel>(shortcuts.Fields[1]).Keys);
        Assert.False(shortcuts.Fields[0].HasKeys);
        Assert.True(shortcuts.HasReference);
        Assert.Equal(2, shortcuts.ReferenceGroups.Count);
    }
}

public class ShellUpdateBadgeTests
{
    [Fact]
    public async Task Badge_follows_state_and_open_check_runs_when_due()
    {
        var updater = new FakeUpdater
        {
            Latest = new ReleaseInfo("t", "0.1.23", "t", "", "h", "suzu-windows-v0.1.23-preview-x64.msi", "u", 1, null),
        };
        var shell = new ShellViewModel(new FakeSettingsService()) { Updater = updater };
        shell.RefreshUpdateBadge();
        Assert.False(shell.HasUpdateBadge);

        await shell.CheckUpdateIfDueAsync();
        Assert.True(shell.HasUpdateBadge);
        Assert.Equal("0.1.23", shell.UpdateBadgeVersion);
        Assert.NotNull(updater.State.LastCheckedAt);

        // 一天内再打开不联网
        updater.Latest = null;
        await shell.CheckUpdateIfDueAsync();
        Assert.Equal("0.1.23", updater.State.CachedLatest?.Version);

        updater.State = updater.State with { SkippedVersion = "0.1.23" };
        shell.RefreshUpdateBadge();
        Assert.False(shell.HasUpdateBadge);
    }
}
