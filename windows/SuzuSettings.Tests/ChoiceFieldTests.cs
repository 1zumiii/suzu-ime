using System.Text.Json;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

public class ChoiceFieldTests
{
    private const string MixedJson =
        "[{\"key\":\"llm_rerank/mixed_mode\",\"group\":\"中英混输\",\"type\":\"choice\",\"label\":\"混输模式\",\"help\":\"\"," +
        "\"default\":1,\"safe\":true,\"options\":[\"关闭\",\"仅大写开头\",\"大小写\"],\"option_help\":[\"关\",\"大写\",\"全部\"]," +
        "\"min\":0,\"max\":2,\"step\":1}," +
        "{\"key\":\"llm_rerank/mixed_ambiguous\",\"group\":\"中英混输\",\"type\":\"bool\",\"label\":\"增强英文识别\",\"help\":\"\"," +
        "\"default\":false,\"safe\":true}]";

    private static Dictionary<string, JsonElement> Values(string json)
    {
        using var doc = JsonDocument.Parse(json);
        return doc.RootElement.EnumerateObject().ToDictionary(p => p.Name, p => p.Value.Clone());
    }

    [Fact]
    public void ParseFieldsJson_reads_options()
    {
        var fields = SettingsService.ParseFieldsJson(MixedJson);
        Assert.Equal("choice", fields[0].Type);
        Assert.Equal(new[] { "关闭", "仅大写开头", "大小写" }, fields[0].Options);
        Assert.Equal(1, fields[0].Default);
        Assert.Equal(new[] { "关", "大写", "全部" }, fields[0].OptionHelp);
        Assert.Null(fields[1].Options);
    }

    [Fact]
    public void Choice_field_reads_value_collects_index_and_resets()
    {
        var meta = SettingsService.ParseFieldsJson(MixedJson)[0];
        var f = Assert.IsType<ChoiceFieldViewModel>(
            SettingFieldViewModel.Create(meta, Values("{\"llm_rerank/mixed_mode\":2}"), "中英混输"));
        Assert.Equal(2, f.SelectedIndex);
        Assert.Equal("全部", f.CurrentHelp);
        Assert.False(f.IsDefault);
        int changed = 0;
        f.ValueChanged += (_, _) => changed++;
        f.SelectedIndex = 0;
        Assert.Equal("关", f.CurrentHelp);
        Assert.True(f.TryCollect(out object? v));
        Assert.Equal(0L, v);
        // 下拉框重建时短暂的 -1 不算改动，保存仍用上一个有效值
        f.SelectedIndex = -1;
        Assert.Equal(1, changed);
        Assert.True(f.TryCollect(out v));
        Assert.Equal(0L, v);
        f.ResetToDefault();
        Assert.Equal(1, f.SelectedIndex);
        Assert.True(f.IsDefault);
        // 越界的旧值收进范围
        Assert.False(f.ApplyServerValue(Values("{\"llm_rerank/mixed_mode\":1}")));
        Assert.True(f.ApplyServerValue(Values("{\"llm_rerank/mixed_mode\":9}")));
        Assert.Equal(2, f.SelectedIndex);
    }

    [Fact]
    public void Choice_field_with_named_values_reads_and_collects_names()
    {
        var meta = SettingsService.ParseFieldsJson(
            "[{\"key\":\"suzu_table/scheme\",\"group\":\"输入方案\",\"type\":\"choice\",\"label\":\"码表输入\",\"help\":\"\",\"default\":\"\"," +
            "\"safe\":true,\"options\":[\"不使用\",\"五笔 86\"],\"values\":[\"\",\"wubi86\"]}]")[0];
        var f = Assert.IsType<ChoiceFieldViewModel>(SettingFieldViewModel.Create(meta, Values("{\"suzu_table/scheme\":\"wubi86\"}"), null));
        Assert.Equal(1, f.SelectedIndex);
        Assert.True(f.TryCollect(out object? v));
        Assert.Equal("wubi86", v);
        f.ResetToDefault();
        Assert.True(f.IsDefault && f.TryCollect(out v));
        Assert.Equal("", v);
        // 方案文件被删掉了：显示为不使用
        Assert.False(f.ApplyServerValue(Values("{\"suzu_table/scheme\":\"gone\"}")));
        Assert.Equal(0, f.SelectedIndex);
    }

    [Fact]
    public async Task Ambiguous_switch_is_gated_by_mixed_mode()
    {
        var service = new FakeSettingsService
        {
            Settings = (SettingsService.ParseFieldsJson(MixedJson), Values("{\"llm_rerank/mixed_mode\":1,\"llm_rerank/mixed_ambiguous\":true}")),
        };
        var vm = new DynamicSettingsViewModel(service, new RecordingFeedback(), new CountingBusy(), new FakeStatusSource(), safeOnly: true);
        await vm.ActivateAsync(CancellationToken.None);
        var mode = vm.Fields.OfType<ChoiceFieldViewModel>().Single();
        var ambiguous = vm.Fields.OfType<BoolFieldViewModel>().Single();
        Assert.False(ambiguous.CanEdit);
        Assert.True(ambiguous.IsOn);   // 置灰不改值
        Assert.False(ambiguous.ShownOn);   // 但显示为关
        ambiguous.ShownOn = true;
        Assert.False(ambiguous.ShownOn);
        mode.SelectedIndex = 2;
        Assert.True(ambiguous.CanEdit);
        Assert.True(ambiguous.ShownOn);   // 切回“大小写”恢复原状态
        mode.SelectedIndex = 0;
        Assert.False(ambiguous.CanEdit);
        Assert.False(ambiguous.ShownOn);
    }
}
