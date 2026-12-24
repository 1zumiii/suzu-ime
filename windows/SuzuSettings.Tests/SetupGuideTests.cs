using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

public class SetupGuideTests
{
    private bool _listed;
    private bool _addWorks = true;
    private int _addCalls;

    private SetupGuideViewModel Create(ModelsViewModel? models = null) =>
        new(models, () => _listed, () =>
        {
            _addCalls++;
            if (_addWorks) _listed = true;
            return _addWorks;
        });

    [Fact]
    public void Steps_go_forward_and_back_with_matching_buttons()
    {
        SetupGuideViewModel vm = Create();

        Assert.True(vm.IsInputStep);
        Assert.Equal("第 1 步，共 3 步", vm.StepCaption);
        Assert.Equal("继续", vm.PrimaryButtonText);
        Assert.Equal("", vm.SecondaryButtonText);   // 第一步不显示“上一步”
        Assert.Equal("必需", vm.InputRailStatus);

        Assert.True(vm.Advance());
        Assert.True(vm.IsSchemeStep);
        Assert.Equal("继续", vm.PrimaryButtonText);

        Assert.True(vm.Advance());
        Assert.True(vm.IsModelStep);
        Assert.Equal("完成", vm.PrimaryButtonText);
        Assert.Equal("上一步", vm.SecondaryButtonText);
        Assert.False(vm.Advance());   // 最后一步：主按钮关闭对话框

        vm.Back();
        Assert.True(vm.IsSchemeStep);
        vm.Back();
        Assert.True(vm.IsInputStep);
    }

    [Fact]
    public void Already_listed_opens_on_input_scheme()
    {
        _listed = true;   // 全新安装时安装程序已经添加好
        SetupGuideViewModel vm = Create();

        Assert.True(vm.IsSchemeStep);
        Assert.Equal("已添加", vm.InputRailStatus);
    }

    [Fact]
    public void Adding_moves_on_and_failure_keeps_the_manual_steps()
    {
        _addWorks = false;
        SetupGuideViewModel vm = Create();
        vm.AddInputCommand.Execute(null);
        Assert.True(vm.IsInputStep);
        Assert.True(vm.InputNotListed);
        Assert.True(vm.HasAddError);

        _addWorks = true;
        vm.AddInputCommand.Execute(null);
        Assert.Equal(2, _addCalls);
        Assert.True(vm.InputListed);
        Assert.False(vm.HasAddError);
        Assert.True(vm.IsSchemeStep);
    }

    [Fact]
    public async Task Added_in_windows_settings_is_picked_up_by_polling()
    {
        SetupGuideViewModel vm = Create();
        _listed = true;   // 用户在系统设置里加了
        await vm.PollAsync();

        Assert.True(vm.InputListed);
        Assert.True(vm.IsSchemeStep);
    }

    [Fact]
    public async Task Preset_can_be_used_from_the_guide()
    {
        var pleroma = new FakePleromaService
        {
            Library = new PleromaLibrary
            {
                Dir = "C:\\user\\pleroma",
                Models = new()
                {
                    new() { Id = "sophia", Title = "Suzu-Pleroma-Sophia", Available = true },
                    new() { Id = "nous", Title = "Suzu-Pleroma-Nous", Role = "expert", Available = true },
                    new() { Id = "chat", Title = "Suzu-Pleroma-Chat", Role = "expert", Available = false },
                },
                Presets = new()
                {
                    new() { Id = "tech", DisplayName = "技术增强", A = "sophia", B = "nous", WeightA = 0.4 },
                    // 缺的模型没有下载地址：用不了，不列出
                    new() { Id = "chat", DisplayName = "聊天", A = "sophia", B = "chat", WeightA = 0.5 },
                },
            },
        };
        var service = new FakeSettingsService
        {
            Models = new List<ModelCatalogItem> { new("PG200", "Suzu-UER6-PG200", "a.gguf", 1, true, true) },
        };
        var models = new ModelsViewModel(service, new RecordingFeedback(), new CountingBusy(), new FakePickers(),
            new FakeStatusSource { CurrentStatus = FakeSettingsService.Info("writer") }, new FakeModelDownloadService(), pleroma);
        await models.ActivateAsync(CancellationToken.None);

        _listed = true;
        SetupGuideViewModel vm = Create(models);

        Assert.True(vm.UseSyzygy);   // 同 Mac：默认展示联合推理
        Assert.Equal(new[] { "技术增强" }, vm.PresetChoices.Select(c => c.Name));
        Assert.Equal(0, vm.PresetIndex);
        Assert.Equal("Sophia 40% + Nous 60% · 已下载", vm.PresetDetail);
        Assert.True(vm.ShowPresetUse);
        Assert.True(vm.ModelReady);   // “模型”页的 PG200 在用

        await vm.UsePresetCommand.ExecuteAsync(null);

        Assert.True(pleroma.Enabled);
        Assert.Equal(("sophia", "nous", 0.4), (pleroma.IdA, pleroma.IdB, pleroma.WeightA));
        Assert.True(vm.PresetIsCurrent);
        Assert.False(vm.ShowPresetUse);
        vm.Detach();
    }

    [Fact]
    public async Task Guide_loads_catalogs_when_service_recovers_after_initial_read()
    {
        var service = new FakeSettingsService { Models = null };
        var pleroma = new FakePleromaService { LibraryAvailable = false };
        var models = new ModelsViewModel(service, new RecordingFeedback(), new CountingBusy(), new FakePickers(),
            new FakeStatusSource { CurrentStatus = FakeSettingsService.Info("writer") },
            new FakeModelDownloadService(), pleroma);
        await models.ActivateAsync(CancellationToken.None);
        SetupGuideViewModel vm = Create(models);
        try
        {
            Assert.Empty(vm.PresetChoices);
            Assert.Null(vm.FeaturedModel);
            service.Models = new() { new("PG200", "Suzu-UER6-PG200", "a.gguf", 1, true, true) };
            pleroma.LibraryAvailable = true;
            pleroma.Library = new()
            {
                Models = new()
                {
                    new() { Id = "pg200", Available = true },
                    new() { Id = "sophia", Available = true },
                },
                Presets = new()
                {
                    new() { Id = "general", DisplayName = "综合增强", A = "pg200", B = "sophia", WeightA = 0.4 },
                },
            };

            await vm.PollAsync();

            Assert.Equal("综合增强", Assert.Single(vm.PresetChoices).Name);
            Assert.Equal("PG200", vm.FeaturedModel?.Item.Id);
        }
        finally
        {
            vm.Detach();
        }
    }

    [Fact]
    public void Guide_pops_once_per_revision()
    {
        string dir = Path.Combine(Path.GetTempPath(), "suzu-guide-" + Guid.NewGuid().ToString("N"));
        try
        {
            var state = new SetupGuideState(dir);
            Assert.True(state.NeedsShow());   // 升级后第一次打开
            state.MarkShown();
            Assert.False(new SetupGuideState(dir).NeedsShow());

            File.WriteAllText(Path.Combine(dir, "setup_guide.txt"), "0");   // 看过的是旧版引导
            Assert.True(state.NeedsShow());
        }
        finally
        {
            if (Directory.Exists(dir)) Directory.Delete(dir, true);
        }
    }

    [Fact]
    public void Requested_start_step_wins()
    {
        SetupGuideViewModel vm = new(null, () => false, () => false, startStep: SetupGuideViewModel.ModelStep);
        Assert.True(vm.IsModelStep);
    }

    [Theory]
    [InlineData("Suzu-Pleroma-Sophia", "通用模型（日常口语）", "Sophia", "Sophia（通用模型）")]
    [InlineData("Suzu-Pleroma-Nous-Mix", "均衡技术专家（兼顾技术与日常表达）", "Nous-Mix", "Nous-Mix（均衡技术专家）")]
    [InlineData("Suzu-UER6-PG200", "6 层通用模型", "PG200", "PG200（6 层通用模型）")]
    [InlineData("Suzu-UER12-PG100", "", "PG100", "PG100")]
    [InlineData("V2-pg", "", "V2-pg", "V2-pg")]
    public void Card_shows_short_names_for_old_and_new_models(string title, string note, string shortTitle, string listTitle)
    {
        var m = new PleromaModel { Id = "x", Title = title, Note = note };
        Assert.Equal(shortTitle, m.ShortTitle);
        Assert.Equal(listTitle, m.DisplayTitle);
    }
}
