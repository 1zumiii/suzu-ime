using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

public class GrammarSwitchTests
{
    [Fact]
    public void Off_writes_patch_and_on_removes_it()
    {
        string dir = Path.Combine(Path.GetTempPath(), "suzu-grammar-" + Guid.NewGuid().ToString("N"));
        try
        {
            Assert.True(GrammarSwitch.IsEnabled(dir));
            GrammarSwitch.SetEnabled(dir, false);
            Assert.False(GrammarSwitch.IsEnabled(dir));
            string text = File.ReadAllText(Path.Combine(dir, GrammarSwitch.PatchFileName));
            Assert.Contains("grammar/language: \"\"", text);
            GrammarSwitch.SetEnabled(dir, true);
            Assert.True(GrammarSwitch.IsEnabled(dir));
            GrammarSwitch.SetEnabled(dir, true);
        }
        finally
        {
            if (Directory.Exists(dir)) Directory.Delete(dir, true);
        }
    }

    [Fact]
    public void Auto_patch_from_core_counts_as_enabled()
    {
        string dir = Path.Combine(Path.GetTempPath(), "suzu-grammar-" + Guid.NewGuid().ToString("N"));
        try
        {
            Directory.CreateDirectory(dir);
            File.WriteAllText(Path.Combine(dir, GrammarSwitch.PatchFileName),
                GrammarSwitch.AutoMarker + "\r\npatch:\n  grammar/language: \"\"\n");
            Assert.True(GrammarSwitch.IsEnabled(dir));
            GrammarSwitch.SetEnabled(dir, false);
            Assert.False(GrammarSwitch.IsEnabled(dir));
        }
        finally
        {
            if (Directory.Exists(dir)) Directory.Delete(dir, true);
        }
    }
}

/// <summary>模型页里已装语法模型的提示、保留与移除。</summary>
public class GrammarNoticeTests
{
    private readonly RecordingFeedback _feedback = new();
    private readonly FakeStatusSource _status = new() { CurrentStatus = FakeSettingsService.Info("writer") };
    private readonly FakeModelDownloadService _downloader = new();

    private ModelsViewModel Create() =>
        new(new FakeSettingsService(), _feedback, new CountingBusy(), new FakePickers(), _status, _downloader);

    [Fact]
    public async Task Grammar_is_hidden_when_not_installed()
    {
        ModelsViewModel vm = Create();
        await vm.ActivateAsync(CancellationToken.None);
        Assert.False(vm.ShowGrammarNotice);
        Assert.False(vm.ShowGrammarSwitch);
    }

    // 已装语法模型：先提示，保留后是开关（重新打开也不再提示），移除后整栏消失；删不掉时恢复原来的启用状态
    [Fact]
    public async Task Installed_grammar_can_be_kept_or_removed()
    {
        string dir = Path.Combine(Path.GetTempPath(), "suzu-models-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(dir);
        try
        {
            _status.CurrentStatus = FakeSettingsService.Info("writer") with { UserDir = dir };
            _downloader.GrammarStatus = new(true, 398_357_548, Path.Combine(dir, "wanxiang-lts-zh-hans.gram"));
            ModelsViewModel vm = Create();
            await vm.ActivateAsync(CancellationToken.None);
            Assert.True(vm.ShowGrammarNotice);
            Assert.False(vm.ShowGrammarSwitch);

            await vm.KeepGrammarCommand.ExecuteAsync(null);
            vm = Create();
            await vm.ActivateAsync(CancellationToken.None);
            Assert.False(vm.ShowGrammarNotice);
            Assert.True(vm.ShowGrammarSwitch);

            _downloader.RemoveGrammarError = new IOException("占用");
            await vm.RemoveGrammarCommand.ExecuteAsync(null);
            Assert.Equal(FeedbackSeverity.Error, _feedback.Last.Severity);
            Assert.True(vm.GrammarInstalled);
            Assert.True(vm.GrammarEnabled);

            _downloader.RemoveGrammarError = null;
            await vm.RemoveGrammarCommand.ExecuteAsync(null);
            Assert.Equal(FeedbackSeverity.Success, _feedback.Last.Severity);
            Assert.False(vm.ShowGrammarNotice);
            Assert.False(vm.ShowGrammarSwitch);
            Assert.True(GrammarSwitch.IsEnabled(dir));
            Assert.False(GrammarSwitch.IsKept(dir));
        }
        finally
        {
            Directory.Delete(dir, true);
        }
    }
}
