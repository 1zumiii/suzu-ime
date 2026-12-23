using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

/// <summary>从原版候选框起的空白场景，以及底板和选中框的材质。</summary>
public sealed class SceneMaterialTests : IDisposable
{
    private const string Cards = """
        {
          "version": 1, "name": "卡片", "template": "card_grid",
          "materials": {
            "cell": { "base": "#203040", "opacity": 0.8, "roughness": 0.6 },
            "lamp": { "base": "#0E3A48", "emission": { "color": "#35CDF7", "intensity": 1.2 }, "gradient": { "base": "#301060", "emission": { "color": "#A855F7" } } }
          },
          "slots": {
            "header": { "material": "cell" }, "item": { "material": "cell", "outline": { "colors": ["#111111", "#222222", "#333333"], "speed": 30 } },
            "selected": { "material": "lamp", "lift": 3 }
          },
          "lights": [ { "position": [0, 0, 40] } ]
        }
        """;

    private readonly string _dir = Directory.CreateTempSubdirectory("suzu-mat-").FullName;
    private readonly FakeSettingsService _service = new();
    private readonly RecordingFeedback _feedback = new();
    private string Scenes => Path.Combine(_dir, "scenes");
    public void Dispose() => Directory.Delete(_dir, recursive: true);

    private async Task<AppearanceViewModel> LoadAsync(params (string Key, object Value)[] extras)
    {
        Directory.CreateDirectory(Scenes);
        File.WriteAllText(Path.Combine(Scenes, "cards.json"), Cards);
        _service.Status = (ControlStatus.Ok, FakeSettingsService.Info("writer") with { UserDir = _dir });
        _service.Appearance = new AppearanceSettings("horizontal", 16, 5, true, "light")
        {
            Extras = AppearanceExtras.From(extras.ToDictionary(e => e.Key, e => e.Value)),
        };
        var vm = new AppearanceViewModel(_service, _feedback, new CountingBusy()) { SaveDelay = TimeSpan.FromMilliseconds(20) };
        await vm.ActivateAsync(CancellationToken.None);
        return vm;
    }

    private static SceneDocument Doc(AppearanceViewModel vm) => SceneDocument.Parse(vm.SceneDraft.Id, vm.SceneDraft.Text)!;
    private static int Preset(AppearanceViewModel vm, string name) => vm.MaterialChoices.ToList().IndexOf(name);
    private string[] OwnFiles() => Directory.GetFiles(Scenes, "my-*.json").Concat(Directory.GetFiles(Scenes, "draft-*.json")).ToArray();

    [Fact]
    public async Task Blank_scene_keeps_the_users_look_and_colours()
    {
        AppearanceViewModel vm = await LoadAsync(("border_width", 2.0), ("border_color", "#8250DF"), ("highlight_shadow", true));
        AppearanceColors before = vm.DisplayColors;
        vm.NewScene();
        Assert.True(vm.SceneIsOwn && vm.SceneFollowsColors && !vm.SceneRecolored);
        Assert.Equal(("我的场景", CanvasElement.Scene), (vm.SceneSummary, vm.SelectedElement));
        Assert.Equal(before, vm.DisplayColors);
        SceneDocument s = Doc(vm);
        Assert.Empty(s.Parts);
        Assert.Equal((2, ("#8250DF", "#8250DF")), (s.OutlineNumber("panel", "width", 0), s.OutlineColors("panel")!.Value));
        Assert.True(s.SlotNumber("panel", "elevation") > 0 && s.SlotNumber("selected", "elevation") > 0);

        // 改颜色、换预设、切深色都和没有场景时一样，场景留着
        vm.SetColor("panel_bg", "#102030");
        Assert.Equal(("custom", "#102030"), (vm.Theme, vm.DisplayColors.PanelBackground));
        Assert.True(vm.SceneActive && !vm.SceneRecolored);
        vm.ApplyPresetCommand.Execute(vm.Presets[^1]);
        Assert.True(vm.SceneActive);
        Assert.Equal(vm.Presets[^1].Colors, vm.DisplayColors);
        vm.Theme = "dark";
        Assert.Equal(AppearanceColors.Dark, vm.DisplayColors);
        await vm.PendingSave;
        Assert.Single(OwnFiles());

        vm.NewScene();
        Assert.Equal("我的场景 2", vm.SceneSummary);
        await vm.DeleteSceneAsync();
        Assert.True(vm.SceneInactive);   // 不是由别的场景改来，删掉就回到原版
        Assert.Equal("", _service.SavedAppearance!.Extras.Text("scene_theme"));
    }

    [Fact]
    public async Task Changing_material_or_adding_starts_from_the_plain_box_and_undoes_in_one_step()
    {
        AppearanceViewModel vm = await LoadAsync(("shadow_mode", "none"));
        vm.Select(new(CanvasElement.Highlight));
        Assert.True(vm.MaterialShown && vm.MaterialEditable && !vm.MaterialDetails);
        vm.MaterialIndex = 0;                                  // 本来就是平光，不新建
        vm.MaterialIndex = vm.MaterialChoices.Count - 1;       // “自定义”不能选
        vm.MaterialSmooth = 0;
        Assert.True(vm.SceneInactive);

        vm.MaterialIndex = Preset(vm, "金属");
        Assert.True(!vm.SceneIsOwn && vm.MaterialDetails && vm.LightAdded);
        Assert.Equal((Preset(vm, "金属"), 75, 4, 100), (vm.MaterialIndex, vm.MaterialSmooth, vm.MaterialThickness, vm.MaterialMetal));
        Assert.Equal(CanvasElement.Highlight, vm.SelectedElement);
        SceneDocument s = Doc(vm);
        Assert.Equal("主灯", s.NameOf(Assert.Single(s.Parts)));     // 补了灯才看得出质感
        Assert.Equal(0, s.MaterialNumber("panel", "metal"));      // 只改选中框
        Assert.Equal(0, s.SlotNumber("panel", "elevation"));      // 原来没有阴影
        await vm.PendingSave;
        Assert.Single(OwnFiles());

        vm.UndoCommand.Execute(null);
        await vm.PendingSave;
        Assert.True(vm.SceneInactive);
        Assert.Empty(OwnFiles());
        vm.RedoCommand.Execute(null);
        await vm.PendingSave;
        Assert.Equal(Preset(vm, "金属"), vm.MaterialIndex);
        vm.RestoreScene();
        Assert.True(vm.SceneInactive);

        // 直接加模型：连灯一起；第一盏灯就是主灯，不会加出两盏
        vm.AddModel("crystal.glb", "晶体");
        Assert.Equal(new[] { "主灯", "晶体" }, Doc(vm).Parts.Select(Doc(vm).NameOf));
        Assert.True(vm.LightAdded);
        Assert.Equal(ScenePartKind.Model, vm.PartKind);
        vm.RestoreScene();
        vm.AddPart(ScenePartKind.Light);
        Assert.Single(Doc(vm).Parts);
        vm.AddPart(ScenePartKind.Light);
        Assert.Equal(2, Doc(vm).Parts.Count);
    }

    [Fact]
    public async Task Presets_round_trip_opacity_and_glow()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.Select(new(CanvasElement.Panel));
        vm.MaterialIndex = Preset(vm, "玻璃");
        Assert.Equal(70, vm.MaterialOpacity);
        vm.MaterialIndex = Preset(vm, "纸");
        Assert.Equal(100, vm.MaterialOpacity);
        vm.MaterialOpacity = 55;                 // 自己调的，换材质不动它
        vm.MaterialIndex = Preset(vm, "自发光");
        Assert.Equal((55, 110, Preset(vm, "自发光")), (vm.MaterialOpacity, vm.MaterialGlow, vm.MaterialIndex));
        vm.MaterialThickness = 12;
        Assert.Equal(Preset(vm, "自定义"), vm.MaterialIndex);
        vm.MaterialGlow = 0;
        Assert.Contains("#FCFCFD", vm.SceneDraft.Text);   // 关掉发光，底色换回来
        Assert.DoesNotContain("emission", vm.SceneDraft.Text);

        vm.OutlineWidth = 0;
        Assert.False(vm.HasOutline);
        vm.OutlineWidth = 2;
        vm.SetOutlineColor(end: false, "#38BDF8");
        Assert.True(vm.OutlineCanFlow);
        vm.OutlineSpeed = 40;
        Assert.True(vm.SceneMoves);
        vm.SetOutlineColor(end: true, "#38BDF8FF");
        Assert.Equal(("#38BDF8", "#38BDF8"), (vm.OutlineFrom, vm.OutlineTo));
        vm.ShapeChamfer = true;
        vm.ShapeLift = 5;                        // 底板不能上浮
        Assert.True(vm.ShapeChamfer && vm.ShapeLift == 0 && !Doc(vm).HasSlot("lift"));
    }

    [Fact]
    public async Task Gradients_start_from_the_colour_on_screen_and_follow_the_glow()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.SetColor("panel_bg", "#6080A0");
        vm.NewScene();
        vm.Select(new(CanvasElement.Panel));
        Assert.True(vm.MaterialCanGradient && !vm.MaterialHasGradient && !vm.MaterialGlows);
        vm.MaterialHasGradient = true;
        Assert.Equal(("#212C38", 90), (vm.MaterialGradientColor, vm.MaterialGradientAngle));
        vm.SetMaterialColor("gradient", "#FF8800");
        vm.MaterialGradientAngle = 25;
        Assert.Equal(("#FF8800", 25.0), Doc(vm).Gradient("panel")!.Value);
        // 开始发光后，看到的是光的颜色
        vm.MaterialGlow = 100;
        Assert.Equal("#FF8800", vm.MaterialGradientColor);
        vm.SetMaterialColor("gradient", "#A855F7");
        vm.MaterialGlow = 0;
        Assert.Equal("#A855F7", vm.MaterialGradientColor);
        vm.MaterialHasGradient = false;
        Assert.DoesNotContain("gradient", vm.SceneDraft.Text);

        // 场景自己的颜色：可以单独改光的颜色；改过配色后引擎不画渐变，不列出
        vm = await LoadAsync(("scene_theme", "cards"));
        vm.Select(new(CanvasElement.Highlight));
        Assert.Equal((true, "#35CDF7", "#A855F7"), (vm.MaterialGlows, vm.MaterialGlowColor, vm.MaterialGradientColor));
        vm.SetMaterialColor("glow", "#35cdf7");
        Assert.False(vm.SceneIsOwn);
        vm.SetMaterialColor("glow", "#00FF00");
        Assert.Equal(("#00FF00", "#A855F7", "#00FF00"), (vm.MaterialGlowColor, vm.MaterialGradientColor, vm.DisplayColors.HighlightBackground));
        vm.SetColor("highlight_bg", "#FF0000");
        Assert.False(vm.MaterialGlows || vm.MaterialCanGradient);
    }

    [Fact]
    public async Task Scenes_with_several_boards_edit_one_at_a_time()
    {
        AppearanceViewModel vm = await LoadAsync(("scene_theme", "cards"));
        vm.Select(new(CanvasElement.Panel));
        Assert.Equal(new[] { "候选卡片", "拼音串背景" }, vm.MaterialSlotNames);
        Assert.True(vm.HasMaterialSlots && vm.MaterialSlotIndex == 0);
        // 看一眼、控件回传原值，不另存
        vm.MaterialSlotIndex = 1;
        vm.MaterialSlotIndex = 0;
        vm.MaterialOpacity = vm.MaterialOpacity;
        vm.MaterialIndex = vm.MaterialIndex;
        vm.OutlineSpeed = vm.OutlineSpeed;
        Assert.False(vm.SceneCanRestore);

        // 两块共用一种材质，改一块不影响另一块
        IReadOnlyList<string> names = vm.MaterialSlotNames;
        vm.MaterialThickness = 3;
        Assert.True(vm.SceneCanRestore);
        Assert.Same(names, vm.MaterialSlotNames);
        Assert.Equal((3, 0), (Doc(vm).MaterialNumber("item", "thickness"), Doc(vm).MaterialNumber("header", "thickness")));
        Assert.Single(Doc(vm).Parts);            // 已经有灯，不再补
        vm.SetOutlineColor(end: true, "#FF0000");
        Assert.Contains("#222222", vm.SceneDraft.Text);

        // 不透明度改了，色块上的颜色跟着变
        vm.MaterialOpacity = 50;
        Assert.Equal("#20304080", vm.DisplayColors.PanelBackground);
        // 自定义过颜色后，不透明度在颜色里
        vm.SetColor("panel_bg", "#FF000080");
        Assert.True(vm.SceneRecolored);
        Assert.Equal(50, vm.MaterialOpacity);
        vm.MaterialOpacity = 100;
        Assert.Equal("#FF0000", vm.DisplayColors.PanelBackground);

        // 渐变发光：两端一起变暗、一起恢复，主色不变
        vm.Select(new(CanvasElement.Highlight));
        Assert.Equal((120, 3, false), (vm.MaterialGlow, vm.ShapeLift, vm.HasMaterialSlots));
        vm.MaterialGlow = 0;
        Assert.DoesNotContain("emission", vm.SceneDraft.Text);
        Assert.Contains("#35CDF7", vm.SceneDraft.Text);
        Assert.Contains("#A855F7", vm.SceneDraft.Text);
    }

    [Fact]
    public async Task Boards_can_be_added_and_removed()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.Select(new(CanvasElement.Panel));
        Assert.False(vm.BoardsEditable);          // 还没有场景
        vm.NewScene();
        vm.Select(new(CanvasElement.Panel));
        Assert.Equal((true, false, false), (vm.HasPanelBoard, vm.HasItemBoard, vm.HasHeaderBoard));

        // 选“独立卡片”就有卡片；打开卡片也会换成这个排版
        await vm.PendingSave;                     // 与新建分成两步撤销
        vm.SceneTemplateIndex = 3;
        Assert.True(vm.HasItemBoard && Doc(vm).HasSlot("item"));
        vm.UndoCommand.Execute(null);
        Assert.True(!vm.HasItemBoard && vm.SceneTemplateIndex == 0);
        vm.HasItemBoard = true;
        Assert.Equal((3, "候选卡片"), (vm.SceneTemplateIndex, vm.MaterialSlotNames[vm.MaterialSlotIndex]));
        Assert.Equal(16, vm.MaterialOpacity);
        Assert.True(vm.MaterialHasOwnColor);
        vm.SetMaterialColor("base", "#112233");
        Assert.Equal("#112233", vm.MaterialColor);

        // 去掉整块底板后，剩下的几块不能还是半透明的
        vm.HasHeaderBoard = true;
        vm.HasPanelBoard = false;
        Assert.Equal((1, 1), (Doc(vm).MaterialNumber("item", "opacity"), Doc(vm).MaterialNumber("header", "opacity")));
        Assert.Equal(new[] { "候选卡片", "拼音串背景" }, vm.MaterialSlotNames);
        vm.MaterialSlotIndex = 0;
        Assert.False(vm.MaterialHasOwnColor);     // 卡片用配色里的底板颜色
        vm.HasPanelBoard = true;
        Assert.True(vm.HasPanelBoard && Doc(vm).HasSlot("panel"));
        await vm.PendingSave;
        Assert.Single(OwnFiles());
    }

    [Fact]
    public async Task Marker_and_preedit_have_their_own_colours()
    {
        AppearanceViewModel vm = await LoadAsync(("scene_theme", "cards"));
        vm.SetSceneTextColor("preedit", vm.ScenePreeditColor);
        vm.SetSceneTextColor("marker", vm.SceneMarkerColor);
        Assert.False(vm.SceneIsOwn);              // 原值不另存
        string text = vm.DisplayColors.Text, comment = vm.DisplayColors.Comment;
        vm.SetSceneTextColor("preedit", "#123456FF");
        vm.SetSceneTextColor("marker", "#654321");
        Assert.Equal(("#123456", "#654321", text, comment), (vm.ScenePreeditColor, vm.SceneMarkerColor, vm.DisplayColors.Text, vm.DisplayColors.Comment));
    }

    [Fact]
    public async Task Dots_and_middle_outline_colours()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.NewScene();
        vm.Select(new(CanvasElement.Panel));
        vm.MaterialHasDots = true;
        vm.DotSpacing = 20;
        Assert.Equal((20, 15), (vm.DotSpacing, vm.DotStrength));
        vm.MaterialHasDots = false;
        Assert.DoesNotContain("dots", vm.SceneDraft.Text);

        vm.OutlineWidth = 2;
        Assert.False(vm.OutlineCanFlow);
        vm.AddOutlineMiddle();
        vm.AddOutlineMiddle();
        vm.AddOutlineMiddle();
        Assert.True(vm.HasOutlineMiddle2 && !vm.CanAddOutlineMiddle);
        vm.SetOutlineMiddle(1, "#FF0000");
        vm.OutlineAngle = 45;
        Assert.True(vm.OutlineCanFlow);           // 两端相同、中间不同，也能流动
        Assert.Equal(("#FF0000", 45), (vm.OutlineMiddle2, vm.OutlineAngle));
        vm.RemoveOutlineMiddle();
        vm.RemoveOutlineMiddle();
        Assert.False(vm.HasOutlineMiddle);
    }

    [Fact]
    public async Task Folded_groups_say_what_is_in_effect()
    {
        AppearanceViewModel vm = await LoadAsync(("border_width", 1.5), ("shadow_mode", "none"));
        var changed = new HashSet<string?>();
        vm.PropertyChanged += (_, e) => changed.Add(e.PropertyName);
        Assert.Equal(("1.5 px", "无", "无"), (vm.BorderSummary, vm.ShadowSummary, vm.HighlightShadowSummary));
        vm.PanelStroke.Segmented = true;
        Assert.Equal(("边角不同", 1.5, false), (vm.BorderSummary, vm.PanelStroke.Width, vm.BorderUniform));
        vm.PanelStroke.LeftBar();
        Assert.Equal((3.0, 0.0, 0.0), (vm.PanelStroke.WidthOf(3), vm.PanelStroke.WidthOf(1), vm.PanelStroke.WidthOf(0)));
        vm.PanelStroke.Segmented = false;
        vm.BorderWidth = 0;
        vm.ShadowModeIndex = 1;
        vm.HighlightShadow = true;
        Assert.Equal(("无", "自定义", "有"), (vm.BorderSummary, vm.ShadowSummary, vm.HighlightShadowSummary));
        Assert.Superset(new HashSet<string?> { nameof(vm.BorderSummary), nameof(vm.ShadowSummary), nameof(vm.HighlightShadowSummary) }, changed);

        vm.NewScene();
        vm.Select(new(CanvasElement.Panel));
        Assert.Equal(("整体背景", "无", "1 px"), (vm.BoardsSummary, vm.TextureSummary, vm.OutlineSummary));
        changed.Clear();
        vm.HasHeaderBoard = true;
        vm.MaterialSlotIndex = 0;
        vm.MaterialHasGradient = true;
        vm.MaterialHasDots = true;
        vm.OutlineWidth = 1.25;
        Assert.Equal(("整体背景、拼音串背景", "渐变、点阵", "1.25 px"), (vm.BoardsSummary, vm.TextureSummary, vm.OutlineSummary));
        vm.AddPart(ScenePartKind.Halo);
        Assert.Equal("无", vm.PartMotionSummary);
        vm.PartPulses = true;
        vm.PartSways = true;
        Assert.Equal("呼吸、摆动", vm.PartMotionSummary);
        Assert.Superset(new HashSet<string?> { nameof(vm.BoardsSummary), nameof(vm.TextureSummary), nameof(vm.OutlineSummary), nameof(vm.PartMotionSummary) }, changed);
    }

    [Fact]
    public async Task Blank_scene_travels_in_a_look_package()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.Select(new(CanvasElement.Panel));
        vm.MaterialIndex = Preset(vm, "纸");
        string zip = Path.Combine(_dir, "look.zip");
        await vm.ExportThemeAsync(zip);
        string id = vm.SceneDraft.Id;
        await vm.ImportThemeAsync(zip);
        Assert.Equal((id, true), (vm.SceneDraft.Id, vm.SceneFollowsColors));
        Assert.Single(OwnFiles());

        // 用到旧版画不出的描边时标出最低版本，没用到时不写
        string Manifest()
        {
            using var z = System.IO.Compression.ZipFile.OpenRead(zip);
            using var r = new StreamReader(z.GetEntry("appearance.json")!.Open());
            return r.ReadToEnd();
        }
        Assert.DoesNotContain("minAppVersion", Manifest());
        vm.Select(new(CanvasElement.Panel));
        vm.SceneStroke.LeftBar();
        await vm.ExportThemeAsync(zip);
        Assert.Contains("\"minAppVersion\": \"3.1.0\"", Manifest());
        await vm.ImportThemeAsync(zip);
        Assert.Equal((3.0, 0.0), (vm.SceneStroke.WidthOf(3), vm.SceneStroke.WidthOf(1)));
    }
}
