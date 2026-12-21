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
    [InlineData("schema:\n  schema_id: rime_ice\nsuzu_shuangpin:\n  compiled:\n    - flypy\n  scheme: 1\nspeller:\n", 1)]
    [InlineData("schema:\r\n  schema_id: rime_ice\r\nsuzu_shuangpin:\r\n  scheme: 3\r\n", 3)]
    [InlineData("schema:\n  schema_id: rime_ice\nspeller:\n  alphabet: abc\n", 0)]
    [InlineData("suzu_shuangpin:\n  other: 1\nnext:\n  scheme: 4\n", 0)]
    public void Compiled_scheme_is_read_from_the_built_schema(string yaml, int expected) =>
        Assert.Equal(expected, ShuangpinState.ParseCompiled(yaml));

    [Fact]
    public void Missing_build_means_no_hint() => Assert.Null(ShuangpinState.ReadCompiled(_dir));

    [Theory]
    [InlineData(false, 3, 0)]
    [InlineData(true, 3, 3)]
    [InlineData(true, 0, 1)]
    [InlineData(true, 9, 1)]
    public void Mode_switch_restores_the_last_scheme(bool shuangpin, int last, int expected) =>
        Assert.Equal(expected, ShuangpinState.SchemeForMode(shuangpin, last, 4));

    private void WriteCompiled(int scheme)
    {
        string build = Path.Combine(_dir, "user", "build");
        Directory.CreateDirectory(build);
        File.WriteAllText(Path.Combine(build, "rime_ice.schema.yaml"),
            scheme == 0 ? "schema:\n  schema_id: rime_ice\n" : $"suzu_shuangpin:\n  scheme: {scheme}\n");
    }

    private async Task<(DynamicSettingsViewModel, FakeSettingsService)> LoadAsync(int value, string fieldJson = FieldJson)
    {
        var service = new FakeSettingsService
        {
            Settings = (SettingsService.ParseFieldsJson(fieldJson), Values($"{{\"suzu_shuangpin/scheme\":{value}}}")),
        };
        var status = new FakeStatusSource { CurrentStatus = FakeSettingsService.Info("writer") with { UserDir = Path.Combine(_dir, "user") } };
        var vm = new DynamicSettingsViewModel(service, new RecordingFeedback(), new CountingBusy(), status, safeOnly: true,
            shuangpinMemory: new ShuangpinMemory(Path.Combine(_dir, "state")))
        {
            SaveDelay = TimeSpan.Zero,
            ShuangpinPollInterval = TimeSpan.FromMilliseconds(20),
        };
        await vm.ActivateAsync(CancellationToken.None);
        await vm.ShuangpinWatch;
        return (vm, service);
    }

    [Fact]
    public async Task Changing_the_scheme_shows_a_pending_hint_until_deployed()
    {
        WriteCompiled(0);
        var (vm, service) = await LoadAsync(0);
        Assert.False(vm.ShuangpinPending);
        Assert.False(vm.IsShuangpin);
        Assert.Equal(new[] { "小鹤双拼", "自然码双拼", "微软双拼" }, vm.ShuangpinSchemes);

        vm.SetPinyinMode(true);
        Assert.Equal(1, vm.ShuangpinField!.SelectedIndex);
        Assert.True(vm.IsShuangpin);
        Assert.True(vm.ShuangpinPending);
        await vm.PendingSave;
        Assert.DoesNotContain("deploy", service.Calls);   // 与 Mac 相同，不自动部署

        await vm.DeployShuangpinAsync();
        Assert.Contains("deploy", service.Calls);
        Assert.True(vm.ShuangpinDeployRequested);
        WriteCompiled(1);   // 输入法服务部署完成
        await vm.ShuangpinWatch;
        Assert.False(vm.ShuangpinPending);
        Assert.False(vm.ShuangpinDeployRequested);
    }

    [Fact]
    public async Task Switching_back_to_shuangpin_restores_the_previous_scheme()
    {
        WriteCompiled(3);
        var (vm, _) = await LoadAsync(3);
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
        WriteCompiled(0);
        var (vm, _) = await LoadAsync(0, FieldJson[..^1] + "," + RawFieldJson + "]");
        SettingFieldViewModel raw = vm.Fields.Single(f => f.Path == "suzu_shuangpin/raw_preedit");
        Assert.False(raw.IsShown);
        vm.SetPinyinMode(true);
        Assert.True(raw.IsShown);
        vm.SetPinyinMode(false);
        Assert.False(raw.IsShown);
        await vm.PendingSave;
    }
}
