using System.Text.Json;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

public sealed class SettingsBackupTests : IDisposable
{
    private readonly string _home = Directory.CreateTempSubdirectory("suzu-backup-home").FullName;
    private readonly string _office = Directory.CreateTempSubdirectory("suzu-backup-office").FullName;

    public void Dispose()
    {
        Directory.Delete(_home, true);
        Directory.Delete(_office, true);
    }

    private static JsonElement J(string raw) => JsonDocument.Parse(raw).RootElement.Clone();

    private static List<SettingFieldMeta> Fields() => new()
    {
        new("模糊音", "llm_rerank/unified/fp", "bool", 0, 1, 1, "AI 模糊音增强", "", true),
        new("模糊音", "suzu_fuzzy/nl", "bool", 0, 1, 1, "n ↔ l", "", true),
        new("最近用过的词", "recent_boost_filter/idx", "int", 1, 9, 1, "提升到第几位", "", false, 2),
        new("快捷键", "key_binder/drop_cand", "key", 0, 0, 0, "删词", "", true, 0, "Control+Delete"),
    };

    private (StatusViewModel Vm, FakeSettingsService Service, RecordingFeedback Feedback) Create(string userDir)
    {
        var service = new FakeSettingsService();
        var feedback = new RecordingFeedback();
        var vm = new StatusViewModel(service, feedback, new CountingBusy(), new FakeStatusSource(), new NullLauncher())
        {
            UserDir = () => userDir,
        };
        return (vm, service, feedback);
    }

    [Fact]
    public async Task Index_rebuild_reports_result()
    {
        var (vm, service, feedback) = Create(_home);
        await vm.RebuildIndexCommand.ExecuteAsync(null);
        Assert.Contains("rebuild_index", service.Calls);
        Assert.DoesNotContain("deploy", service.Calls);
        Assert.Equal(FeedbackSeverity.Success, feedback.Last.Severity);
        service.RebuildError = "offline";
        await vm.RebuildIndexCommand.ExecuteAsync(null);
        Assert.Equal(FeedbackSeverity.Error, feedback.Last.Severity);
        Assert.Equal("offline", feedback.Last.Message);
    }

    [Fact]
    public async Task Backup_round_trips_settings_mapping_and_appearance()
    {
        CandidateMappingStore.Save(_home, new[] { new CandidateMapping("xiao", "😄 😆") });
        var look = new AppearanceSettings("vertical", 20, 7, false, "dark") { FontFamily = "微软雅黑" };
        string json = SettingsBackup.Export(new Dictionary<string, JsonElement>
        {
            ["llm_rerank/unified/fp"] = J("true"),
            ["suzu_fuzzy/nl"] = J("true"),
            ["recent_boost_filter/idx"] = J("4"),
            ["key_binder/drop_cand"] = J("\"Control+d\""),
        }, CandidateMappingStore.Load(_home), look);

        CandidateMappingStore.Save(_office, new[] { new CandidateMapping("old", "旧") });
        var (vm, service, feedback) = Create(_office);
        service.Settings = (Fields(), new Dictionary<string, JsonElement> { ["llm_rerank/unified/fp"] = J("false") });
        await vm.ApplyBackupAsync(SettingsBackup.Read(json));

        Assert.Equal(4, ((JsonElement)service.SavedChanges!["recent_boost_filter/idx"]!).GetInt32());
        Assert.Equal("Control+d", ((JsonElement)service.SavedChanges["key_binder/drop_cand"]!).GetString());
        Assert.Equal(new[] { new CandidateMapping("xiao", "😄 😆") }, CandidateMappingStore.Load(_office));
        Assert.Equal(look with { }, service.SavedAppearance! with { });
        Assert.Equal((FeedbackSeverity.Success, "已导入设置", ""), feedback.Last);
    }

    [Fact]
    public async Task Rejected_and_unknown_keys_are_skipped_and_foreign_appearance_ignored()
    {
        string json = """
            {"format":"suzu-settings","version":1,"platform":"macos",
             "settings":{"recent_boost_filter/idx":99,"suzu_fuzzy/nl":false,"no/such":true},
             "candidate_mapping":[{"key":"ok","candidates":"好"},{"key":"bad\tkey","candidates":"x"}],
             "appearance":{"fontSize":30}}
            """;
        SettingsBackupContents contents = SettingsBackup.Read(json);
        Assert.Null(contents.Appearance);
        Assert.Single(contents.Mapping!);

        var (vm, service, feedback) = Create(_office);
        service.Settings = (Fields(), new Dictionary<string, JsonElement>());
        service.SaveResponder = changes => changes.ContainsKey("recent_boost_filter/idx")
            ? new SaveResult(false, "校验未通过", new() { ["recent_boost_filter/idx"] = "超出范围" })
            : new SaveResult(true, null, new());
        await vm.ApplyBackupAsync(contents);

        Assert.Equal(2, service.SaveHistory.Count);
        Assert.Equal(new[] { "suzu_fuzzy/nl" }, service.SavedChanges!.Keys);
        Assert.Equal(0, service.AppearanceSaveCount);
        Assert.Equal(FeedbackSeverity.Success, feedback.Last.Severity);
        Assert.Contains("2 项本版本不支持", feedback.Last.Message);
        Assert.Contains("外观来自其他平台", feedback.Last.Message);
    }

    [Fact]
    public async Task Device_fields_and_android_backups_import_only_shared_settings()
    {
        // Android 导出的备份：本机没有的字段（选错修正提示）、跟设备走的字段（GPU 加速）都跳过
        string json = """
            {"format":"suzu-settings","version":1,"platform":"android",
             "settings":{"suzu_fuzzy/nl":true,"suzu_fix/hint":false,"suzu_ai/hw_accel":true},
             "candidate_mapping":[],"android":{"keyboard_height":300}}
            """;
        var (vm, service, _) = Create(_office);
        var fields = Fields();
        fields.Add(new("AI 重排", "suzu_ai/hw_accel", "bool", 0, 1, 1, "GPU 加速", "", true, Device: true));
        service.Settings = (fields, new Dictionary<string, JsonElement>());
        await vm.ApplyBackupAsync(SettingsBackup.Read(json));
        Assert.Equal(new[] { "suzu_fuzzy/nl" }, service.SavedChanges!.Keys);
    }

    [Theory]
    [InlineData("{}")]
    [InlineData("not json")]
    [InlineData("""{"format":"suzu-settings","version":2,"settings":{}}""")]
    [InlineData("""{"version":1,"settings":{}}""")]
    public void Foreign_files_are_rejected(string json)
    {
        Assert.Throws<InvalidDataException>(() => SettingsBackup.Read(json));
    }

    [Fact]
    public async Task Import_needs_running_service()
    {
        var (vm, service, feedback) = Create(_office);
        await vm.ApplyBackupAsync(SettingsBackup.Read("""{"format":"suzu-settings","version":1,"settings":{"a":1}}"""));
        Assert.Empty(service.SaveHistory);
        Assert.Equal(FeedbackSeverity.Error, feedback.Last.Severity);
    }
}
