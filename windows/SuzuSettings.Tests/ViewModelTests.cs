using System.Text.Json;
using SuzuSettings.Models;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

public class AppearanceViewModelTests
{
    private readonly FakeSettingsService _service = new();
    private readonly RecordingFeedback _feedback = new();
    private readonly CountingBusy _busy = new();

    private AppearanceViewModel Create() => new(_service, _feedback, _busy);

    [Theory]
    [InlineData(double.NaN, 5)]
    [InlineData(1, 3)]
    [InlineData(99, 9)]
    [InlineData(7, 7)]
    public void PageSize_is_clamped_to_3_to_9_and_nan_falls_back_to_5(double input, int expected)
    {
        AppearanceViewModel vm = Create();
        vm.PageSizeInput = input;
        Assert.Equal(expected, vm.EffectivePageSize);
    }

    [Fact]
    public void Every_look_change_tells_the_canvas_to_redraw()
    {
        AppearanceViewModel vm = Create();
        int redraws = 0;
        vm.PropertyChanged += (_, e) => redraws += e.PropertyName == nameof(vm.Decor) ? 1 : 0;
        void Changes(Action change)
        {
            int before = redraws;
            change();
            Assert.True(redraws > before);
        }
        Changes(() => vm.ShowComment = false);
        Changes(() => vm.FontSize = 20);
        Changes(() => vm.LabelFontSize = 12);
        Changes(() => vm.LayoutIndex = 1);
        Changes(() => vm.ItemSpacing += 2);
        Changes(() => vm.ItemPaddingX += 2);
        Changes(() => vm.CornerRadius += 2);
        Changes(() => vm.ShowPagination = !vm.ShowPagination);
        Changes(() => vm.PageSizeInput = 8);
        Changes(() => vm.BorderWidth = 2);
        Changes(() => vm.ShadowModeIndex = 2);
        Changes(() => vm.SetColor("panel_bg", "#102030"));
        Changes(() => vm.SystemIsDark = !vm.SystemIsDark);
        Assert.Equal("20 pt", vm.FontSizeText);
        Assert.True(vm.IsVerticalLayout);
    }

    [Fact]
    public async Task Activate_loads_server_values()
    {
        _service.Appearance = new AppearanceSettings("vertical", 20, 7, false, "dark");
        AppearanceViewModel vm = Create();

        await vm.ActivateAsync(CancellationToken.None);

        Assert.Equal(1, vm.LayoutIndex);
        Assert.Equal(2, vm.ThemeIndex);
        Assert.Equal(20, vm.FontSize);
        Assert.Equal(7, vm.EffectivePageSize);
        Assert.False(vm.ShowComment);
    }

    [Fact]
    public async Task Changes_after_load_are_saved_once_after_debounce()
    {
        _service.Appearance = new AppearanceSettings("horizontal", 16, 5, true, "system");
        AppearanceViewModel vm = Create();
        vm.SaveDelay = TimeSpan.FromMilliseconds(20);
        await vm.ActivateAsync(CancellationToken.None);

        vm.LayoutIndex = 1;
        vm.ThemeIndex = 1;
        vm.FontSize = 18.7;
        vm.PageSizeInput = 42;
        await vm.PendingSave;

        Assert.Equal(1, _service.AppearanceSaveCount);
        Assert.Equal(new AppearanceSettings("vertical", 18.7, 9, true, "light"), _service.SavedAppearance);
        Assert.Empty(_feedback.Items);
    }

    [Fact]
    public async Task Nothing_is_saved_before_server_values_are_loaded()
    {
        AppearanceViewModel vm = Create();
        vm.SaveDelay = TimeSpan.Zero;

        vm.FontSize = 20;
        await vm.PendingSave;

        Assert.Equal(0, _service.AppearanceSaveCount);
    }

    [Fact]
    public async Task Save_failure_becomes_error_feedback()
    {
        _service.Appearance = new AppearanceSettings("horizontal", 16, 5, true, "system");
        _service.AppearanceSaveResult = (false, "bad layout");
        AppearanceViewModel vm = Create();
        vm.SaveDelay = TimeSpan.Zero;
        await vm.ActivateAsync(CancellationToken.None);

        vm.FontSize = 20;
        await vm.PendingSave;

        Assert.Equal(FeedbackSeverity.Error, _feedback.Last.Severity);
        Assert.Equal("外观没有保存", _feedback.Last.Title);
        Assert.Equal("bad layout", _feedback.Last.Message);
    }

    [Fact]
    public async Task Canceled_activation_does_not_overwrite_state()
    {
        _service.Appearance = new AppearanceSettings("vertical", 20, 7, false, "dark");
        AppearanceViewModel vm = Create();
        using var cts = new CancellationTokenSource();
        cts.Cancel();

        await vm.ActivateAsync(cts.Token);

        Assert.Equal(0, vm.LayoutIndex);
        Assert.Equal(16, vm.FontSize);
    }

    [Fact]
    public async Task Editing_a_color_switches_to_custom_and_keeps_the_rest_of_the_visible_palette()
    {
        _service.Appearance = new AppearanceSettings("horizontal", 16, 5, true, "dark");
        AppearanceViewModel vm = Create();
        vm.SaveDelay = TimeSpan.FromMilliseconds(20);
        await vm.ActivateAsync(CancellationToken.None);
        Assert.Equal(AppearanceColors.Dark, vm.DisplayColors);

        vm.SetColor("highlight_bg", "#00b175");
        await vm.PendingSave;

        Assert.Equal(3, vm.ThemeIndex);
        Assert.Equal(AppearanceColors.Dark with { HighlightBackground = "#00B175" }, vm.DisplayColors);
        Assert.Equal("#00B175", vm.Palette.HighlightBackground);
        Assert.Equal(1, _service.AppearanceSaveCount);
        Assert.Equal("custom", _service.SavedAppearance!.Theme);
        Assert.Equal("#00B175", _service.SavedAppearance.Colors.HighlightBackground);
    }

    [Fact]
    public async Task Setting_the_same_color_does_not_switch_to_custom()
    {
        _service.Appearance = new AppearanceSettings("horizontal", 16, 5, true, "light");
        AppearanceViewModel vm = Create();
        vm.SaveDelay = TimeSpan.Zero;
        await vm.ActivateAsync(CancellationToken.None);

        vm.SetColor("text", AppearanceColors.Light.Text);   // 打开取色器时回填当前值
        await vm.PendingSave;

        Assert.Equal(1, vm.ThemeIndex);
        Assert.Equal(0, _service.AppearanceSaveCount);
    }

    [Fact]
    public async Task Scene_colors_show_until_edited_and_can_be_restored()
    {
        string dir = Path.Combine(Path.GetTempPath(), "suzu-scene-color-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(Path.Combine(dir, "scenes"));
        try
        {
            File.WriteAllText(Path.Combine(dir, "scenes", "mine.json"), """
                {"name":"自制","materials":{"p":{"base":"#102030","opacity":0.5},"s":{"base":"#000000","emission":{"color":"#35CDF7"}}},
                 "slots":{"panel":{"material":"p"},"selected":{"material":"s"}},"text":{"text":"#AAAAAA","selected":"#041019","badge":"#123456"}}
                """);
            _service.Status = (ControlStatus.Ok, _service.Status.Item2! with { UserDir = dir });
            var look = new AppearanceSettings("horizontal", 16, 5, true, "light");
            _service.Appearance = look with { Extras = look.Extras.With("scene_theme", "mine").With("color_ai_badge", "#FF0000") };
            AppearanceViewModel vm = Create();
            vm.SaveDelay = TimeSpan.FromMilliseconds(20);
            await vm.ActivateAsync(CancellationToken.None);

            // 色块显示场景自己的颜色；主题没写的沿用当前配色
            Assert.True(vm.SceneActive);
            Assert.False(vm.SceneMoves);
            Assert.Equal("#10203080", vm.DisplayColors.PanelBackground);
            Assert.Equal("#35CDF7", vm.DisplayColors.HighlightBackground);
            Assert.Equal("#041019", vm.DisplayColors.HighlightText);
            Assert.Equal(AppearanceColors.Light.Label, vm.DisplayColors.Label);
            Assert.Equal("#123456", vm.AiBadgeDisplayColor);
            Assert.Equal(AppearanceColors.Light.Label, vm.PagerDisplayColor);

            // 改一种颜色：其余保持场景的样子
            vm.SetColor("highlight_text", "#E8EBF7");
            await vm.PendingSave;
            AppearanceSettings saved = _service.SavedAppearance!;
            Assert.True(saved.Extras.Flag("scene_custom_colors"));
            Assert.Equal("custom", saved.Theme);
            Assert.Equal("#E8EBF7", saved.Colors.HighlightText);
            Assert.Equal("#10203080", saved.Colors.PanelBackground);
            Assert.Equal("#AAAAAA", saved.Colors.Text);
            Assert.Equal("#123456", vm.AiBadgeDisplayColor);
            Assert.True(vm.SceneRecolored);

            vm.ResetSceneColors();
            await vm.PendingSave;
            Assert.Equal("#041019", vm.DisplayColors.HighlightText);
            Assert.False(_service.SavedAppearance!.Extras.Flag("scene_custom_colors"));

            // 场景文件有误时按普通样式显示，相应设置恢复可见
            vm.SceneFailed = true;
            Assert.True(vm.SceneInactive);
        }
        finally
        {
            Directory.Delete(dir, true);
        }
    }

    [Fact]
    public async Task Scene_choice_saves_file_name_and_keeps_missing_theme()
    {
        string dir = Path.Combine(Path.GetTempPath(), "suzu-scene-vm-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(Path.Combine(dir, "scenes"));
        try
        {
            File.WriteAllText(Path.Combine(dir, "scenes", "mine.json"), """{"name":"自制"}""");
            _service.Status = (ControlStatus.Ok, _service.Status.Item2! with { UserDir = dir });
            var look = new AppearanceSettings("vertical", 20, 7, false, "system");
            _service.Appearance = look with { Extras = look.Extras.With("scene_theme", "gone") };
            AppearanceViewModel vm = Create();
            vm.SaveDelay = TimeSpan.FromMilliseconds(20);
            await vm.ActivateAsync(CancellationToken.None);

            // 文件不在了：仍显示原来的选择，不自动改成“无”
            Assert.Equal("gone", vm.SceneSummary);
            Assert.Equal(0, _service.AppearanceSaveCount);

            vm.SceneIndex = -1;   // 下拉框换列表时的中间值
            Assert.Equal("gone", vm.SceneSummary);
            vm.SceneIndex = vm.SceneChoices.ToList().IndexOf("自制");
            await vm.PendingSave;
            Assert.Equal("mine", _service.SavedAppearance!.Extras.Text("scene_theme"));

            vm.SceneIndex = 0;
            await vm.PendingSave;
            Assert.Equal("", _service.SavedAppearance!.Extras.Text("scene_theme"));
        }
        finally
        {
            Directory.Delete(dir, true);
        }
    }

    [Fact]
    public async Task Preset_sets_look_in_one_save_and_leaves_layout_and_fonts()
    {
        _service.Appearance = new AppearanceSettings("vertical", 20, 7, false, "system") { FontFamily = "楷体" };
        AppearanceViewModel vm = Create();
        vm.SaveDelay = TimeSpan.FromMilliseconds(20);
        await vm.ActivateAsync(CancellationToken.None);

        vm.ApplyPresetCommand.Execute(AppearancePreset.WeChat);
        await vm.PendingSave;

        Assert.Equal(1, _service.AppearanceSaveCount);
        AppearanceSettings saved = _service.SavedAppearance!;
        Assert.Equal("custom", saved.Theme);
        Assert.Equal("#00B175", saved.Colors.HighlightBackground);
        Assert.Equal(5, saved.CornerRadius);
        Assert.Equal(2, saved.ItemSpacing);
        Assert.False(saved.ShowPagination);
        Assert.Equal("vertical", saved.Layout);
        Assert.Equal(20, saved.FontSize);
        Assert.Equal("楷体", saved.FontFamily);
    }

    [Fact]
    public async Task Highlight_weight_follows_bold_until_set_and_keeps_old_switch_in_sync()
    {
        _service.Appearance = new AppearanceSettings("horizontal", 16, 5, true, "system") { BoldHighlight = true };
        AppearanceViewModel vm = Create();
        vm.SaveDelay = TimeSpan.FromMilliseconds(20);
        await vm.ActivateAsync(CancellationToken.None);

        Assert.Equal(400, vm.TextWeight);
        Assert.Equal(600, vm.HighlightWeight);   // 跟随：旧开关开着按 600
        Assert.Equal(400, vm.LabelWeight);

        vm.TextWeight = 300;
        Assert.Equal(300, vm.LabelWeight);       // 序号跟随候选文字

        vm.HighlightWeight = 520;                // 收到 50 的倍数，低于 600 时旧开关跟着关
        await vm.PendingSave;
        Assert.Equal(500, vm.HighlightWeight);
        AppearanceSettings saved = _service.SavedAppearance!;
        Assert.False(saved.BoldHighlight);
        Assert.Equal(500, saved.Extras.Number("highlight_font_weight"));
        Assert.Equal(300, saved.Extras.Number("font_weight"));
        Assert.Equal(0, saved.Extras.Number("label_font_weight"));

        vm.HighlightWeight = 750;
        await vm.PendingSave;
        Assert.True(_service.SavedAppearance!.BoldHighlight);
    }

    [Fact]
    public async Task Pager_shows_label_values_until_set_and_can_go_back()
    {
        _service.Appearance = new AppearanceSettings("horizontal", 16, 5, true, "light") { LabelFontSize = 12 };
        AppearanceViewModel vm = Create();
        vm.SaveDelay = TimeSpan.FromMilliseconds(20);
        await vm.ActivateAsync(CancellationToken.None);
        string label = vm.DisplayColors.Label;
        vm.SelectedElement = CanvasElement.Pager;
        ElementField Field(string title) => vm.ElementFields.Single(f => f.Title == title);
        (object, object, object, object) Look() => (Field("颜色").Get(), Field("字号").Get(), Field("字重").Get(), Field("箭头间距").Get());
        Assert.Equal((label, 12.0, 400.0, 0.0), Look());

        vm.LabelWeight = 600;
        Assert.Equal(600, vm.PagerWeight);
        Field("颜色").Set(label);   // 打开取色器时回填当前值
        Assert.False(vm.ElementChanged);

        Field("颜色").Set("#FF8800");
        Field("字号").Set(20.0);
        Field("字重").Set(300.0);
        Field("箭头间距").Set(6.0);
        await vm.PendingSave;
        Assert.Equal(label, vm.DisplayColors.Label);
        Assert.Equal("#FF8800", vm.PagerDisplayColor);
        Assert.Equal(6, _service.SavedAppearance!.Extras.Number("pager_spacing"));

        vm.ResetElement();
        await vm.PendingSave;
        Assert.False(vm.ElementChanged);
        Assert.Equal((label, 12.0, 600.0, 0.0), Look());
        Assert.Equal(-1, _service.SavedAppearance!.Extras.Number("pager_spacing"));
    }

    [Fact]
    public async Task Custom_colors_survive_switching_theme_away_and_back()
    {
        var custom = new AppearanceColors("#111111", "#222222", "#333333", "#444444", "#555555", "#666666");
        _service.Appearance = new AppearanceSettings("horizontal", 16, 5, true, "custom") { Colors = custom };
        AppearanceViewModel vm = Create();
        await vm.ActivateAsync(CancellationToken.None);

        vm.ThemeIndex = 1;
        Assert.Equal(AppearanceColors.Light, vm.DisplayColors);
        Assert.Equal(custom, vm.ToSettings().Colors);
        vm.ThemeIndex = 3;
        Assert.Equal(custom, vm.DisplayColors);
    }

    [Fact]
    public void Font_choices_list_default_first_and_keep_a_missing_selected_font()
    {
        AppearanceViewModel vm = Create();
        vm.FontFamily = "不存在的字体";
        vm.SetInstalledFonts(new[] { "微软雅黑", "Arial", "arial" });

        Assert.Equal(AppearanceViewModel.DefaultFontChoice, vm.FontChoices[0]);
        Assert.Contains("不存在的字体", vm.FontChoices);
        Assert.Equal(4, vm.FontChoices.Count);
        Assert.Equal("不存在的字体", vm.SelectedFontChoice);

        vm.SelectedFontChoice = AppearanceViewModel.DefaultFontChoice;
        Assert.Equal("", vm.FontFamily);
    }

    [Fact]
    public void Appearance_json_round_trips_and_old_files_get_defaults()
    {
        var s = new AppearanceSettings("vertical", 18, 7, false, "custom")
        {
            FontFamily = "霞鹜文楷",
            LabelFontSize = 12,
            BoldHighlight = true,
            Colors = new AppearanceColors("#111111", "#222222", "#333333", "#444444", "#555555", "#666666"),
            CornerRadius = 0,
            ItemHeight = 30,
            ItemPaddingX = 12,
            ItemSpacing = 3,
            PanelPaddingX = 5,
            PanelPaddingY = 3,
            ShowPagination = false,
        };
        string json = Services.SettingsService.SerializeAppearance(s);
        Assert.Contains("\"font_family\":\"霞鹜文楷\"", json);
        using (JsonDocument doc = JsonDocument.Parse(json))
        {
            Assert.Equal(s, Services.SettingsService.ParseAppearance(doc.RootElement));
        }

        using JsonDocument old = JsonDocument.Parse("{\"layout\":\"vertical\",\"font_size\":30,\"page_size\":5,\"theme\":\"neon\",\"show_comment\":true}");
        AppearanceSettings parsed = Services.SettingsService.ParseAppearance(old.RootElement);
        Assert.Equal(new AppearanceSettings("vertical", 24, 5, true, "system"), parsed);
    }
}

public class MigrationViewModelTests
{
    private readonly FakeSettingsService _service = new();
    private readonly RecordingFeedback _feedback = new();
    private readonly CountingBusy _busy = new();
    private readonly FakePickers _pickers = new();

    private MigrationViewModel Create() => new(_service, _feedback, _busy, _pickers);

    [Fact]
    public async Task Preview_with_files_enables_execute_then_execute_reports_counts()
    {
        _service.Preview = new MigrationPreviewInfo(3, 1, 0, false, 2048);
        _service.ExecuteResult = new MigrationExecuteResult(true, 2, 1, null);
        MigrationViewModel vm = Create();
        vm.SourceDir = @"C:\Rime";
        vm.OverwriteExisting = true;

        await vm.PreviewCommand.ExecuteAsync(null);

        Assert.True(vm.IsPreviewVisible);
        Assert.True(vm.CanStartMigration);
        Assert.Contains("找到 3 个词库（约 2.0 KB），其中 1 个", vm.PreviewSummary);
        Assert.Equal("找到 3 个词库", _feedback.Last.Title);

        await vm.ExecuteCommand.ExecuteAsync(null);

        Assert.Equal((@"C:\Rime", true), _service.ExecutedWith);
        Assert.Equal(FeedbackSeverity.Success, _feedback.Last.Severity);
        Assert.Equal("已导入 2 个词库，跳过 1 个", _feedback.Last.Title);
        Assert.Equal(0, _busy.Active);
    }

    [Fact]
    public async Task Preview_that_needs_sync_export_disables_execute()
    {
        _service.Preview = new MigrationPreviewInfo(0, 0, 2, true, 0);
        MigrationViewModel vm = Create();

        await vm.PreviewCommand.ExecuteAsync(null);

        Assert.True(vm.IsPreviewVisible);
        Assert.False(vm.CanStartMigration);
        Assert.Contains("小狼毫有 2 个词库还没有导出", vm.PreviewSummary);
        Assert.Equal(FeedbackSeverity.Warning, _feedback.Last.Severity);
    }

    [Fact]
    public async Task Preview_with_zero_files_disables_execute()
    {
        _service.Preview = new MigrationPreviewInfo(0, 0, 0, false, 0);
        MigrationViewModel vm = Create();

        await vm.PreviewCommand.ExecuteAsync(null);

        Assert.False(vm.CanStartMigration);
        Assert.Equal("没有可导入的词库", _feedback.Last.Title);
    }

    [Fact]
    public async Task Preview_without_result_hides_card_and_warns()
    {
        _service.Preview = null;
        MigrationViewModel vm = Create();
        vm.IsPreviewVisible = true;

        await vm.PreviewCommand.ExecuteAsync(null);

        Assert.False(vm.IsPreviewVisible);
        Assert.Equal("这个目录里没有小狼毫数据", _feedback.Last.Title);
    }

    [Fact]
    public async Task Empty_source_dir_warns_without_calling_service()
    {
        MigrationViewModel vm = Create();
        vm.SourceDir = "   ";

        await vm.PreviewCommand.ExecuteAsync(null);

        Assert.Equal("请先选择小狼毫的数据目录", _feedback.Last.Title);
        Assert.Equal(0, _busy.Begun);
    }

    [Fact]
    public async Task Service_exception_is_reported_through_feedback_and_busy_is_released()
    {
        _service.ThrowOnPreview = new InvalidOperationException("管道断开");
        MigrationViewModel vm = Create();

        await vm.PreviewCommand.ExecuteAsync(null);

        Assert.Equal(FeedbackSeverity.Error, _feedback.Last.Severity);
        Assert.Equal("管道断开", _feedback.Last.Message);
        Assert.Equal(0, _busy.Active);
    }

    [Fact]
    public async Task Execute_failure_shows_server_error()
    {
        _service.ExecuteResult = new MigrationExecuteResult(false, 0, 0, "磁盘已满");
        MigrationViewModel vm = Create();

        await vm.ExecuteCommand.ExecuteAsync(null);

        Assert.Equal("导入没有完成", _feedback.Last.Title);
        Assert.Equal("磁盘已满", _feedback.Last.Message);
    }

    [Fact]
    public async Task Browse_sets_source_dir_only_when_a_folder_was_picked()
    {
        MigrationViewModel vm = Create();
        string original = vm.SourceDir;

        await vm.BrowseCommand.ExecuteAsync(null);
        Assert.Equal(original, vm.SourceDir);

        _pickers.Folder = @"D:\Rime";
        await vm.BrowseCommand.ExecuteAsync(null);
        Assert.Equal(@"D:\Rime", vm.SourceDir);
    }
}

public class DynamicSettingsViewModelTests
{
    private readonly FakeSettingsService _service = new();
    private readonly RecordingFeedback _feedback = new();
    private readonly CountingBusy _busy = new();
    private readonly FakeStatusSource _status = new();

    private DynamicSettingsViewModel Create(bool safeOnly) => new(_service, _feedback, _busy, _status, safeOnly);

    private static JsonElement Json(string text) => JsonDocument.Parse(text).RootElement.Clone();

    [Fact]
    public async Task Reset_input_defaults_only_sends_fuzzy_switch_and_keeps_ai_penalty()
    {
        const string toggle = "llm_rerank/unified/fp";
        const string penalty = "suzu_ai/fuzzy_penalty";
        _service.Settings = (
            new List<SettingFieldMeta>
            {
                new("模糊音", toggle, "bool", 0, 1, 1, "AI 模糊音增强", "", true, Default: 0),
                new("AI 排序", penalty, "float", 0, 10, 0.1, "模糊音候选扣分", "", false, Default: 3),
            },
            new Dictionary<string, JsonElement> { [toggle] = Json("true"), [penalty] = Json("0") });
        var input = Create(safeOnly: true);
        await input.ActivateAsync(CancellationToken.None);
        await input.ResetDefaultsCommand.ExecuteAsync(null);
        Assert.Single(_service.SavedChanges!);
        Assert.Equal(false, _service.SavedChanges![toggle]);

        var ai = Create(safeOnly: false);
        await ai.ActivateAsync(CancellationToken.None);
        Assert.Equal(0, Assert.IsType<NumberFieldViewModel>(Assert.Single(ai.Fields)).Number);
    }

    [Fact]
    public async Task Fuzzy_pairs_show_as_checkboxes_in_the_preference_card()
    {
        var paths = new[] { "llm_rerank/unified/fp", "suzu_fuzzy/nl", "suzu_fuzzy/rl", "suzu_fuzzy/fh" };
        var metas = paths.Select(p => new SettingFieldMeta("模糊音", p, "bool", 0, 1, 1, p, "", true)).ToList();
        metas.Add(new SettingFieldMeta("输入编辑", "x.flag", "bool", 0, 1, 1, "x", "", true));
        _service.Settings = (metas, metas.ToDictionary(m => m.Path, _ => Json("false")));
        var vm = Create(safeOnly: true);
        await vm.ActivateAsync(CancellationToken.None);

        Assert.Equal(5, vm.Fields.Count);   // 保存、恢复默认仍按全部字段
        Assert.Equal(new[] { "llm_rerank/unified/fp", "x.flag" }, vm.DisplayFields.Select(f => f.Path));
        var host = Assert.IsType<BoolFieldViewModel>(vm.DisplayFields[0]);
        Assert.Equal(paths.Skip(1), host.InlineOptions.Select(o => o.Path));
        Assert.False(((BoolFieldViewModel)vm.DisplayFields[1]).HasInlineOptions);
    }

    [Fact]
    public async Task Fuzzy_pairs_without_preference_card_stay_separate_cards()
    {
        var metas = new List<SettingFieldMeta>
        {
            new("模糊音", "suzu_fuzzy/nl", "bool", 0, 1, 1, "n", "", true),
            new("模糊音", "suzu_fuzzy/rl", "bool", 0, 1, 1, "r", "", true),
        };
        _service.Settings = (metas, metas.ToDictionary(m => m.Path, _ => Json("false")));
        var vm = Create(safeOnly: true);
        await vm.ActivateAsync(CancellationToken.None);

        Assert.Equal(new[] { "suzu_fuzzy/nl", "suzu_fuzzy/rl" }, vm.DisplayFields.Select(f => f.Path));
        Assert.All(vm.DisplayFields, f => Assert.False(((BoolFieldViewModel)f).HasInlineOptions));
    }

    private void SeedFields()
    {
        var fields = new List<SettingFieldMeta>
        {
            new("基础", "a.flag", "bool", 0, 1, 1, "开关", "说明", true),
            new("基础", "a.count", "int", 1, 10, 1, "数量", "", true),
            new("高级", "b.weight", "double", 0, 1, 0.1, "权重", "", true),
            new("AI", "c.ai", "int", 0, 5, 1, "AI 项", "", false),
        };
        var values = new Dictionary<string, JsonElement>
        {
            ["a.flag"] = Json("true"),
            ["a.count"] = Json("4"),
            ["b.weight"] = Json("0.5"),
        };
        _service.Settings = (fields, values);
    }

    [Fact]
    public async Task Activate_builds_one_view_model_per_field_kind_with_group_headers()
    {
        SeedFields();
        DynamicSettingsViewModel vm = Create(safeOnly: true);

        await vm.ActivateAsync(CancellationToken.None);

        Assert.Equal(3, vm.Fields.Count);
        var flag = Assert.IsType<BoolFieldViewModel>(vm.Fields[0]);
        Assert.True(flag.IsOn);
        Assert.Equal("基础", flag.GroupHeader);
        Assert.True(flag.HasHelp);
        var count = Assert.IsType<NumberFieldViewModel>(vm.Fields[1]);
        Assert.Equal(4, count.Number);
        Assert.False(count.HasGroupHeader);
        Assert.Equal("高级", vm.Fields[2].GroupHeader);
    }

    [Fact]
    public async Task Reactivate_keeps_the_list_and_swaps_only_when_fields_change()
    {
        SeedFields();
        DynamicSettingsViewModel vm = Create(safeOnly: true);
        await vm.ActivateAsync(CancellationToken.None);
        var old = vm.Fields;
        int oldChanges = 0;
        old.CollectionChanged += (_, _) => oldChanges++;

        // 字段没变：同一个列表，控件不重建
        await vm.ActivateAsync(CancellationToken.None);
        Assert.Same(old, vm.Fields);

        // 字段变了：换新列表，旧列表不动（原地清空曾让 XAML 崩溃）
        _service.Settings = (_service.Settings.Item1.Take(2).ToList(), _service.Settings.Item2);
        await vm.ActivateAsync(CancellationToken.None);
        Assert.NotSame(old, vm.Fields);
        Assert.Equal(2, vm.Fields.Count);
        Assert.Equal(3, old.Count);
        Assert.Equal(0, oldChanges);
    }

    [Fact]
    public async Task Ai_page_only_shows_unsafe_fields_and_has_ai_header()
    {
        SeedFields();
        DynamicSettingsViewModel vm = Create(safeOnly: false);
        _status.CurrentStatus = FakeSettingsService.Info("writer", aiState: 4);

        await vm.ActivateAsync(CancellationToken.None);

        Assert.True(vm.ShowAiHeader);
        Assert.Single(vm.Fields);
        Assert.Equal("c.ai", vm.Fields[0].Path);
        Assert.True(vm.CanResetBreaker);
        Assert.True(vm.AiEnabled);
        Assert.Empty(_service.Calls);
    }

    [Fact]
    public async Task Reset_defaults_restores_every_field_on_the_page_and_saves_once()
    {
        var fields = new List<SettingFieldMeta>
        {
            new("AI", "c.gate", "double", 0, 5, 0.1, "门控", "", false, Default: 1.5),
            new("AI", "c.topk", "int", 1, 40, 1, "候选数", "", false, Default: 10),
            new("AI", "c.split", "bool", 0, 1, 1, "两阶段", "", false, Default: 1),
        };
        var values = new Dictionary<string, JsonElement>
        {
            ["c.gate"] = Json("3.0"),
            ["c.topk"] = Json("10"),
            ["c.split"] = Json("false"),
        };
        _service.Settings = (fields, values);
        DynamicSettingsViewModel vm = Create(safeOnly: false);
        await vm.ActivateAsync(CancellationToken.None);
        Assert.True(vm.CanResetDefaults);

        await vm.ResetDefaultsCommand.ExecuteAsync(null);

        Assert.Equal(1.5, ((NumberFieldViewModel)vm.Fields[0]).Number);
        Assert.True(((BoolFieldViewModel)vm.Fields[2]).IsOn);
        Assert.NotNull(_service.SavedChanges);
        Assert.Equal(2, _service.SavedChanges!.Count);   // 候选数本来就是默认值，不重发
        Assert.Equal(1.5, _service.SavedChanges["c.gate"]);
        Assert.Equal(true, _service.SavedChanges["c.split"]);
        Assert.False(vm.CanResetDefaults);
        Assert.Empty(_feedback.Items);
    }

    private async Task<DynamicSettingsViewModel> LoadedAsync()
    {
        SeedFields();
        DynamicSettingsViewModel vm = Create(safeOnly: true);
        vm.SaveDelay = TimeSpan.Zero;
        await vm.ActivateAsync(CancellationToken.None);
        return vm;
    }

    [Fact]
    public async Task Loading_values_does_not_save()
    {
        DynamicSettingsViewModel vm = await LoadedAsync();
        await vm.PendingSave;

        Assert.Null(_service.SavedChanges);
    }

    [Fact]
    public async Task Toggle_change_saves_only_that_field_and_takes_effect_immediately()
    {
        DynamicSettingsViewModel vm = await LoadedAsync();

        ((BoolFieldViewModel)vm.Fields[0]).IsOn = false;
        await vm.PendingSave;

        Assert.NotNull(_service.SavedChanges);
        Assert.Single(_service.SavedChanges!);
        Assert.Equal(false, _service.SavedChanges!["a.flag"]);
        Assert.Empty(_feedback.Items);   // 保存成功不弹提示
    }

    [Fact]
    public async Task Integer_field_is_rounded_and_unchanged_fields_are_not_sent_again()
    {
        DynamicSettingsViewModel vm = await LoadedAsync();

        ((NumberFieldViewModel)vm.Fields[1]).Number = 4.6;
        await vm.PendingSave;
        Assert.Equal(5L, _service.SavedChanges!["a.count"]);
        Assert.Equal((FeedbackSeverity.Success, "已保存", "数量 5"), _feedback.Last);

        _service.SavedChanges = null;
        ((NumberFieldViewModel)vm.Fields[1]).Number = 5;
        await vm.PendingSave;
        Assert.Null(_service.SavedChanges);
    }

    [Fact]
    public async Task Cleared_number_box_is_marked_and_not_saved()
    {
        DynamicSettingsViewModel vm = await LoadedAsync();
        var count = (NumberFieldViewModel)vm.Fields[1];

        count.Number = double.NaN;
        await vm.PendingSave;

        Assert.Null(_service.SavedChanges);
        Assert.Equal("请输入有效数值", count.ErrorMessage);
        Assert.DoesNotContain(_feedback.Items, item => item.Severity == FeedbackSeverity.Success);
    }

    [Fact]
    public async Task Out_of_range_number_is_marked_and_not_saved_or_clamped()
    {
        DynamicSettingsViewModel vm = await LoadedAsync();
        var count = (NumberFieldViewModel)vm.Fields[1];

        count.Number = 72;   // 范围 1～10：不夹到 10，不保存
        await vm.PendingSave;

        Assert.Null(_service.SavedChanges);
        Assert.Equal(72, count.Number);
        Assert.Equal("超出范围 1～10", count.ErrorMessage);

        count.Number = 0;
        await vm.PendingSave;
        Assert.Null(_service.SavedChanges);

        count.Number = 6;
        await vm.PendingSave;
        Assert.Equal(6L, _service.SavedChanges!["a.count"]);
        Assert.False(count.HasError);
    }

    [Fact]
    public async Task Rejected_save_maps_field_errors_and_keeps_input()
    {
        _service.SettingsSaveResult = new SaveResult(false, "x", new Dictionary<string, string> { ["b.weight"] = "必须小于 0.4" });
        DynamicSettingsViewModel vm = await LoadedAsync();
        var weight = (NumberFieldViewModel)vm.Fields[2];

        weight.Number = 0.9;
        await vm.PendingSave;

        Assert.Equal("必须小于 0.4", weight.ErrorMessage);
        Assert.Equal(0.9, weight.Number);
        Assert.False(vm.Fields[0].HasError);
        Assert.Equal("设置没有保存", _feedback.Last.Title);
        Assert.Equal(FeedbackSeverity.Error, _feedback.Last.Severity);
    }

    [Fact]
    public async Task Missing_value_falls_back_to_field_default()
    {
        _service.Settings = (
            new List<SettingFieldMeta> { new("AI", "x.top", "float", 0, 10, 0.1, "首位门控", "", false, Default: 1.5) },
            new Dictionary<string, JsonElement>());
        DynamicSettingsViewModel vm = Create(safeOnly: false);

        await vm.ActivateAsync(CancellationToken.None);

        Assert.Equal(1.5, ((NumberFieldViewModel)vm.Fields[0]).Number);
    }

    [Fact]
    public async Task Toggling_ai_calls_service_but_binding_from_status_does_not()
    {
        DynamicSettingsViewModel vm = Create(safeOnly: false);
        vm.BindAiStatus(FakeSettingsService.Info("writer", aiState: 0));
        Assert.False(vm.AiEnabled);
        Assert.Empty(_service.Calls);

        vm.AiEnabled = true;
        await Task.Yield();

        Assert.Equal(new[] { "ai.set_enabled:True" }, _service.Calls);
        Assert.Empty(_feedback.Items);   // 成功时开关本身就是结果，不弹提示
    }

    [Fact]
    public async Task Error_without_matching_field_is_shown_in_the_banner()
    {
        _service.SettingsSaveResult = new SaveResult(false, "Validation", new Dictionary<string, string> { ["error"] = "当前会话为只读实例，无法修改设置" });
        DynamicSettingsViewModel vm = await LoadedAsync();

        ((NumberFieldViewModel)vm.Fields[1]).Number = 6;
        await vm.PendingSave;

        Assert.Equal("设置没有保存", _feedback.Last.Title);
        Assert.Equal("当前会话为只读实例，无法修改设置", _feedback.Last.Message);
        Assert.All(vm.Fields, f => Assert.False(f.HasError));
    }

    [Fact]
    public async Task Saves_never_overlap_and_the_last_value_wins()
    {
        DynamicSettingsViewModel vm = await LoadedAsync();
        var gate = new TaskCompletionSource();
        _service.SaveBlocker = () => gate.Task;
        var count = (NumberFieldViewModel)vm.Fields[1];

        count.Number = 5;
        Task first = vm.PendingSave;
        count.Number = 7;
        Task second = vm.PendingSave;
        Assert.Equal(1, _service.SavesInFlight);

        gate.SetResult();
        await first;
        await second;

        Assert.Equal(1, _service.MaxSavesInFlight);
        Assert.Equal(7, Convert.ToDouble(_service.SaveHistory[^1]["a.count"]));
    }

    [Fact]
    public async Task Failed_ai_toggle_springs_back_when_status_is_unknown()
    {
        _service.AiResult = (false, "no model");
        DynamicSettingsViewModel vm = Create(safeOnly: false);
        vm.BindAiStatus(FakeSettingsService.Info("writer", aiState: 0));
        _status.CurrentStatus = null;

        await vm.SetAiEnabledAsync(true);

        Assert.False(vm.AiEnabled);
    }

    [Fact]
    public async Task Ai_toggle_rebinds_from_refreshed_status()
    {
        DynamicSettingsViewModel vm = Create(safeOnly: false);
        _status.CurrentStatus = FakeSettingsService.Info("writer", aiState: 3);

        await vm.SetAiEnabledAsync(true);

        Assert.True(vm.AiEnabled);
        Assert.Contains(_status.CurrentStatus.AiLabel, vm.AiStatusSummary);
    }

    [Fact]
    public async Task Ai_toggle_failure_is_a_warning_with_server_message()
    {
        _service.AiResult = (false, "no model");
        DynamicSettingsViewModel vm = Create(safeOnly: false);

        await vm.SetAiEnabledAsync(true);

        Assert.Equal(FeedbackSeverity.Warning, _feedback.Last.Severity);
        Assert.Equal("AI 状态更新失败", _feedback.Last.Title);
        Assert.Equal("no model", _feedback.Last.Message);
    }
}

public class ShellViewModelTests
{
    private readonly FakeSettingsService _service = new();

    [Fact]
    public async Task Refresh_status_sets_badge_and_warns_when_disconnected()
    {
        var shell = new ShellViewModel(_service);

        await shell.RefreshStatusAsync();
        Assert.Equal("服务在线", shell.ConnectionBadge);
        Assert.NotNull(shell.CurrentStatus);
        Assert.False(shell.IsBusy);

        _service.Status = (ControlStatus.ConnectFailed, null);
        await shell.RefreshStatusAsync();

        Assert.Equal("服务未连接", shell.ConnectionBadge);
        Assert.Null(shell.CurrentStatus);
        Assert.True(shell.IsFeedbackOpen);
        Assert.Equal(FeedbackSeverity.Warning, shell.FeedbackSeverity);
        Assert.Equal("输入法服务未运行", shell.FeedbackTitle);
    }

    [Fact]
    public async Task Offline_warning_survives_page_switch_and_page_feedback_is_a_toast()
    {
        var shell = new ShellViewModel(_service);
        var page = new ProbePage(shell, shell);
        shell.RegisterSections(new[] { new NavSection("p", "页", "s", page) });

        _service.Status = (ControlStatus.ConnectFailed, null);
        await shell.RefreshStatusAsync();
        await shell.SelectSectionAsync("p");
        Assert.True(shell.IsFeedbackOpen);
        Assert.Equal("输入法服务未运行", shell.FeedbackTitle);

        _service.Status = (ControlStatus.Ok, FakeSettingsService.Info("writer"));
        await shell.RefreshStatusAsync();
        shell.Show(FeedbackSeverity.Success, "页面提示", "");
        Assert.Equal("页面提示", shell.ToastText);
        Assert.Equal(1, shell.ToastSerial);
        await shell.SelectSectionAsync("p");
        Assert.False(shell.IsFeedbackOpen);
    }

    [Fact]
    public async Task Read_only_role_shows_session_badge()
    {
        _service.Status = (ControlStatus.Ok, FakeSettingsService.Info("reader"));
        var shell = new ShellViewModel(_service);

        await shell.RefreshStatusAsync();

        Assert.Equal("只读会话", shell.ConnectionBadge);
    }

    [Fact]
    public void Busy_is_reference_counted()
    {
        var shell = new ShellViewModel(_service);
        IDisposable a = shell.Begin();
        IDisposable b = shell.Begin();
        Assert.True(shell.IsBusy);
        Assert.False(shell.RefreshCommand.CanExecute(null));

        a.Dispose();
        a.Dispose();
        Assert.True(shell.IsBusy);

        b.Dispose();
        Assert.False(shell.IsBusy);
        Assert.True(shell.RefreshCommand.CanExecute(null));
    }

    [Fact]
    public async Task Selecting_a_section_sets_title_page_and_cancels_previous_activation()
    {
        var shell = new ShellViewModel(_service);
        var slow = new ProbePage(shell, shell) { WaitForGate = true };
        var fast = new ProbePage(shell, shell);
        shell.RegisterSections(new[]
        {
            new NavSection("slow", "慢页", "s", slow),
            new NavSection("fast", "快页", "f", fast),
        });

        Task first = shell.SelectSectionAsync("slow");
        Assert.Same(slow, shell.CurrentPage);
        Assert.Equal("慢页", shell.PageTitle);

        await shell.SelectSectionAsync("fast");
        Assert.Same(fast, shell.CurrentPage);

        slow.Gate.SetResult();
        await first;
        Assert.True(slow.WasCanceled);
        Assert.False(fast.WasCanceled);
    }

    [Fact]
    public async Task Page_exception_during_activation_becomes_feedback()
    {
        var shell = new ShellViewModel(_service);
        var boom = new ProbePage(shell, shell) { Throw = new InvalidOperationException("加载失败") };
        shell.RegisterSections(new[] { new NavSection("boom", "t", "s", boom) });

        await shell.SelectSectionAsync("boom");

        Assert.Equal(FeedbackSeverity.Error, shell.ToastSeverity);
        Assert.Contains("加载失败", shell.ToastText);
        Assert.False(shell.IsFeedbackOpen);   // 一次性的操作提示走浮动通知，不占横幅
    }

    private sealed class ProbePage : PageViewModelBase
    {
        public ProbePage(Services.IFeedbackService feedback, Services.IBusyService busy) : base(feedback, busy) { }

        public TaskCompletionSource Gate { get; } = new();
        public bool WaitForGate { get; init; }
        public bool WasCanceled { get; private set; }
        public Exception? Throw { get; init; }

        protected override async Task OnActivateAsync(CancellationToken cancellationToken)
        {
            if (Throw != null) throw Throw;
            if (WaitForGate) await Gate.Task;
            WasCanceled = cancellationToken.IsCancellationRequested;
        }
    }
}

public class ModelsViewModelTests
{
    private readonly FakeSettingsService _service = new();
    private readonly RecordingFeedback _feedback = new();
    private readonly CountingBusy _busy = new();
    private readonly FakePickers _pickers = new();
    private readonly FakeStatusSource _status = new() { CurrentStatus = FakeSettingsService.Info("writer") };
    private readonly FakeModelDownloadService _downloader = new();

    private ModelsViewModel Create() => new(_service, _feedback, _busy, _pickers, _status, _downloader);

    // 切页时旧页面的 ItemsRepeater 还挂在旧列表上，原地 Clear 曾让设置程序崩溃。目录变了要换新列表，旧列表不动；
    // 目录没变就保留现有卡片，再次进入本页时不闪。
    [Fact]
    public async Task Reload_keeps_cards_when_unchanged_and_swaps_in_a_new_list_when_changed()
    {
        _service.Models = new List<ModelCatalogItem>
        {
            new("PG200", "Suzu-UER6-PG200", "suzu-uer6-pg200.q8_0.gguf", 52_811_488, false, false),
        };
        ModelsViewModel vm = Create();
        await vm.ActivateAsync(CancellationToken.None);
        var old = vm.Items;
        int oldChanges = 0;
        old.CollectionChanged += (_, _) => oldChanges++;

        await vm.ActivateAsync(CancellationToken.None);
        Assert.Same(old, vm.Items);

        _service.Models = new List<ModelCatalogItem>
        {
            new("PG200", "Suzu-UER6-PG200", "suzu-uer6-pg200.q8_0.gguf", 52_811_488, true, true),
        };
        await vm.ActivateAsync(CancellationToken.None);
        Assert.NotSame(old, vm.Items);
        Assert.Single(vm.Items);
        Assert.Single(old);
        Assert.Equal(0, oldChanges);
    }

    [Fact]
    public async Task Online_model_download_installs_and_reports_success()
    {
        _service.Models = new List<ModelCatalogItem>
        {
            new("PG200", "Suzu-UER6-PG200", "suzu-uer6-pg200.q8_0.gguf", 52_811_488, false, false,
                Repo: "IzumiThe3rd/Suzu-UER6-PG200", Revision: "92cf37828600d7254b4cf91124edd8a1a5e5c4d8", VocabSizeBytes: 20573),
        };
        ModelsViewModel vm = Create();
        await vm.ActivateAsync(CancellationToken.None);

        Assert.Single(vm.Items);
        Assert.True(vm.Items[0].CanDownload);

        await vm.Items[0].DownloadCommand.ExecuteAsync(null);

        Assert.Equal(1, _downloader.DownloadModelCalls);
        Assert.Equal(FeedbackSeverity.Success, _feedback.Last.Severity);
        Assert.Contains("已下载", _feedback.Last.Title);
    }

    [Fact]
    public async Task Grammar_download_and_import_update_status()
    {
        ModelsViewModel vm = Create();
        await vm.ActivateAsync(CancellationToken.None);
        Assert.False(vm.GrammarInstalled);

        await vm.DownloadGrammarCommand.ExecuteAsync(null);
        Assert.Equal(1, _downloader.DownloadGrammarCalls);
        Assert.True(vm.GrammarInstalled);
        Assert.Equal("已安装", vm.GrammarStatusText);

        _pickers.GrammarFile = "C:\\tmp\\wanxiang-lts-zh-hans.gram";
        await vm.ImportGrammarCommand.ExecuteAsync(null);
        Assert.Equal(1, _downloader.ImportGrammarCalls);
        Assert.Equal(FeedbackSeverity.Success, _feedback.Last.Severity);
    }
}

public class SettingsDescribeContractTests
{
    // 与 input-core/src/settings/settings.cpp 的 describe_json 输出同形。
    private const string CoreDescribe =
        "[{\"key\":\"llm_rerank/unified/top_gate\",\"group\":\"AI 排序\",\"type\":\"float\",\"label\":\"首位门控\"," +
        "\"help\":\"h\",\"default\":1.5,\"min\":0,\"max\":10,\"step\":0.1}," +
        "{\"key\":\"suzu_fix/cursor_swap\",\"group\":\"编辑\",\"type\":\"bool\",\"label\":\"光标换词\"," +
        "\"help\":\"h\",\"default\":true,\"safe\":true}]";

    [Fact]
    public void Core_describe_json_keeps_field_keys_and_defaults()
    {
        List<SettingFieldMeta> fields = SuzuSettings.Services.SettingsService.ParseFieldsJson(CoreDescribe);

        Assert.Equal(2, fields.Count);
        Assert.Equal("llm_rerank/unified/top_gate", fields[0].Path);
        Assert.Equal(1.5, fields[0].Default);
        Assert.False(fields[0].Safe);
        Assert.Equal("suzu_fix/cursor_swap", fields[1].Path);
        Assert.Equal("bool", fields[1].Type);
        Assert.Equal(1, fields[1].Default);
        Assert.True(fields[1].Safe);
    }
}
