using System.Text.Json;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

public class RimeKeyNamesTests
{
    [Theory]
    [InlineData('D', true, false, false, "Control+d")]
    [InlineData('X', true, false, true, "Control+Shift+x")]
    [InlineData(0xDB, false, false, false, "bracketleft")]
    [InlineData(0xDD, false, false, false, "bracketright")]
    [InlineData(0xDB, false, false, true, "Shift+braceleft")]
    [InlineData('A', false, false, true, "Shift+A")]
    [InlineData('1', false, true, false, "Alt+1")]
    [InlineData('1', false, false, true, "Shift+exclam")]
    [InlineData(0x71, false, false, false, "F2")]
    [InlineData(0x08, true, false, false, "Control+BackSpace")]
    [InlineData(0xBF, true, false, false, "Control+slash")]
    public void FromKey_matches_macos_rules(int vk, bool ctrl, bool alt, bool shift, string expected)
    {
        Assert.Equal(expected, RimeKeyNames.FromKey(vk, ctrl, alt, shift));
    }

    [Fact]
    public void FromKey_rejects_unknown_keys()
    {
        Assert.Null(RimeKeyNames.FromKey(0x90, false, false, false));   // Num Lock
    }

    [Theory]
    [InlineData("Control+d", "Ctrl+D")]
    [InlineData("bracketleft", "[")]
    [InlineData("Control+Shift+space", "Ctrl+Shift+空格")]
    [InlineData("Alt+Page_Down", "Alt+Page Down")]
    [InlineData("a", "a")]
    [InlineData("Control", "Ctrl")]
    [InlineData("Shift", "Shift")]
    public void Display_is_readable(string spec, string expected)
    {
        Assert.Equal(expected, RimeKeyNames.Display(spec));
    }
}

public class KeyFieldViewModelTests
{
    private static SettingFieldMeta Meta() =>
        new("快捷键", "key_binder/drop_cand", "key", 0, 0, 0, "删词", "", true, DefaultText: "Control+d");

    [Fact]
    public void Create_reads_string_value_or_falls_back_to_default()
    {
        var withValue = new Dictionary<string, JsonElement>
        {
            ["key_binder/drop_cand"] = JsonDocument.Parse("\"Control+k\"").RootElement.Clone(),
        };
        var a = Assert.IsType<KeyFieldViewModel>(SettingFieldViewModel.Create(Meta(), withValue, null));
        Assert.Equal("Control+k", a.KeySpec);
        Assert.True(a.CanReset);

        var b = Assert.IsType<KeyFieldViewModel>(
            SettingFieldViewModel.Create(Meta(), new Dictionary<string, JsonElement>(), null));
        Assert.Equal("Control+d", b.KeySpec);
        Assert.False(b.CanReset);
    }

    [Fact]
    public void Recording_sets_key_and_raises_change_once()
    {
        var f = new KeyFieldViewModel(Meta(), null, "Control+d");
        int changes = 0;
        f.ValueChanged += (_, _) => changes++;

        Assert.False(f.HandleKey('J', true, false, false, false));   // 没在录制时不拦按键
        f.ToggleRecording();
        Assert.True(f.HandleKey(0x11, true, false, false, false));   // 单按 Ctrl 等下一个键
        Assert.True(f.IsRecording);
        Assert.True(f.HandleKey('J', true, false, false, false));
        Assert.False(f.IsRecording);
        Assert.Equal("Control+j", f.KeySpec);
        Assert.Equal(1, changes);
        Assert.True(f.TryCollect(out object? value));
        Assert.Equal("Control+j", value);

        f.ResetDefault();
        Assert.Equal("Control+d", f.KeySpec);
        Assert.Equal(2, changes);
    }

    [Fact]
    public void Escape_cancels_and_win_combinations_are_rejected()
    {
        var f = new KeyFieldViewModel(Meta(), null, "Control+d");
        f.ToggleRecording();
        Assert.True(f.HandleKey('D', false, false, false, true));
        Assert.True(f.HasError);
        Assert.True(f.IsRecording);
        Assert.True(f.HandleKey(RimeKeyNames.Escape, false, false, false, false));
        Assert.False(f.IsRecording);
        Assert.Equal("Control+d", f.KeySpec);
    }

    private static SettingFieldMeta SwitchMeta() =>
        new("快捷键", "key_binder/toggle_ascii_mode", "key", 0, 0, 0, "中英切换", "", true, DefaultText: "Shift",
            LoneModifier: true);

    [Fact]
    public void Lone_modifier_is_recorded_on_release()
    {
        var f = new KeyFieldViewModel(SwitchMeta(), null, "Shift");
        f.ToggleRecording();
        Assert.True(f.HandleKey(0x11, true, false, false, false));
        Assert.True(f.HandleKey(0x11, true, false, false, false));   // 自动重复
        Assert.True(f.IsRecording);
        Assert.True(f.HandleKeyUp(0x11));
        Assert.False(f.IsRecording);
        Assert.Equal("Control", f.KeySpec);

        // 先按 Ctrl 再按 M：录成组合键，之后的松开不再改
        f.ToggleRecording();
        f.HandleKey(0x11, true, false, false, false);
        f.HandleKey(0x10, true, false, true, false);
        f.HandleKey('M', true, false, true, false);
        Assert.Equal("Control+Shift+m", f.KeySpec);
        Assert.False(f.HandleKeyUp(0x11));
        Assert.Equal("Control+Shift+m", f.KeySpec);

        // 两个修饰键、单独的 Alt、Win 都不录
        f.ToggleRecording();
        f.HandleKey(0x11, true, false, false, false);
        f.HandleKey(0x12, true, true, false, false);
        f.HandleKeyUp(0x11);
        f.HandleKeyUp(0x12);
        Assert.True(f.IsRecording);
        f.HandleKey(0x12, false, true, false, false);
        f.HandleKeyUp(0x12);
        Assert.True(f.IsRecording && f.HasError);
        f.HandleKey(0x5B, false, false, false, true);
        f.HandleKeyUp(0x5B);
        Assert.True(f.IsRecording);
        Assert.Equal("Control+Shift+m", f.KeySpec);
    }

    [Fact]
    public void Lone_modifier_is_ignored_by_other_shortcuts()
    {
        var f = new KeyFieldViewModel(Meta(), null, "Control+d");
        f.ToggleRecording();
        f.HandleKey(0x11, true, false, false, false);
        Assert.True(f.HandleKeyUp(0x11));
        Assert.True(f.IsRecording);
        Assert.False(f.IsClearable || f.CanClear);
    }

    [Fact]
    public void Clearable_shortcut_can_be_emptied_and_reset()
    {
        var meta = SwitchMeta() with { Path = "key_binder/toggle_full_shape", DefaultText = "", LoneModifier = false, Clearable = true };
        var f = new KeyFieldViewModel(meta, null, "F6");
        int changes = 0;
        f.ValueChanged += (_, _) => changes++;
        f.Clear();
        Assert.Equal(("", "未设置", 1), (f.KeySpec, f.DisplayText, changes));
        Assert.False(f.CanClear);
        Assert.True(f.TryCollect(out object? value));
        Assert.Equal("", value);

        var g = new KeyFieldViewModel(meta, null, "F6");
        Assert.True(g.CanReset);
        g.ResetDefault();
        Assert.Equal("", g.KeySpec);
        Assert.True(g.IsDefault);

        var s = new KeyFieldViewModel(SwitchMeta(), null, "Control");   // 中英切换不能清空，只能恢复默认
        Assert.False(s.IsClearable || s.CanClear);
        s.ResetDefault();
        Assert.Equal("Shift", s.KeySpec);
    }

    [Fact]
    public void ParseFieldsJson_keeps_string_default()
    {
        var fields = SettingsService.ParseFieldsJson(
            "[{\"key\":\"key_binder/hide_cand\",\"type\":\"key\",\"group\":\"快捷键\",\"label\":\"隐藏\",\"help\":\"\",\"default\":\"Control+x\",\"safe\":true}," +
            "{\"key\":\"emoji_defer_filter/min_position\",\"type\":\"int\",\"default\":5,\"min\":0,\"max\":20,\"step\":1,\"safe\":true}]");
        Assert.Equal("key", fields[0].Type);
        Assert.Equal("Control+x", fields[0].DefaultText);
        Assert.Equal(5, fields[1].Default);
        Assert.False(fields[0].Clearable || fields[0].LoneModifier);
        var s = SettingsService.ParseFieldsJson(
            "[{\"key\":\"key_binder/toggle_full_shape\",\"type\":\"key\",\"default\":\"\",\"clearable\":true,\"lone_modifier\":true}]")[0];
        Assert.True(s.Clearable && s.LoneModifier);
    }

    [Fact]
    public void Unavailable_bool_field_is_disabled_and_shows_off()
    {
        var fields = SettingsService.ParseFieldsJson(
            "[{\"key\":\"suzu_ai/hw_accel\",\"type\":\"bool\",\"group\":\"AI 重排\",\"label\":\"硬件加速\"," +
            "\"help\":\"当前设备不满足要求\",\"default\":false,\"available\":false,\"safe\":true}," +
            "{\"key\":\"suzu_ai/crash_breaker\",\"type\":\"bool\",\"default\":false,\"safe\":true}]");
        Assert.False(fields[0].Available);
        Assert.True(fields[1].Available);
        Assert.False(fields[0].Experimental);
        Assert.True(SettingsService.ParseFieldsJson(
            "[{\"key\":\"suzu_ai/hw_accel\",\"type\":\"bool\",\"experimental\":true}]")[0].Experimental);
        // 用户以前在别的设备上打开过：这台设备不支持，显示为关且不可切换
        var values = new Dictionary<string, System.Text.Json.JsonElement>
        {
            ["suzu_ai/hw_accel"] = System.Text.Json.JsonDocument.Parse("true").RootElement,
        };
        var f = (BoolFieldViewModel)SettingFieldViewModel.Create(fields[0], values, null);
        Assert.False(f.IsAvailable);
        Assert.False(f.IsOn);
        Assert.Equal("当前设备不满足要求", f.Help);
        Assert.False(f.ApplyServerValue(values));
    }
}
