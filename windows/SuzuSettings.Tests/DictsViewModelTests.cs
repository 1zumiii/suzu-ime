using System.Text.Json;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

internal sealed class FakeDictService : IDictService
{
    public List<DictAddon> Addons { get; set; } = new();
    public string ListJson { get; set; } = "{\"dicts\":[],\"build\":{\"state\":\"ok\",\"last\":\"\",\"message\":\"\",\"time\":0,\"active_entries\":0,\"next_entries\":0,\"compose_error\":\"\"}}";
    public DictReply PreviewReply { get; set; } = new(true, "{}", null, 0);
    public DictReply CommitReply { get; set; } = new(true, "{}", null, 0);
    public DictReply UpdateReply { get; set; } = new(true, "{}", null, 0);
    public DictReply EntriesReply { get; set; } = new(true, "{\"entries\":[],\"matched\":0}", null, 0);
    public DictReply SetReadingReply { get; set; } = new(true, "{}", null, 0);
    public List<(string Id, string Changes)> Updates { get; } = new();
    public List<(string Token, string Options)> Commits { get; } = new();
    public List<string> Previews { get; } = new();

    public Task<List<DictAddon>> CatalogAsync() => Task.FromResult(Addons);
    public Task<DictReply> ListAsync() => Task.FromResult(new DictReply(true, ListJson, null, 0));
    public Task<DictReply> PreviewAsync(string path)
    {
        Previews.Add(path);
        return Task.FromResult(PreviewReply);
    }
    public Task<DictReply> CommitAsync(string token, string optionsJson)
    {
        Commits.Add((token, optionsJson));
        return Task.FromResult(CommitReply);
    }
    public Task<DictReply> UpdateAsync(string id, string changesJson)
    {
        Updates.Add((id, changesJson));
        return Task.FromResult(UpdateReply);
    }
    public Task<DictReply> EntriesAsync(string scope, string filter, string query, int offset, int limit) =>
        Task.FromResult(EntriesReply);
    public Task<DictReply> SetReadingAsync(string scope, string word, string oldReading, string newReading) =>
        Task.FromResult(SetReadingReply);
    public Task<string> DownloadAddonAsync(DictAddon addon, CancellationToken cancellationToken) =>
        Task.FromResult(Path.Combine(Path.GetTempPath(), "suzu-test-nonexistent", addon.Id + ".dict.yaml"));

    public string PackStatusJson { get; set; } = "{\"pack\":\"frost\",\"commit\":\"" + new string('a', 40) + "\",\"bundled_commit\":\"" + new string('a', 40) + "\",\"downloaded\":false}";
    public DictRemotePack? RemotePack { get; set; }
    public Exception? FetchFailure { get; set; }
    public DictReply? InstallReply { get; set; }
    /// <summary>名录里的提交是否算更新；null 表示只要和本机不同就算（模拟名录比本机新）。</summary>
    public bool? RemoteIsNewer { get; set; }
    public Task<bool> IsNewerAsync(DictRemotePack remote, string localCommit, CancellationToken cancellationToken) =>
        Task.FromResult(RemoteIsNewer ?? remote.Commit != localCommit);
    public List<string> InstalledDirs { get; } = new();

    public Task<DictReply> PackStatusAsync() => Task.FromResult(new DictReply(true, PackStatusJson, null, 0));
    public Task<DictRemotePack?> FetchRemotePackAsync(string id, CancellationToken cancellationToken) =>
        FetchFailure != null ? Task.FromException<DictRemotePack?>(FetchFailure) : Task.FromResult(RemotePack);
    public Task<string> DownloadPackAsync(DictRemotePack remote, CancellationToken cancellationToken) =>
        Task.FromResult(Path.Combine(Path.GetTempPath(), "suzu-test-nonexistent", "pack-" + remote.Commit[..6], "pack"));
    public Func<string, int, int, DictReply>? OnListDeletedWords { get; set; }
    public Func<string, string, string, DictReply>? OnRestoreDeletedWord { get; set; }
    public List<(string Query, int Offset, int Limit)> DeletedQueries { get; } = new();
    public List<(string Dict, string RawCode, string Text)> RestoredWords { get; } = new();

    public Task<DictReply> ListDeletedWordsAsync(string query, int offset, int limit)
    {
        DeletedQueries.Add((query, offset, limit));
        if (OnListDeletedWords != null) return Task.FromResult(OnListDeletedWords(query, offset, limit));
        return Task.FromResult(new DictReply(true,
            "{\"entries\":[],\"total\":0,\"all_total\":0,\"offset\":0,\"limit\":100,\"readonly\":false,\"any_readonly\":false,\"dicts\":[]}",
            null, 0));
    }

    public Task<DictReply> RestoreDeletedWordAsync(string dict, string rawCode, string text)
    {
        RestoredWords.Add((dict, rawCode, text));
        if (OnRestoreDeletedWord != null) return Task.FromResult(OnRestoreDeletedWord(dict, rawCode, text));
        return Task.FromResult(new DictReply(true,
            JsonSerializer.Serialize(new { restored = true, already_restored = false, dict, code = rawCode.Trim(), text }),
            null, 0));
    }

    public Task<DictReply> InstallPackAsync(string dir)
    {
        InstalledDirs.Add(dir);
        string commit = RemotePack?.Commit ?? "";
        return Task.FromResult(InstallReply ?? new DictReply(true,
            "{\"pack\":\"frost\",\"commit\":\"" + commit + "\",\"bundled_commit\":\"" + new string('a', 40) + "\",\"downloaded\":true}", null, 0));
    }
}

public class DictsViewModelTests
{
    private const string Counts =
        "{\"total\":3,\"with_reading\":3,\"from_file\":1,\"inferred\":2,\"low_confidence\":2,\"no_reading\":0," +
        "\"bad_file_reading\":0,\"ai_limited\":0,\"dup_main\":0,\"certain\":1}";

    private static string Dict(string id, string name, bool enabled, string pending = "skip", string format = "scel") =>
        $"{{\"id\":\"{id}\",\"name\":\"{name}\",\"format\":\"{format}\",\"source\":\"a.scel\",\"mode\":\"supplement\"," +
        $"\"pending\":\"{pending}\",\"enabled\":{(enabled ? "true" : "false")},\"imported_at\":1765270000,\"counts\":{Counts}}}";

    private static string List(string build, params string[] dicts) =>
        $"{{\"dicts\":[{string.Join(",", dicts)}],\"build\":{build}}}";

    private static string Build(string state, string last = "", string message = "", long active = 0, string compose = "",
                                long user = -1) =>
        $"{{\"state\":\"{state}\",\"last\":\"{last}\",\"message\":\"{message}\",\"time\":0,\"active_entries\":{active}," +
        (user >= 0 ? $"\"active_user_entries\":{user}," : "") +
        $"\"next_entries\":0,\"compose_error\":\"{compose}\"}}";

    private static readonly DictAddon Moegirl = new()
    {
        Id = "moegirl", Title = "萌娘百科", License = "CC BY-NC-SA", Size = 4121164, Weight = "uniform",
        Url = "https://example.invalid/moegirl.dict.yaml", Sha256 = "00",
    };

    private readonly FakeDictService _service = new();

    private DictsViewModel Create() => new(_service, new RecordingFeedback(), new CountingBusy());

    [Fact]
    public async Task List_splits_builtin_addons_from_imported_newest_first()
    {
        _service.Addons = new List<DictAddon> { Moegirl };
        _service.ListJson = List(Build("ok", active: 102787, user: 1234),
            Dict("moegirl", "萌娘百科", true), Dict("a", "旧词库", true), Dict("b", "新词库", false, format: "txt"));
        DictsViewModel vm = Create();
        await vm.ActivateAsync(CancellationToken.None);

        Assert.Single(vm.AddonRows);
        Assert.True(vm.AddonRows[0].IsOn);
        Assert.Equal("3 条 · CC BY-NC-SA", vm.AddonRows[0].Detail);
        Assert.Equal(new[] { "新词库", "旧词库" }, vm.ImportedRows.Select(r => r.Name));
        Assert.Equal("文本词表 · 3 条 · 2 条待确认", vm.ImportedRows[0].Detail);
        Assert.Equal("\uE8A5", vm.ImportedRows[0].Glyph);
        Assert.False(vm.HasNoImported);
        // 只统计外部导入的词条，不含萌娘等内置附加词库
        Assert.Equal("词库已生效 · 有效附加词条 1,234 条", vm.BuildSummary);
        Assert.True(vm.BuildIsOk);
        Assert.False(vm.BuildNeedsAttention);
    }

    [Theory]
    [InlineData(0, null)]                                          // 只开了内置附加词库：不显示
    [InlineData(4, "词库已生效 · 有效附加词条 4 条")]
    [InlineData(-1, "词库已生效 · 有效附加词条 102,679 条")]       // 旧核心没有外部条数：用合并总数
    public void Build_summary_counts_only_imported(long user, string? expected)
    {
        DictBuild? build = DictJson.Decode<DictBuild>(Build("ok", active: 102679, user: user));
        Assert.Equal(expected, DictsViewModel.Summarize(build));
    }

    [Fact]
    public async Task Addon_not_installed_shows_size_and_download_hint()
    {
        _service.Addons = new List<DictAddon> { Moegirl };
        DictsViewModel vm = Create();
        await vm.ActivateAsync(CancellationToken.None);
        Assert.Equal("3.9 MB · CC BY-NC-SA · 启用时下载", vm.AddonRows[0].Detail);
        Assert.False(vm.AddonRows[0].IsOn);
        Assert.True(vm.HasNoImported);
        // 没有启用任何附加或外部词库时不显示状态
        Assert.Null(vm.BuildSummary);
    }

    [Theory]
    [InlineData("building", "", "", "", "输入法正在编译词库…")]
    [InlineData("waiting", "", "", "", "已保存，切换到 Suzu 输入时生效。")]
    [InlineData("waiting", "failed", "lookup_failed", "", "编译失败（编译后查不到词），仍在使用原有词库。")]
    [InlineData("ok", "", "", "no_entries", "合并词库失败：文件里没有找到词条")]
    public void Build_summary_follows_mac_wording(string state, string last, string message, string compose, string expected)
    {
        DictBuild? build = DictJson.Decode<DictBuild>(Build(state, last, message, 5, compose));
        Assert.Equal(expected, DictsViewModel.Summarize(build));
    }

    [Fact]
    public async Task Toggling_and_mode_send_updates_and_building_disables_rows()
    {
        _service.ListJson = List(Build("ok"), Dict("a", "词库", true));
        DictsViewModel vm = Create();
        await vm.ActivateAsync(CancellationToken.None);
        DictRowViewModel row = vm.ImportedRows[0];
        Assert.True(row.CanEdit);

        _service.ListJson = List(Build("building"), Dict("a", "词库", false));
        row.IsOn = false;
        await Task.Yield();
        Assert.Equal(("a", "{\"enabled\":false}"), _service.Updates[^1]);
        Assert.True(vm.IsBuilding);
        Assert.False(vm.ImportedRows[0].CanEdit);

        vm.ImportedRows[0].ModeIndex = 1;
        await Task.Yield();
        Assert.Equal(("a", "{\"mode\":\"common\"}"), _service.Updates[^1]);
    }

    [Fact]
    public async Task Preview_errors_are_translated_and_commit_reports_inside_dialog()
    {
        DictsViewModel vm = Create();
        vm.PickFile = () => Task.FromResult<string?>(Path.Combine("dicts", "bad.scel"));
        _service.PreviewReply = new DictReply(false, "{\"error\":\"scel_bad_header\"}", "scel_bad_header", 5);
        Assert.False(await vm.PickAndPreviewAsync());
        Assert.Equal("搜狗词库文件已损坏或格式不对", vm.Error);

        _service.PreviewReply = new DictReply(true,
            $"{{\"token\":\"t1\",\"name\":\"好词\",\"format\":\"scel\",\"bad_lines\":0,\"dup_in_file\":0,\"counts\":{Counts}}}", null, 0);
        Assert.True(await vm.PickAndPreviewAsync());
        Assert.Equal("bad.scel", vm.PreviewFileName);
        Assert.Equal("", vm.Error);
        Assert.NotNull(vm.Preview);
        Assert.Equal(1, DictsViewModel.WillImport(vm.Preview!.Counts, "skip"));
        Assert.Equal(3, DictsViewModel.WillImport(vm.Preview!.Counts, "include"));

        _service.CommitReply = new DictReply(false, "{\"error\":\"write_failed\"}", "write_failed", 1);
        Assert.Null(await vm.CommitPreviewAsync("好词", "common", "review"));
        Assert.Equal("写入用户目录失败", vm.PreviewError);
        using (JsonDocument opts = JsonDocument.Parse(_service.Commits[^1].Options))
        {
            Assert.Equal("skip", opts.RootElement.GetProperty("pending").GetString());   // review 先跳过
            Assert.Equal("common", opts.RootElement.GetProperty("mode").GetString());
        }

        _service.CommitReply = new DictReply(true, $"{{\"dict\":{Dict("n1", "好词", true)},\"compose\":\"ok\"}}", null, 0);
        _service.ListJson = List(Build("building"), Dict("n1", "好词", true));
        DictInfo? imported = await vm.CommitPreviewAsync("好词", "supplement", "skip");
        Assert.NotNull(imported);
        Assert.Equal(2, imported!.PendingReview);
        Assert.Null(vm.Preview);
    }

    [Fact]
    public async Task Review_merges_only_when_a_reading_changed()
    {
        _service.ListJson = List(Build("ok"), Dict("a", "词库", true));
        _service.EntriesReply = new DictReply(true,
            "{\"entries\":[{\"word\":\"长大\",\"reading\":\"chang da\",\"source\":\"guess\",\"low\":true,\"flags\":\"\"}],\"matched\":1}", null, 0);
        DictsViewModel vm = Create();
        await vm.ActivateAsync(CancellationToken.None);
        DictInfo dict = vm.ImportedRows[0].Dict;

        await vm.StartReviewAsync(dict);
        Assert.Single(vm.ReviewEntries);
        await vm.FinishReviewAsync();
        Assert.Empty(_service.Updates);

        await vm.StartReviewAsync(dict);
        Assert.True(await vm.SetReadingAsync(vm.ReviewEntries[0], "zhang da"));
        Assert.Empty(vm.ReviewEntries);
        Assert.Equal(0, vm.ReviewMatched);
        await vm.FinishReviewAsync();
        Assert.Equal(("a", "{}"), _service.Updates[^1]);

        await vm.StartReviewAsync(dict);
        await vm.AcceptAllPendingAsync();
        Assert.Equal(("a", "{\"pending\":\"include\"}"), _service.Updates[^1]);
    }

    [Fact]
    public void Channel_failures_and_catalog_parse()
    {
        Assert.Equal("编译超时", DictsViewModel.Describe("maintenance_timeout"));
        Assert.Equal("some_new_code", DictsViewModel.Describe("some_new_code"));
        Assert.Equal("自动推断", DictsViewModel.SourceLabel("guess"));
        List<DictAddon> addons = DictJson.ParseCatalog(File.ReadAllText(Path.Combine(RepoRoot(), "dicts.json")));
        Assert.Contains(addons, a => a.Id == "moegirl" && a.Weight == "uniform" && a.Size > 0);
        Assert.Contains(addons, a => a.Id == "colloquial" && a.Weight == "preserve");
    }

    [Fact]
    public async Task Main_pack_update_is_offered_and_installed()
    {
        string newer = new string('b', 40);
        _service.RemotePack = new DictRemotePack { Id = "frost", Commit = newer, Url = "https://github.com/1zumiii/x.zip", Sha256 = new string('0', 64), Size = 2_000_000 };
        DictsViewModel vm = Create();
        await vm.ActivateAsync(CancellationToken.None);

        Assert.True(vm.ShowPackUpdate);
        Assert.False(vm.ShowPackCheck);
        Assert.Equal("内置主词库 · 始终启用", vm.MainDictDetail);

        await vm.UpdatePackAsync();
        Assert.Single(_service.InstalledDirs);
        Assert.True(vm.PackStatus!.Downloaded);
        Assert.Equal(newer, vm.PackStatus.Commit);
        Assert.False(vm.ShowPackUpdate);
        Assert.True(vm.ShowPackCheck);
        Assert.Equal("", vm.AddonError);
    }

    [Fact]
    public async Task Main_pack_check_reports_latest_and_failures()
    {
        DictsViewModel vm = Create();
        _service.RemotePack = new DictRemotePack { Id = "frost", Commit = new string('a', 40), Url = "https://github.com/1zumiii/x.zip", Sha256 = new string('0', 64), Size = 2_000_000 };
        await vm.ActivateAsync(CancellationToken.None);
        // 静默检查不提示“已是最新”
        Assert.Equal(DictsViewModel.PackPhaseKind.Idle, vm.PackPhase);
        Assert.True(vm.ShowPackCheck);

        await vm.CheckPackUpdateAsync(quiet: false);
        Assert.Equal("内置主词库 · 始终启用 · 已是最新版本", vm.MainDictDetail);
        Assert.False(vm.ShowPackUpdate);

        _service.FetchFailure = new HttpRequestException("offline");
        await vm.CheckPackUpdateAsync(quiet: false);
        Assert.Equal("检查更新失败：offline", vm.AddonError);
        Assert.Equal(DictsViewModel.PackPhaseKind.Idle, vm.PackPhase);
    }

    [Fact]
    public async Task Main_pack_install_failure_keeps_update_button()
    {
        _service.RemotePack = new DictRemotePack { Id = "frost", Commit = new string('b', 40), Url = "https://github.com/1zumiii/x.zip", Sha256 = new string('0', 64), Size = 2_000_000 };
        _service.InstallReply = new DictReply(false, "{\"error\":\"pack_content_mismatch\"}", "pack_content_mismatch", 6);
        DictsViewModel vm = Create();
        await vm.ActivateAsync(CancellationToken.None);
        await vm.UpdatePackAsync();
        Assert.Contains("下载的词库包内容不完整或不对", vm.AddonError);
        Assert.True(vm.ShowPackUpdate);
        Assert.False(vm.PackStatus!.Downloaded);
    }

    [Fact]
    public async Task Startup_check_flags_nav_badge_until_installed()
    {
        _service.RemotePack = new DictRemotePack { Id = "frost", Commit = new string('b', 40), Url = "https://github.com/1zumiii/x.zip", Sha256 = new string('0', 64), Size = 2_000_000 };
        bool? badge = null;
        DictsViewModel vm = new(_service, new RecordingFeedback(), new CountingBusy()) { PackUpdateChanged = has => badge = has };

        // 没打开词库页也要查到
        await vm.CheckPackUpdateOnStartupAsync();
        Assert.True(badge);

        await vm.UpdatePackAsync();
        Assert.False(badge);
    }

    [Fact]
    public async Task Older_catalog_commit_is_not_offered_as_update()
    {
        // 本机装的比名录新（同步刚完成、开发构建）：不能把旧版本当更新
        _service.RemotePack = new DictRemotePack { Id = "frost", Repo = "https://github.com/gaboolic/rime-frost.git", Commit = new string('b', 40), Url = "https://github.com/1zumiii/x.zip", Sha256 = new string('0', 64), Size = 2_000_000 };
        _service.RemoteIsNewer = false;
        DictsViewModel vm = Create();
        await vm.ActivateAsync(CancellationToken.None);
        Assert.False(vm.ShowPackUpdate);
        await vm.CheckPackUpdateAsync(quiet: false);
        Assert.Equal("内置主词库 · 始终启用 · 已是最新版本", vm.MainDictDetail);
        Assert.Empty(_service.InstalledDirs);
    }

    [Fact]
    public void Remote_catalog_frost_entry_is_accepted()
    {
        string json = File.ReadAllText(Path.Combine(RepoRoot(), "dicts.json"));
        DictRemotePack? frost = DictJson.ParseRemotePack(json, "frost");
        Assert.NotNull(frost);
        Assert.Equal(40, frost!.Commit.Length);
        Assert.Null(DictJson.ParseRemotePack(json.Replace("https://github.com/1zumiii/rime-suzu", "https://example.com/x"), "frost"));
        Assert.Equal("gaboolic/rime-frost", DictJson.GitHubSlug(frost.Repo));
        Assert.Null(DictJson.GitHubSlug("https://github.com/a/../b.git"));
    }

    private static string RepoRoot()
    {
        string? dir = AppContext.BaseDirectory;
        while (dir != null && !File.Exists(Path.Combine(dir, "dicts.json"))) dir = Path.GetDirectoryName(dir);
        return dir ?? throw new FileNotFoundException("dicts.json");
    }
}
