using System.Text.Json;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

/// <summary>双拼方案：生效方案的读取、两级下拉框的换算、还没换上时的提示。</summary>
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

    /// <summary>服务端报告的状态：当前生效的方案（-1 不知道）与配置状态（0 正常、2 配置有误）。</summary>
    private void ServerReports(int scheme, int deploy = 0, string code = "") =>
        _service.Status = (ControlStatus.Ok, FakeSettingsService.Info("writer") with { DeployState = deploy, ActiveShuangpin = scheme, ActiveCodeScheme = code });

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

    [Fact]
    public async Task Changing_the_scheme_shows_a_hint_until_the_engine_switches()
    {
        ServerReports(0);
        var vm = await LoadAsync(0);
        Assert.Equal("", vm.ShuangpinHint);
        Assert.False(vm.IsShuangpin);
        Assert.Equal(new[] { "小鹤双拼", "自然码双拼", "微软双拼" }, vm.ShuangpinSchemes);

        vm.SetPinyinMode(true);
        Assert.Equal(1, vm.ShuangpinField!.SelectedIndex);
        Assert.True(vm.IsShuangpin);
        Assert.Equal("正在切换方案…", vm.ShuangpinHint);
        await vm.PendingSave;
        Assert.False(vm.ShuangpinWatch.IsCompleted);

        ServerReports(1);
        await vm.ShuangpinWatch;
        Assert.Equal("", vm.ShuangpinHint);
        Assert.Empty(_feedback.Items);
    }

    [Fact]
    public async Task A_broken_config_is_reported_until_it_is_fixed()
    {
        ServerReports(1);
        var vm = await LoadAsync(1);
        ServerReports(1, deploy: 2);
        vm.SetPinyinMode(false);
        await vm.PendingSave;
        await Task.Delay(100);
        Assert.Equal("配置有误，没有换上", vm.ShuangpinHint);
        ServerReports(0);   // 改好后自动换上
        await vm.ShuangpinWatch;
        Assert.Equal("", vm.ShuangpinHint);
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
    public async Task Guide_picks_the_scheme_and_saves_it()
    {
        ServerReports(0);
        var input = await LoadAsync(0);
        var vm = new SetupGuideViewModel(null, () => true, () => true, input: input);
        Assert.True(vm.IsSchemeStep);
        Assert.True(vm is { HasScheme: true, SchemeDone: true, UseFullPinyin: true, UseShuangpin: false, SchemeIndex: -1 });
        Assert.Equal("全拼", vm.SchemeRailStatus);

        vm.SetPinyinMode(true);
        Assert.True(vm is { UseFullPinyin: false, UseShuangpin: true, SchemeIndex: 0 });
        vm.SchemeIndex = 2;
        Assert.Equal("微软双拼", vm.SchemeRailStatus);
        vm.SchemeIndex = -1;   // 下拉框换列表时的短暂取值，不当成选择
        Assert.Equal(3, input.ShuangpinField!.SelectedIndex);
        await input.PendingSave;
        Assert.Equal(3L, _service.SavedChanges!["suzu_shuangpin/scheme"]);

        vm.SetPinyinMode(false);
        Assert.True(vm.UseFullPinyin);
        vm.SetPinyinMode(true);
        Assert.Equal(2, vm.SchemeIndex);   // 恢复上次的方案
        await input.PendingSave;

        _service.SettingsSaveResult = new(false, "只读会话", new());   // 主窗口的提示被对话框挡住，引导里也要看得到
        vm.SetPinyinMode(false);
        await input.PendingSave;
        Assert.Equal("只读会话", vm.SchemeError);
        vm.Detach();
        ServerReports(0);
        await input.ShuangpinWatch;
    }

    private const string CodeFieldsJson =
        "{\"key\":\"suzu_table/scheme\",\"group\":\"输入方案\",\"type\":\"choice\",\"label\":\"形码方案\",\"help\":\"按字形编码打字。\",\"default\":\"\"," +
        "\"safe\":true,\"options\":[\"不用形码\",\"五笔 86\",\"仓颉五代\"],\"values\":[\"\",\"wubi86\",\"cangjie5\"]}," +
        "{\"key\":\"suzu_table/mixed_pinyin\",\"group\":\"输入方案\",\"type\":\"bool\",\"label\":\"形码拼音混输\",\"help\":\"\",\"default\":false,\"safe\":true}," +
        "{\"key\":\"suzu_table/make_words\",\"group\":\"输入方案\",\"type\":\"bool\",\"label\":\"形码自动造词\",\"help\":\"\",\"default\":true,\"safe\":true}";

    [Fact]
    public async Task Full_pinyin_shuangpin_and_code_schemes_are_one_choice()
    {
        ServerReports(2);
        var vm = await LoadAsync(2, FieldJson[..^1] + "," + RawFieldJson + "," + CodeFieldsJson + "]");
        string[] Cards() => vm.DisplayFields.Select(f => f.Path).ToArray();
        Assert.Equal(InputMode.Shuangpin, vm.Mode);
        Assert.Equal(new[] { "suzu_shuangpin/scheme", "suzu_shuangpin/raw_preedit" }, Cards());

        vm.SetMode(InputMode.Code);
        Assert.Equal(new[] { "五笔 86", "仓颉五代" }, vm.ModeSchemes);
        Assert.Equal(0, vm.ModeSchemeIndex);
        Assert.Equal("按字形编码打字。", vm.ShuangpinField!.CurrentHelp);
        Assert.Equal(new[] { "suzu_shuangpin/scheme", "suzu_table/mixed_pinyin", "suzu_table/make_words" }, Cards());
        Assert.Equal("正在切换方案…", vm.ShuangpinHint);
        vm.SetModeScheme(1);
        await vm.PendingSave;
        Assert.Equal("cangjie5", _service.SavedChanges!["suzu_table/scheme"]);
        Assert.Equal(2, vm.ShuangpinField.SelectedIndex);   // 临时拼音仍按原来的双拼打
        ServerReports(2, code: "cangjie5");
        await vm.ShuangpinWatch;
        Assert.Equal("", vm.ShuangpinHint);

        var guide = new SetupGuideViewModel(null, () => true, () => true, input: vm);
        Assert.True(guide is { HasCode: true, UseCode: true, UseShuangpin: false, UseFullPinyin: false, CodeIndex: 1, SchemeIndex: -1 });
        Assert.Equal("仓颉五代", guide.SchemeRailStatus);
        guide.SetPinyinMode(false);
        Assert.True(guide is { UseFullPinyin: true, UseCode: false });
        Assert.Equal(new[] { "suzu_shuangpin/scheme" }, Cards());
        guide.SetCodeMode();
        Assert.Equal(1, vm.ModeSchemeIndex);                 // 恢复上次的形码方案
        guide.SetPinyinMode(true);
        Assert.Equal(2, vm.ShuangpinField.SelectedIndex);    // 恢复上次的双拼方案
        Assert.Equal(0, vm.CodeField!.SelectedIndex);
        guide.Detach();
        await vm.PendingSave;
        ServerReports(2);
        await vm.ShuangpinWatch;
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
