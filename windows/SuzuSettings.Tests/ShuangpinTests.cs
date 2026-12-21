using System.Text.Json;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

/// <summary>双拼方案：已部署方案的读取、两级下拉框的换算、未部署提示与立即部署。</summary>
public sealed class ShuangpinTests : IDisposable
{
    private readonly string _dir = Path.Combine(Path.GetTempPath(), "suzu-sp-" + Guid.NewGuid().ToString("N"));

    public void Dispose()
    {
        if (Directory.Exists(_dir)) Directory.Delete(_dir, true);
    }

    private const string FieldJson =
        "[{\"key\":\"suzu_shuangpin/scheme\",\"group\":\"输入方案\",\"type\":\"choice\",\"label\":\"拼音方式\",\"help\":\"\"," +
        "\"default\":0,\"safe\":true,\"options\":[\"全拼\",\"小鹤双拼\",\"自然码双拼\",\"微软双拼\"],\"min\":0,\"max\":3,\"step\":1}]";

    private const string RawFieldJson =
        "{\"key\":\"suzu_shuangpin/raw_preedit\",\"group\":\"输入方案\",\"type\":\"bool\",\"label\":\"双拼显示按键字母\"," +
        "\"help\":\"\",\"default\":false,\"safe\":true}";

    private static Dictionary<string, JsonElement> Values(string json)
    {
        using var doc = JsonDocument.Parse(json);
        return doc.RootElement.EnumerateObject().ToDictionary(p => p.Name, p => p.Value.Clone());
    }

    [Theory]
    [InlineData(false, 3, 0)]
    [InlineData(true, 3, 3)]
    [InlineData(true, 0, 1)]
    [InlineData(true, 9, 1)]
    public void Mode_switch_restores_the_last_scheme(bool shuangpin, int last, int expected) =>
        Assert.Equal(expected, ShuangpinState.SchemeForMode(shuangpin, last, 4));

    private readonly FakeSettingsService _service = new();
    private readonly RecordingFeedback _feedback = new();

    /// <summary>服务端报告的状态：当前生效的方案（-1 不知道）与部署状态（0 空闲、1 部署中、2 上次失败）。</summary>
    private void ServerReports(int scheme, int deploy = 0) =>
        _service.Status = (ControlStatus.Ok, FakeSettingsService.Info("writer") with { DeployState = deploy, ActiveShuangpin = scheme });

    private async Task<DynamicSettingsViewModel> LoadAsync(int value, string fieldJson = FieldJson)
    {
        _service.Settings = (SettingsService.ParseFieldsJson(fieldJson), Values($"{{\"suzu_shuangpin/scheme\":{value}}}"));
        var status = new FakeStatusSource { CurrentStatus = FakeSettingsService.Info("writer") };
        var vm = new DynamicSettingsViewModel(_service, _feedback, new CountingBusy(), status, safeOnly: true,
            shuangpinMemory: new ShuangpinMemory(Path.Combine(_dir, "state")))
        {
            SaveDelay = TimeSpan.Zero,
            ShuangpinPollInterval = TimeSpan.FromMilliseconds(20),
        };
        await vm.ActivateAsync(CancellationToken.None);
        await vm.ShuangpinWatch;
        return vm;
    }

    /// <summary>切到双拼小鹤并点“立即部署”，此时服务端报告 scheme/deploy。</summary>
    private async Task<DynamicSettingsViewModel> SwitchAndDeployAsync(int scheme, int deploy)
    {
        ServerReports(0);
        var vm = await LoadAsync(0);
        vm.SetPinyinMode(true);
        await vm.PendingSave;
        ServerReports(scheme, deploy);
        await vm.DeployShuangpinAsync();
        return vm;
    }

    [Fact]
    public async Task Changing_the_scheme_shows_a_pending_hint_until_deployed()
    {
        ServerReports(0);
        var vm = await LoadAsync(0);
        Assert.False(vm.ShuangpinPending);
        Assert.False(vm.IsShuangpin);
        Assert.Equal(new[] { "小鹤双拼", "自然码双拼", "微软双拼" }, vm.ShuangpinSchemes);

        vm.SetPinyinMode(true);
        Assert.Equal(1, vm.ShuangpinField!.SelectedIndex);
        Assert.True(vm.IsShuangpin);
        Assert.True(vm.ShuangpinPending);
        await vm.PendingSave;
        Assert.DoesNotContain("deploy", _service.Calls);   // 与 Mac 相同，不自动部署

        ServerReports(-1, deploy: 1);
        await vm.DeployShuangpinAsync();
        Assert.Contains("deploy", _service.Calls);
        Assert.True(vm.ShuangpinDeployRequested);
        ServerReports(1);   // 输入法服务部署完成，生效的是小鹤
        await vm.ShuangpinWatch;
        Assert.False(vm.ShuangpinPending);
        Assert.False(vm.ShuangpinDeployRequested);
        Assert.Empty(_feedback.Items);
    }

    [Fact]
    public async Task While_deploying_the_hint_stays_even_if_the_scheme_is_unknown()
    {
        // 部署中服务端读不到方案（-1）：不能因为“不知道”就把提示收掉
        var vm = await SwitchAndDeployAsync(scheme: -1, deploy: 1);
        await Task.Delay(100);
        Assert.False(vm.ShuangpinWatch.IsCompleted);
        Assert.True(vm.ShuangpinPending);
        Assert.True(vm.ShuangpinDeployRequested);
        ServerReports(1);
        await vm.ShuangpinWatch;
        Assert.False(vm.ShuangpinPending);
    }

    [Fact]
    public async Task Switching_to_full_pinyin_waits_for_the_deploy_instead_of_matching_early()
    {
        // 切回全拼时目标是 0：部署中不能把“不知道”当成 0，提前判定已生效
        ServerReports(1);
        var vm = await LoadAsync(1);
        vm.SetPinyinMode(false);
        await vm.PendingSave;
        ServerReports(-1, deploy: 1);
        await vm.DeployShuangpinAsync();
        await Task.Delay(100);
        Assert.True(vm.ShuangpinPending);
        Assert.False(vm.ShuangpinWatch.IsCompleted);
        ServerReports(0);
        await vm.ShuangpinWatch;
        Assert.False(vm.ShuangpinPending);
    }

    [Fact]
    public async Task A_failed_deploy_is_reported_and_the_hint_stays()
    {
        var vm = await SwitchAndDeployAsync(scheme: -1, deploy: 1);
        await Task.Delay(60);
        ServerReports(0, deploy: 2);   // 部署失败，仍在用全拼
        await vm.ShuangpinWatch;
        Assert.True(vm.ShuangpinPending);
        Assert.False(vm.ShuangpinDeployRequested);
        Assert.Equal("重新部署失败", _feedback.Last.Title);
    }

    [Fact]
    public async Task A_failure_left_by_an_earlier_deploy_is_not_taken_as_this_one()
    {
        // 刚点“立即部署”时请求还在排队，服务端报的“上次失败”是之前那次的
        var vm = await SwitchAndDeployAsync(scheme: 0, deploy: 2);
        await Task.Delay(100);
        Assert.False(vm.ShuangpinWatch.IsCompleted);
        Assert.True(vm.ShuangpinDeployRequested);
        ServerReports(-1, deploy: 1);
        await Task.Delay(60);
        ServerReports(1);
        await vm.ShuangpinWatch;
        Assert.False(vm.ShuangpinPending);
        Assert.Empty(_feedback.Items);
    }

    [Fact]
    public async Task Switching_back_to_shuangpin_restores_the_previous_scheme()
    {
        ServerReports(3);
        var vm = await LoadAsync(3);
        Assert.False(vm.ShuangpinPending);
        vm.SetPinyinMode(false);
        Assert.Equal(0, vm.ShuangpinField!.SelectedIndex);
        Assert.True(vm.ShuangpinPending);
        vm.SetPinyinMode(true);
        Assert.Equal(3, vm.ShuangpinField.SelectedIndex);
        vm.SetShuangpinScheme(1);
        Assert.Equal(2, vm.ShuangpinField.SelectedIndex);
        await vm.PendingSave;
    }

    [Fact]
    public async Task Raw_preedit_card_is_shown_only_for_shuangpin()
    {
        ServerReports(0);
        var vm = await LoadAsync(0, FieldJson[..^1] + "," + RawFieldJson + "]");
        SettingFieldViewModel raw = vm.Fields.Single(f => f.Path == "suzu_shuangpin/raw_preedit");
        Assert.False(raw.IsShown);
        Assert.DoesNotContain(vm.DisplayFields, f => f.Path == "suzu_shuangpin/raw_preedit");
        vm.SetPinyinMode(true);
        Assert.True(raw.IsShown);
        Assert.Contains(vm.DisplayFields, f => f.Path == "suzu_shuangpin/raw_preedit");
        vm.SetPinyinMode(false);
        Assert.False(raw.IsShown);
        Assert.DoesNotContain(vm.DisplayFields, f => f.Path == "suzu_shuangpin/raw_preedit");
        await vm.PendingSave;
    }
}
