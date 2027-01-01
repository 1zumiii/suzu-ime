using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

/// <summary>按核心 suzu_pleroma_write_json 的规则改选择的假服务（只做界面用到的部分）。</summary>
internal sealed class FakePleromaService : IPleromaService
{
    public PleromaLibrary Library { get; set; } = new();
    public bool LibraryAvailable { get; set; } = true;
    public bool Enabled { get; set; }
    public string Mode { get; set; } = "fused";
    public string IdA { get; set; } = "";
    public string IdB { get; set; } = "";
    public string IdSingle { get; set; } = "";
    public double WeightA { get; set; } = 0.5;
    public bool Refine { get; set; }
    public PleromaStatus? Status { get; set; }
    public List<Dictionary<string, object>> Writes { get; } = new();

    public Task<PleromaLibrary?> LibraryAsync() => Task.FromResult(LibraryAvailable ? Library : null);

    public Task<PleromaSelection?> ReadAsync() => Task.FromResult<PleromaSelection?>(new PleromaSelection
    {
        Enabled = Enabled,
        Mode = Mode,
        IdA = IdA,
        IdB = IdB,
        WeightA = WeightA,
        ModelA = Path(IdA),
        ModelB = Path(IdB),
        IdSingle = IdSingle,
        ModelSingle = Path(IdSingle),
        Refine = Refine,
        Status = Status,
    });

    public Task<PleromaWriteResult> WriteAsync(IReadOnlyDictionary<string, object> changes)
    {
        Writes.Add(new Dictionary<string, object>(changes));
        var errors = new Dictionary<string, string>();
        foreach ((string k, object v) in changes)
        {
            switch (k)
            {
                case "enabled": Enabled = (bool)v; break;
                case "mode": Mode = (string)v; break;
                case "refine" when (bool)v && Library.Refiner is not { Available: true }: errors[k] = "精排模型还没下载"; break;
                case "refine": Refine = (bool)v; break;
                case "weight_a": WeightA = Convert.ToDouble(v); break;
                case "id_single" when (string)v == "": IdSingle = ""; break;
                case "id_a" or "id_b" or "id_single":
                    if (!Library.Models.Any(m => m.Id == (string)v && m.Available)) { errors[k] = "模型库里没有这个模型"; break; }
                    if (k == "id_a") IdA = (string)v;
                    else if (k == "id_b") IdB = (string)v;
                    else IdSingle = (string)v;
                    break;
            }
        }
        return Task.FromResult(new PleromaWriteResult(errors.Count == 0, errors, null));
    }

    public List<string> Removed { get; } = new();

    /// <summary>同核心 remove_json：启用中的组合成员与单独使用的模型不删，其余标成未下载。</summary>
    public Task<(bool Ok, string? Error)> RemoveAsync(string id)
    {
        bool used = Enabled && (Mode == "single" ? IdSingle == id : IdA == id || IdB == id);
        if (used) return Task.FromResult((false, (string?)"正在使用这个模型。请先切换到其他模型，再删除。"));
        Removed.Add(id);
        Library = new PleromaLibrary
        {
            Dir = Library.Dir,
            Presets = Library.Presets,
            Models = Library.Models.Select(m => m.Id != id ? m : new PleromaModel
            {
                Id = m.Id, Title = m.Title, Note = m.Note, Role = m.Role, Available = false,
                File = m.File, Vocab = m.Vocab, Repo = m.Repo, Revision = m.Revision,
            }).ToList(),
        };
        return Task.FromResult((true, (string?)null));
    }

    public static string Path(string id) => id.Length == 0 ? "" : $"C:/user/pleroma/{id}.gguf";
}

public class PleromaJsonTests
{
    [Fact]
    public void Library_and_selection_parse_like_the_core_writes_them()
    {
        PleromaLibrary? lib = PleromaJson.ParseLibrary("""
            {"dir":"C:\\u\\pleroma","models":[
              {"id":"pg200","title":"PG200","note":"通用","role":"generalist","available":true},
              {"id":"tech","title":"技术","note":"","role":"expert","available":false}],
             "presets":[{"title":"综合增强：PG200 20% + V2-pg 80%","a":"pg200","b":"tech","weight_a":0.2}],
             "error":"library_invalid"}
            """);
        Assert.NotNull(lib);
        Assert.Equal(2, lib!.Models.Count);
        Assert.True(lib.Models[0].IsGeneralist);
        Assert.False(lib.Models[1].IsGeneralist);
        Assert.Equal("综合增强", lib.Presets[0].Name);
        Assert.Equal("library_invalid", lib.Error);

        PleromaSelection? sel = PleromaJson.ParseSelection("""
            {"enabled":true,"id_a":"pg200","id_b":"tech","weight_a":0.35,"schedule":1,
             "model_a":"C:/u/pleroma/a.gguf","model_b":"C:/u/pleroma/b.gguf","mode":"fused",
             "id_single":"","model_single":"",
             "status":{"state":"ready","loaded":{"mode":"fused","model":"C:/u/pleroma/a.gguf","model_b":"C:/u/pleroma/b.gguf"}}}
            """);
        Assert.NotNull(sel);
        Assert.True(sel!.Enabled);
        Assert.Equal(0.35, sel.WeightA, 3);
        Assert.Equal("ready", sel.Status!.State);
        Assert.Equal("C:/u/pleroma/b.gguf", sel.Status.LoadedModelB);
    }

    [Fact]
    public void Catalog_fields_for_shared_assets_parse()
    {
        PleromaLibrary? lib = PleromaJson.ParseLibrary("""
            {"dir":"C:/u/pleroma","capabilities":["diff_attn"],"models":[
              {"id":"pg200","title":"Suzu-UER6-PG200","role":"generalist","file":"suzu-uer6-pg200.q8_0.gguf","vocab":"suzu-uer.vocab.txt",
               "model_path":"C:/m/suzu-uer6-pg200.q8_0.gguf","vocab_path":"C:/m/PG200.vocab.txt",
               "vocab_remote":"suzu-uer6-pg200.q8_0.gguf.vocab.txt","vocab_sha256":"16a9","vocab_size":20573,
               "available":true,"owned":false},
              {"id":"sophia","title":"Suzu-Pleroma-Sophia","role":"generalist","file":"suzu-pleroma-sophia.q8_0.gguf",
               "vocab":"suzu-pleroma.vocab.txt","vocab_remote":"suzu-pleroma.vocab.txt","available":false,"owned":true}],
             "presets":[{"id":"tech-precise","name":"高精度技术增强","title":"高精度技术增强：PG100 45% + Nous 55%","a":"pg100","b":"nous","weight_a":0.45},
                        {"title":"旧写法：A 50% + B 50%","a":"a","b":"b","weight_a":0.5}]}
            """);
        Assert.NotNull(lib);
        Assert.False(lib!.Models[0].Owned);
        Assert.True(lib.Models[1].Owned);
        Assert.Equal("suzu-uer6-pg200.q8_0.gguf.vocab.txt", lib.Models[0].VocabRemote);
        Assert.Equal(20573, lib.Models[0].VocabSizeBytes);
        Assert.Equal("16a9", lib.Models[0].VocabSha256);
        Assert.Equal("tech-precise", lib.Presets[0].Id);
        Assert.Equal("高精度技术增强", lib.Presets[0].Name);
        Assert.Equal("", lib.Presets[1].Id);
        Assert.Equal("旧写法", lib.Presets[1].Name);
    }

    [Fact]
    public void Validation_errors_keep_the_core_reasons()
    {
        Dictionary<string, string> errors = PleromaJson.ParseErrors("""{"id_a":"模型库里没有这个模型"}""");
        Assert.Equal("模型库里没有这个模型", errors["id_a"]);
    }
}

public class ModelsPleromaTests
{
    private readonly FakeSettingsService _service = new();
    private readonly RecordingFeedback _feedback = new();
    private readonly CountingBusy _busy = new();
    private readonly FakePickers _pickers = new();
    private readonly FakeStatusSource _status = new() { CurrentStatus = FakeSettingsService.Info("writer") };
    private readonly FakeModelDownloadService _downloader = new();
    private readonly FakePleromaService _pleroma = new();

    public ModelsPleromaTests()
    {
        _service.Models = new List<ModelCatalogItem>
        {
            new("PG200", "Suzu-UER6-PG200", "suzu-uer6-pg200.q8_0.gguf", 52_811_488, true, true),
        };
        _pleroma.Library = new PleromaLibrary
        {
            Dir = "C:\\user\\pleroma",
            Models = new()
            {
                new() { Id = "v2pg", Title = "V2-pg", Available = true },
                new() { Id = "tech", Title = "技术专家", Role = "expert", Available = true },
                new() { Id = "chat", Title = "聊天专家", Role = "expert", Available = false },
            },
            Presets = new() { new() { Title = "技术：V2-pg 40% + 技术 60%", A = "v2pg", B = "tech", WeightA = 0.4 } },
        };
    }

    private ModelsViewModel Create() => new(_service, _feedback, _busy, _pickers, _status, _downloader, _pleroma);

    [Fact]
    public async Task Library_does_not_repeat_models_listed_by_the_catalog()
    {
        // 随包名录里的 pg200 与“模型”页的 PG200 是同一个模型（id 大小写不同、文件相同），只列一次
        _pleroma.Library!.Models.Add(new() { Id = "pg200", Title = "Suzu-UER6-PG200", File = "suzu-uer6-pg200.q8_0.gguf", Available = true });
        _pleroma.Library.Models.Add(new() { Id = "PG100", Title = "Suzu-UER12-PG100", File = "other.gguf", Available = true });
        _service.Models = new List<ModelCatalogItem>
        {
            new("PG200", "Suzu-UER6-PG200", "suzu-uer6-pg200.q8_0.gguf", 52_811_488, true, true),
            new("pg100", "Suzu-UER12-PG100", "suzu-uer12-pg100.q8_0.gguf", 1, true, false),
        };
        ModelsViewModel vm = await Activated();

        Assert.Equal(new[] { "v2pg", "tech", "chat" }, vm.ManagerLibraryRows.Select(r => r.Model.Id));
        Assert.Empty(vm.LibraryRows);
    }

    [Fact]
    public async Task Single_mode_lists_only_available_generalists_and_keeps_catalog_in_use()
    {
        ModelsViewModel vm = await Activated();

        Assert.True(vm.IsSingle);
        // 单模型不列联合推理的模型，只在组合里选
        Assert.Empty(vm.LibraryRows);
        Assert.Equal(3, vm.ManagerLibraryRows.Count);
        Assert.True(vm.Items[0].IsActive);
        // 组合的下拉框列出全部模型，没下载的带下载图标
        Assert.Equal(new[] { "V2-pg", "技术专家", "聊天专家" }, vm.ModelChoices.Select(m => m.Title));
        Assert.Equal(new[] { false, false, true }, vm.ModelChoices.Select(m => m.NeedsDownload));
    }

    [Fact]
    public async Task Switching_to_syzygy_uses_the_first_preset_without_general_and_takes_over_inference()
    {
        // 名录里没有“综合增强”时用第一个预设（同 Mac）
        ModelsViewModel vm = await Activated();

        vm.ModeIndex = ModelsViewModel.SyzygyMode;

        Assert.True(_pleroma.Enabled);
        Assert.Equal("fused", _pleroma.Mode);
        Assert.Equal(("v2pg", "tech"), (_pleroma.IdA, _pleroma.IdB));
        Assert.Equal(0.4, _pleroma.WeightA, 3);
        Assert.True(vm.IsSyzygy);
        Assert.Equal((0, 1), (vm.IndexA, vm.IndexB));
        Assert.False(vm.Items[0].IsActive);
        Assert.True(vm.Items[0].ShowUseButton);
        Assert.Equal("技术", vm.PresetChoices[vm.PresetIndex].Name);
    }

    [Fact]
    public async Task Picking_the_same_model_for_both_sides_swaps_them()
    {
        _pleroma.Enabled = true;
        _pleroma.IdA = "v2pg";
        _pleroma.IdB = "tech";
        ModelsViewModel vm = await Activated();

        vm.IndexA = 1;

        Assert.Equal(("tech", "v2pg"), (_pleroma.IdA, _pleroma.IdB));
    }

    [Fact]
    public async Task Preset_writes_models_and_weight_together()
    {
        _pleroma.Enabled = true;
        _pleroma.IdA = "v2pg";
        _pleroma.IdB = "tech";
        ModelsViewModel vm = await Activated();

        vm.PresetIndex = 0;

        Assert.Equal(0.4, _pleroma.WeightA);
        Assert.Equal(40, vm.WeightPercent);
        Assert.Equal("A · 40%", vm.WeightAText);
        Assert.Equal("60% · B", vm.WeightBText);
        Assert.Equal(0, vm.PresetIndex);
    }

    [Fact]
    public async Task Using_the_catalog_model_hands_inference_back_without_redeploying()
    {
        _pleroma.Enabled = true;
        _pleroma.IdA = "v2pg";
        _pleroma.IdB = "tech";
        ModelsViewModel vm = await Activated();
        Assert.False(vm.Items[0].IsActive);

        await vm.Items[0].ActivateCommand.ExecuteAsync(null);

        Assert.False(_pleroma.Enabled);
        Assert.Equal("single", _pleroma.Mode);
        Assert.True(vm.IsSingle);
        Assert.True(vm.Items[0].IsActive);
        Assert.DoesNotContain(_service.Calls, c => c.StartsWith("models.activate", StringComparison.Ordinal) || c == "deploy");
        Assert.Equal(FeedbackSeverity.Success, _feedback.Last.Severity);
    }

    [Fact]
    public async Task Library_single_model_already_in_use_stays_listed_and_resumes_after_syzygy()
    {
        // 以前单独选用过联合推理模型的：那一行留着
        _pleroma.Enabled = true;
        _pleroma.Mode = "single";
        _pleroma.IdSingle = "v2pg";
        ModelsViewModel vm = await Activated();

        Assert.Equal(new[] { "v2pg" }, vm.LibraryRows.Select(r => r.Model.Id));
        Assert.True(vm.LibraryRows[0].IsSelected);
        Assert.False(vm.Items[0].IsActive);

        vm.ModeIndex = ModelsViewModel.SyzygyMode;
        vm.ModeIndex = ModelsViewModel.SingleMode;

        Assert.True(_pleroma.Enabled);
        Assert.Equal("single", _pleroma.Mode);
        Assert.Equal("v2pg", _pleroma.IdSingle);
        Assert.True(vm.LibraryRows[0].IsSelected);
    }

    [Fact]
    public async Task Syzygy_switches_even_without_two_downloaded_models_and_waits_as_a_draft()
    {
        _pleroma.Library = new PleromaLibrary
        {
            Models = new()
            {
                new() { Id = "v2pg", Title = "V2-pg", Available = true },
                new() { Id = "chat", Title = "聊天专家", Role = "expert", Available = false },
            },
        };
        ModelsViewModel vm = await Activated();

        vm.ModeIndex = ModelsViewModel.SyzygyMode;

        // 模式照常切过去，不报错；没写文件，输入法还用原来的模型
        Assert.True(vm.IsSyzygy);
        Assert.Equal("", vm.PleromaError);
        Assert.Empty(_pleroma.Writes);
        Assert.True(vm.Items[0].IsActive);
        Assert.Equal((0, 1), (vm.IndexA, vm.IndexB));
        Assert.Contains("都下载后才会启用组合", vm.PleromaStatusText);

        // 每秒的轮询不把模式拨回单模型
        await vm.PollAsync();
        Assert.True(vm.IsSyzygy);

        // 切回单模型：草稿作废，还是什么都没写
        vm.ModeIndex = ModelsViewModel.SingleMode;
        Assert.True(vm.IsSingle);
        Assert.Empty(_pleroma.Writes);
        Assert.Equal("", vm.PleromaStatusText);
    }

    [Fact]
    public async Task Picking_a_model_that_is_not_downloaded_prompts_and_keeps_the_old_choice()
    {
        _pleroma.Enabled = true;
        _pleroma.IdA = "v2pg";
        _pleroma.IdB = "tech";
        ModelsViewModel vm = await Activated();
        PleromaModel? prompted = null;
        vm.DownloadPrompt += m => prompted = m;

        vm.IndexB = 2;   // 聊天专家，没下载

        Assert.Equal("chat", prompted?.Id);
        Assert.Equal(1, vm.IndexB);
        Assert.Equal("tech", _pleroma.IdB);
        Assert.Empty(_pleroma.Writes);
        Assert.Contains(ModelsViewModel.DownloadUnpublishedText, ModelsViewModel.DownloadPromptText(prompted!));
    }

    [Fact]
    public async Task Library_download_is_disabled_until_the_manifest_has_a_source()
    {
        ModelsViewModel vm = await Activated();
        LibraryRowViewModel chat = vm.ManagerLibraryRows.Single(r => r.Model.Id == "chat");

        Assert.True(chat.ShowDownloadButton);
        Assert.False(chat.DownloadCommand.CanExecute(null));
        Assert.Equal(ModelsViewModel.DownloadUnpublishedText, chat.DownloadTooltip);
        Assert.False(chat.ShowDeleteButton);
    }

    [Fact]
    public async Task Deleting_library_models_skips_the_ones_in_use()
    {
        _pleroma.Enabled = true;
        _pleroma.IdA = "v2pg";
        _pleroma.IdB = "tech";
        ModelsViewModel vm = await Activated();
        LibraryRowViewModel tech = vm.ManagerLibraryRows.Single(r => r.Model.Id == "tech");
        Assert.True(tech.InUse);
        Assert.False(tech.ShowDeleteButton);

        // 换回下载的模型后，组合不再启用，可以删
        await vm.Items[0].ActivateCommand.ExecuteAsync(null);
        tech = vm.ManagerLibraryRows.Single(r => r.Model.Id == "tech");
        Assert.True(tech.ShowDeleteButton);
        await tech.DeleteCommand.ExecuteAsync(null);

        Assert.Equal(new[] { "tech" }, _pleroma.Removed);
        Assert.Contains("已删除", vm.ManagerMessage);
        Assert.False(vm.ManagerMessageIsError);
        Assert.True(vm.ModelChoices.Single(m => m.Id == "tech").NeedsDownload);
    }

    [Fact]
    public async Task Deleting_catalog_models_keeps_the_selected_one()
    {
        _service.Models = new List<ModelCatalogItem>
        {
            new("PG200", "Suzu-UER6-PG200", "suzu-uer6-pg200.q8_0.gguf", 52_811_488, true, true),
            new("PG100", "Suzu-UER12-PG100", "suzu-uer12-pg100.q8_0.gguf", 98_176_640, true, false),
        };
        ModelsViewModel vm = await Activated();
        Assert.False(vm.Items[0].ShowDeleteButton);
        Assert.True(vm.Items[1].ShowDeleteButton);

        await vm.Items[1].DeleteCommand.ExecuteAsync(null);

        Assert.Contains("models.remove:PG100", _service.Calls);
        Assert.False(vm.Items[1].Item.Installed);
        Assert.False(vm.Items[1].ShowDeleteButton);
        Assert.Contains("已删除", vm.ManagerMessage);
    }

    [Fact]
    public async Task Status_line_follows_what_the_input_method_loaded()
    {
        _pleroma.Enabled = true;
        _pleroma.IdA = "v2pg";
        _pleroma.IdB = "tech";
        ModelsViewModel vm = await Activated();
        Assert.Equal("等待输入法加载，打字时生效", vm.PleromaStatusText);

        _pleroma.Status = new PleromaStatus
        {
            State = "ready",
            LoadedMode = "fused",
            LoadedModel = FakePleromaService.Path("v2pg"),
            LoadedModelB = FakePleromaService.Path("tech"),
        };
        await vm.PollAsync();
        Assert.Equal("已加载两个模型", vm.PleromaStatusText);
        Assert.True(vm.PleromaStatusOk);

        _pleroma.Status = new PleromaStatus { State = "failed", Error = "file_missing" };
        await vm.PollAsync();
        Assert.Equal("加载失败：file_missing", vm.PleromaStatusText);
        Assert.False(vm.PleromaStatusOk);
    }

    [Fact]
    public async Task Ai_switch_reflects_the_server_state()
    {
        _status.CurrentStatus = FakeSettingsService.Info("writer", aiState: 0);
        ModelsViewModel vm = await Activated();
        Assert.False(vm.AiEnabled);
        Assert.DoesNotContain(_service.Calls, c => c.StartsWith("ai.set_enabled", StringComparison.Ordinal));

        vm.AiEnabled = true;
        Assert.Contains("ai.set_enabled:True", _service.Calls);
    }

    private void AddGeneralPreset(bool sophiaAvailable)
    {
        _pleroma.Library!.Models.Add(new()
        {
            Id = "sophia", Title = "Suzu-Pleroma-Sophia", Available = sophiaAvailable,
            File = "sophia.gguf", Vocab = "sophia.vocab.txt",
            Repo = "IzumiThe3rd/Suzu-Pleroma", Revision = new string('a', 40),
        });
        _pleroma.Library.Presets.Add(new() { Id = "general", DisplayName = "综合增强", A = "v2pg", B = "sophia", WeightA = 0.2 });
    }

    [Fact]
    public async Task Presets_needing_download_are_listed_with_a_mark()
    {
        AddGeneralPreset(sophiaAvailable: false);
        ModelsViewModel vm = await Activated();

        Assert.Equal(new[] { "技术", "综合增强", "自定义" }, vm.PresetChoices.Select(c => c.Name));
        Assert.Equal(new[] { false, true, false }, vm.PresetChoices.Select(c => c.NeedsDownload));
    }

    [Fact]
    public async Task First_syzygy_uses_general_preset_when_downloaded()
    {
        AddGeneralPreset(sophiaAvailable: true);
        ModelsViewModel vm = await Activated();

        vm.ModeIndex = ModelsViewModel.SyzygyMode;
        await Task.Delay(50);

        Assert.True(_pleroma.Enabled);
        Assert.Equal(("v2pg", "sophia", 0.2), (_pleroma.IdA, _pleroma.IdB, _pleroma.WeightA));
        Assert.Equal("综合增强", vm.PresetChoices[vm.PresetIndex].Name);
        Assert.False(vm.CurrentPresetNeedsDownload);
    }

    [Fact]
    public async Task First_syzygy_offers_to_download_general_preset()
    {
        AddGeneralPreset(sophiaAvailable: false);
        ModelsViewModel vm = await Activated();

        vm.ModeIndex = ModelsViewModel.SyzygyMode;
        await Task.Delay(50);

        Assert.False(_pleroma.Enabled);   // 草稿：还没启用
        Assert.True(vm.IsSyzygy);
        Assert.Equal("综合增强", vm.PresetChoices[vm.PresetIndex].Name);
        Assert.True(vm.CurrentPresetNeedsDownload);
        Assert.Equal(20, vm.WeightPercent);
    }

    private static PleromaModel Ennoia(bool available) => new()
    {
        Id = "ennoia", Title = "Suzu-Pleroma-Ennoia", Role = "refiner", File = "ennoia.suzuw", Available = available,
        Repo = "IzumiThe3rd/Suzu-Pleroma-Ennoia", Revision = new string('b', 40),
    };

    [Fact]
    public async Task Henosis_refines_at_the_default_weight_and_syzygy_turns_refining_off()
    {
        _pleroma.Library.Refiners.Add(Ennoia(available: true));
        _pleroma.Enabled = true;
        (_pleroma.IdA, _pleroma.IdB, _pleroma.WeightA) = ("v2pg", "tech", 0.7);
        ModelsViewModel vm = await Activated();
        Assert.True(vm.IsSyzygy);
        Assert.True(vm.WeightChanged);

        vm.ModeIndex = ModelsViewModel.HenosisMode;
        Assert.True(vm.IsHenosis);
        Assert.Equal((true, 0.4), (_pleroma.Refine, _pleroma.WeightA));   // 汇流回到默认配比

        vm.ModeIndex = ModelsViewModel.SyzygyMode;
        await vm.PollAsync();
        Assert.True(vm.IsSyzygy);
        Assert.False(_pleroma.Refine);
        Assert.True(_pleroma.Enabled);
    }

    [Fact]
    public async Task Henosis_without_ennoia_runs_two_models_and_refines_after_the_download()
    {
        await WithSophiaDownloadAsync(async (vm, _, started, complete) =>
        {
            PleromaModel ennoia = Ennoia(available: false);
            _pleroma.Library.Refiners.Add(ennoia);
            await vm.RefreshPleromaAsync(full: true);

            vm.ModeIndex = ModelsViewModel.HenosisMode;
            _pleroma.Library.Models[_pleroma.Library.Models.FindIndex(m => m.Id == "sophia")] = new() { Id = "sophia", Available = true };
            await vm.RefreshPleromaAsync(full: true);
            await vm.UsePresetAsync(_pleroma.Library.Presets.Single(p => p.Id == "general"));
            Assert.True(_pleroma is { Enabled: true, Refine: false });   // 先按两个模型运行
            Assert.True(vm is { IsHenosis: true, NeedsModels: true });

            _downloader.ModelDownloadBlocker = _ =>
            {
                _pleroma.Library.Refiners[0] = Ennoia(available: true);
                return Task.CompletedTask;
            };
            await vm.DownloadMissingCommand.ExecuteAsync(null);
            Assert.True(_pleroma.Refine);
            Assert.False(vm.NeedsModels);
        });
    }

    [Fact]
    public async Task New_user_without_any_model_starts_on_henosis_and_can_leave_it()
    {
        _service.Models = new List<ModelCatalogItem> { new("PG200", "Suzu-UER6-PG200", "a.gguf", 1, false, false) };
        AddGeneralPreset(sophiaAvailable: false);
        _pleroma.Library.Refiners.Add(Ennoia(available: false));
        ModelsViewModel vm = await Activated();

        Assert.True(vm.IsHenosis);
        Assert.True(vm.NeedsModels);
        Assert.Empty(_pleroma.Writes);   // 只是展示

        vm.ModeIndex = ModelsViewModel.SingleMode;
        await vm.PollAsync();
        Assert.True(vm.IsSingle);
    }

    [Fact]
    public async Task Other_presets_can_be_chosen_while_models_are_missing()
    {
        AddGeneralPreset(sophiaAvailable: false);
        _pleroma.Library.Refiners.Add(Ennoia(available: true));
        _pleroma.Library.Models.Add(new()
        {
            Id = "far", Title = "Far", File = "far.gguf", Vocab = "far.txt", Repo = "a/far", Revision = new string('c', 40),
        });
        _pleroma.Library.Presets.Add(new() { Id = "far", DisplayName = "远", A = "v2pg", B = "far", WeightA = 0.3 });
        _pleroma.Library.Presets.Add(new() { Id = "ready", DisplayName = "齐", A = "v2pg", B = "tech", WeightA = 0.6 });
        ModelsViewModel vm = await Activated();
        vm.ModeIndex = ModelsViewModel.SyzygyMode;
        Assert.True(vm is { NeedsModels: true, ShowOtherPresets: true });

        // 没下载的：蒙版换成它的模型，不写配置；切到汇流仍是它
        await vm.ChooseOtherPresetAsync(_pleroma.Library.Presets.Single(p => p.Id == "far"));
        Assert.Contains("Far", vm.MissingTitle);
        vm.ModeIndex = ModelsViewModel.HenosisMode;
        Assert.Equal("far", vm.PresetChoices[vm.PresetIndex].Preset?.Id);
        Assert.False(_pleroma.Enabled);

        // 齐了的：直接启用
        await vm.ChooseOtherPresetAsync(_pleroma.Library.Presets.Single(p => p.Id == "ready"));
        Assert.True(_pleroma is { Enabled: true, Refine: true, IdB: "tech" });
        Assert.False(vm.NeedsModels);
    }

    private async Task<ModelsViewModel> Activated()
    {
        ModelsViewModel vm = Create();
        await vm.ActivateAsync(CancellationToken.None);
        return vm;
    }

    [Fact]
    public async Task Completing_the_draft_uses_the_weight_edited_before_download()
    {
        await WithSophiaDownloadAsync(async (vm, model, started, complete) =>
        {
            vm.ModeIndex = ModelsViewModel.SyzygyMode;
            Assert.False(_pleroma.Enabled);
            vm.WeightPercent = 65;
            Assert.Empty(_pleroma.Writes);

            Task download = vm.DownloadLibraryModelAsync(model);
            await started.Task.WaitAsync(TimeSpan.FromSeconds(5));
            complete.SetResult();
            await download;

            Assert.True(_pleroma.Enabled);
            Assert.Equal(0.65, _pleroma.WeightA);
            Assert.Equal(65, vm.WeightPercent);
        });
    }

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public async Task Completing_a_preset_download_does_not_override_switching_to_single(bool fromGuide)
    {
        await WithSophiaDownloadAsync(async (vm, model, started, complete) =>
        {
            vm.ModeIndex = ModelsViewModel.SyzygyMode;
            var guide = fromGuide ? new SetupGuideViewModel(vm, () => true) : null;
            try
            {
                if (guide != null) guide.PresetIndex = Array.FindIndex(guide.PresetChoices.ToArray(), c => c.Preset?.Id == "general");
                Task download = guide?.UsePresetCommand.ExecuteAsync(null) ?? vm.DownloadMissingCommand.ExecuteAsync(null);
                await started.Task.WaitAsync(TimeSpan.FromSeconds(5));
                vm.ModeIndex = ModelsViewModel.SingleMode;
                complete.SetResult();
                await download;

                Assert.True(File.Exists(Path.Combine(_pleroma.Library.Dir, model.File)));
                Assert.False(_pleroma.Enabled);
                Assert.True(vm.IsSingle);
            }
            finally
            {
                guide?.Detach();
            }
        });
    }

    private async Task WithSophiaDownloadAsync(
        Func<ModelsViewModel, PleromaModel, TaskCompletionSource, TaskCompletionSource, Task> test)
    {
        string folder = Path.Combine(Path.GetTempPath(), "suzu-pleroma-" + Guid.NewGuid().ToString("N"));
        string staging = Path.Combine(folder, "staging");
        Directory.CreateDirectory(staging);
        try
        {
            AddGeneralPreset(sophiaAvailable: false);
            _pleroma.Library = new PleromaLibrary
            {
                Dir = Path.Combine(folder, "library"),
                Models = _pleroma.Library.Models,
                Presets = _pleroma.Library.Presets,
            };
            PleromaModel model = _pleroma.Library.Models.Single(m => m.Id == "sophia");
            string weights = Path.Combine(staging, model.File);
            string vocab = Path.Combine(staging, model.Vocab);
            File.WriteAllText(weights, "weights");
            File.WriteAllText(vocab, "vocab");
            _downloader.DownloadedModel = (weights, vocab);

            var started = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
            var complete = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
            _downloader.ModelDownloadBlocker = async token =>
            {
                started.SetResult();
                await complete.Task.WaitAsync(TimeSpan.FromSeconds(5), token);
                _pleroma.Library.Models[_pleroma.Library.Models.IndexOf(model)] = new PleromaModel
                {
                    Id = model.Id, Title = model.Title, File = model.File, Vocab = model.Vocab,
                    Repo = model.Repo, Revision = model.Revision, Available = true,
                };
            };
            await test(await Activated(), model, started, complete);
        }
        finally
        {
            Directory.Delete(folder, recursive: true);
        }
    }
}

/// <summary>安装程序勾选的综合增强：补齐缺的模型，两个模型到位就启用组合，精排模型到位再打开精排。</summary>
public sealed class InstallPresetTests : IDisposable
{
    private readonly string _dir = Directory.CreateTempSubdirectory("suzu-preset-").FullName;
    private readonly FakePleromaService _pleroma = new();

    public void Dispose() => Directory.Delete(_dir, recursive: true);

    /// <summary>每次下载给一份新的暂存文件；装好后把库里对应的模型标成已下载，同核心重新读目录。</summary>
    private sealed class StagingDownloader(string root, FakePleromaService pleroma) : IModelDownloadService
    {
        public List<string> Ids { get; } = new();
        public string? FailId { get; init; }

        public Task<(string ModelPath, string VocabPath)> DownloadAiModelAsync(
            ModelCatalogItem item, IProgress<double>? progress, CancellationToken cancellationToken)
        {
            Ids.Add(item.Id);
            if (item.Id == FailId) throw new HttpRequestException("断网");
            string dir = Directory.CreateDirectory(Path.Combine(root, "staged-" + item.Id)).FullName;
            string model = Path.Combine(dir, "m"), vocab = Path.Combine(dir, "v");
            File.WriteAllText(model, item.Id);
            File.WriteAllText(vocab, "v");
            progress?.Report(1.0);
            int i = pleroma.Library.Models.FindIndex(m => m.Id == item.Id);
            if (i >= 0) pleroma.Library.Models[i] = Model(item.Id, available: true);
            else pleroma.Library.Refiners[0] = Refiner(available: true);
            return Task.FromResult((model, vocab));
        }

        public GrammarStatusInfo GetGrammarStatus(string userDir) => new(false, 0, "");
        public Task RemoveGrammarAsync(string userDir) => Task.CompletedTask;
    }

    private static PleromaModel Model(string id, bool available) => new()
    {
        Id = id, Title = id, Available = available, File = id + ".gguf", Vocab = id + ".vocab.txt",
        Repo = "r", Revision = "1", SizeBytes = 100, VocabSizeBytes = 10,
    };

    private static PleromaModel Refiner(bool available) => new()
    {
        Id = "ennoia", Title = "ennoia", Role = "refiner", File = "ennoia.suzuw", Available = available,
        Repo = "r", Revision = "1", SizeBytes = 50,
    };

    private void Library(bool a, bool b) => _pleroma.Library = new PleromaLibrary
    {
        Dir = Path.Combine(_dir, "pleroma"),
        Models = { Model("pg200", a), Model("sophia", b) },
        Presets = { new PleromaPreset { Id = "general", A = "pg200", B = "sophia", WeightA = 0.4 } },
    };

    private Task Run(IModelDownloadService d, Action<long, long>? report = null) =>
        PleromaDownloads.InstallPresetAsync(_pleroma, d, "general", report, CancellationToken.None);

    [Fact]
    public async Task FreshInstall_DownloadsBothAndEnables()
    {
        Library(false, false);
        var d = new StagingDownloader(_dir, _pleroma);
        var totals = new System.Collections.Concurrent.ConcurrentBag<long>();
        await Run(d, (_, total) => totals.Add(total));

        Assert.Equal(new[] { "pg200", "sophia" }, d.Ids);
        Assert.Equal("sophia", File.ReadAllText(Path.Combine(_dir, "pleroma", "sophia.gguf")));
        Assert.True(File.Exists(Path.Combine(_dir, "pleroma", "pg200.gguf")));
        Assert.True(_pleroma is { Enabled: true, Mode: "fused", IdA: "pg200", IdB: "sophia", WeightA: 0.4 });
        Assert.All(totals, t => Assert.Equal(220, t));
    }

    [Fact]
    public async Task Retry_OnlyDownloadsTheMissingOne()
    {
        Library(true, false);
        var d = new StagingDownloader(_dir, _pleroma);
        await Run(d);
        Assert.Equal(new[] { "sophia" }, d.Ids);
        Assert.True(_pleroma.Enabled);
    }

    [Fact]
    public async Task DownloadFailure_DoesNotEnable()
    {
        Library(false, false);
        await Assert.ThrowsAsync<HttpRequestException>(() => Run(new StagingDownloader(_dir, _pleroma) { FailId = "sophia" }));
        Assert.Empty(_pleroma.Writes);
    }

    [Fact]
    public async Task RefinerFailure_KeepsTheTwoModelsEnabled_AndRetryTurnsRefiningOn()
    {
        Library(false, false);
        _pleroma.Library.Refiners.Add(Refiner(available: false));
        await Assert.ThrowsAsync<HttpRequestException>(() => Run(new StagingDownloader(_dir, _pleroma) { FailId = "ennoia" }));
        Assert.True(_pleroma is { Enabled: true, Mode: "fused", IdA: "pg200", IdB: "sophia", Refine: false });

        var retry = new StagingDownloader(_dir, _pleroma);
        await Run(retry);
        Assert.Equal(new[] { "ennoia" }, retry.Ids);
        Assert.True(_pleroma.Refine);
    }

    [Fact]
    public async Task MissingLibrary_Throws()
    {
        _pleroma.LibraryAvailable = false;
        await Assert.ThrowsAsync<InvalidOperationException>(() => Run(new FakeModelDownloadService()));
    }
}
