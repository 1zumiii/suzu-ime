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
        vm.RemoveEffect("glow");
        Assert.Contains("#FCFCFD", vm.SceneDraft.Text);   // 关掉发光，底色换回来
        Assert.DoesNotContain("emission", vm.SceneDraft.Text);

        vm.OutlineWidth = 0;                     // 调到 0 颜色还在
        Assert.True(vm.HasOutline);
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
        Assert.Equal(new[] { "拼音串背景" }, vm.MaterialSlotNames);
        vm.Select(new(CanvasElement.Card));
        // 看一眼、控件回传原值，不另存
        vm.MaterialOpacity = vm.MaterialOpacity;
        vm.MaterialIndex = vm.MaterialIndex;
        vm.OutlineSpeed = vm.OutlineSpeed;
        Assert.False(vm.SceneCanRestore);

        // 两块共用一种材质，改一块不影响另一块
        vm.MaterialThickness = 3;
        Assert.True(vm.SceneCanRestore);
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
        vm.RemoveEffect("glow");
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
        vm.Select(new(CanvasElement.Card));
        vm.HasItemBoard = true;
        Assert.Equal(3, vm.SceneTemplateIndex);
        Assert.Equal(16, vm.MaterialOpacity);
        Assert.True(vm.MaterialHasOwnColor);
        vm.SetMaterialColor("base", "#112233");
        Assert.Equal("#112233", vm.MaterialColor);

        // 去掉整块底板后，剩下的几块不能还是半透明的，候选底板的颜色也不变
        vm.Select(new(CanvasElement.Panel));
        vm.HasHeaderBoard = true;
        vm.HasPanelBoard = false;
        Assert.Equal((1, 1), (Doc(vm).MaterialNumber("item", "opacity"), Doc(vm).MaterialNumber("header", "opacity")));
        Assert.Equal(new[] { "拼音串背景" }, vm.MaterialSlotNames);
        vm.Select(new(CanvasElement.Card));
        Assert.False(vm.MaterialHasOwnColor);     // 卡片用配色里的底板颜色
        Assert.Equal("#112233", vm.DisplayColors.PanelBackground);
        vm.Select(new(CanvasElement.Panel));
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
        vm.AddEffect("texture");
        vm.DotSpacing = 20;
        Assert.Equal(("dot", 20, 15), (vm.MaterialTexture, vm.DotSpacing, vm.DotStrength));
        vm.DotStrength = 0;                       // 调到 0 还在，移除才没有
        Assert.Equal(EffectState.Own, vm.EffectOf("texture"));
        vm.MaterialTexture = "hex";
        vm.TextureInFront = true;
        vm.TextureLine = 1.5;
        Assert.Equal(("hex", true, 0.75, "#000000"), (vm.MaterialTexture, vm.TextureInFront, vm.DotRadius, vm.TextureColor));
        vm.RemoveEffect("texture");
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
    public async Task Part_motion_group_says_what_is_in_effect()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.NewScene();
        vm.AddPart(ScenePartKind.Halo);
        Assert.Equal("无", vm.PartMotionSummary);
        vm.PartPulses = true;
        vm.PartSways = true;
        Assert.Equal("呼吸、摆动", vm.PartMotionSummary);
    }

    private static ElementField Field(AppearanceViewModel vm, string group, string title) =>
        vm.ElementFields.Single(f => (f.Group, f.Label) == (group, title) && f.Available?.Invoke() != false);

    /// <summary>实体边框：从普通样式加起，四边、圆角、填缝和自己的材质互不影响背景。</summary>
    [Fact]
    public async Task Solid_border_has_its_own_material_and_sides()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.Select(new(CanvasElement.Base));
        Assert.Equal((BorderKind.Line, "描边颜色"), (vm.Border, vm.ElementFields[1].Title));
        Field(vm, "", "类型").Set(nameof(BorderKind.Solid));
        vm.ElementFields.Single(f => f.Buttons.Any(b => b.Name == "添加场景")).Buttons[0].Run();
        Assert.Equal((true, CanvasElement.Base, BorderKind.Solid), (vm.SceneActive, vm.SelectedElement, vm.Border));
        Field(vm, "", "启用实体边框").Set(true);
        Assert.Equal((BorderKind.Solid, true), (vm.BorderInUse, vm.MaterialHasOwnColor));

        foreach (int i in Enumerable.Range(0, 4)) vm.SetFrameSide(i, 10);
        Assert.Equal((10, vm.FrameCorner), (Doc(vm).FrameSide(2), (double)Field(vm, "", "圆角半径").Get()));
        vm.FrameAlign = "inside";
        double inside = vm.FrameCornerMost;
        // 画布上四条边都点得到：内侧从候选框边缘往里，外侧往外
        var box = new CanvasPanel(100, 100, 400, 200, 2);
        Assert.Equal((4, new CanvasRegion(CanvasElement.Base, 100, 100, 400, 20)), (vm.FrameBars(box).Count(), vm.FrameBars(box).First()));
        vm.FrameAlign = "outside";                // 画在外侧，边框更高，圆角的上限也更大
        Assert.True(vm.FrameCornerMost > inside);
        Assert.Equal(new CanvasRegion(CanvasElement.Base, 80, 80, 440, 20), vm.FrameBars(box).First());
        vm.FrameCorner = 4;
        vm.ShapeChamfer = true;
        Assert.Equal(4.0, Field(vm, "", "切角大小").Get());
        vm.FrameHoldsPager = true;
        vm.MaterialOpacity = 40;
        vm.SetMaterialColor("base", "#445566");
        Assert.Equal((0.4, 1.0), (Doc(vm).MaterialNumber("base", "opacity"), Doc(vm).MaterialNumber("panel", "opacity")));
        Assert.Equal("#445566", vm.MaterialColor);
        Assert.NotEqual("#445566", vm.DisplayColors.PanelBackground);
        foreach (int i in Enumerable.Range(0, 4)) vm.SetFrameSide(i, 0);
        Assert.Equal(0, vm.FrameCornerMost);

        // 换看别的再回来，停在正在用的种类上
        vm.Select(new(CanvasElement.Panel));
        vm.Select(new(CanvasElement.Base));
        Assert.Equal(BorderKind.Solid, vm.Border);
        Field(vm, "", "启用实体边框").Set(false);
        Assert.Equal(BorderKind.Line, vm.BorderInUse);
    }

    /// <summary>场景里的效果：加上、调到 0、移除是三回事；反光要有自带灯的部件。</summary>
    [Fact]
    public async Task Surface_effects_stay_at_zero_until_removed()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.NewScene();
        vm.Select(new(CanvasElement.Highlight));
        Assert.Contains("lift", vm.Effects);
        foreach (string effect in vm.Effects)
        {
            if (vm.EffectOf(effect) == EffectState.Own) vm.RemoveEffect(effect);
            Assert.Equal((effect, EffectState.None), (effect, vm.EffectOf(effect)));
            vm.AddEffect(effect);
            Assert.Equal((effect, EffectState.Own), (effect, vm.EffectOf(effect)));
        }
        vm.MaterialGlow = 0;
        vm.ShapeElevation = 0;
        vm.ShapeLift = 0;
        vm.OutlineWidth = 0;
        vm.MaterialReflect = 0;
        foreach (string effect in new[] { "glow", "shadow", "lift", "outline", "reflect" }) Assert.Equal((effect, EffectState.Own), (effect, vm.EffectOf(effect)));
        vm.MaterialReflect = 50;
        Assert.True(vm.ReflectNeedsLight);
        vm.MaterialLit = false;
        Assert.False(Doc(vm).IsLit("selected"));
        vm.Select(new(CanvasElement.Panel));
        Assert.DoesNotContain("outline", vm.Effects);   // 背景的描边在“边框”里
        Assert.DoesNotContain("lift", vm.Effects);
        Assert.True(vm.MaterialLit);
    }

    /// <summary>减少动画的开关是用户目录里的标记文件，不进外观。</summary>
    [Fact]
    public async Task Calm_motion_switch_is_a_marker_file()
    {
        AppearanceViewModel vm = await LoadAsync();
        string marker = Path.Combine(_dir, "motion_follow_system.enabled");
        Assert.False(vm.MotionFollowsSystem);
        vm.MotionFollowsSystem = true;
        Assert.True(vm.MotionFollowsSystem && File.Exists(marker));
        vm.MotionFollowsSystem = false;
        Assert.False(File.Exists(marker));
        Assert.False(vm.UndoCommand.CanExecute(null));
    }

    /// <summary>切换动画、最小间距和部件自带的灯：能改、能读回，关掉就从文件里去掉。</summary>
    [Fact]
    public async Task Transitions_spacing_and_part_lights_round_trip()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.Select(new(CanvasElement.Item));
        Assert.DoesNotContain(vm.ElementFields, f => f.Section == "切换动画" && f.Available!());
        vm.NewScene();
        vm.Select(new(CanvasElement.Item));
        Field(vm, "", "切换方式").Set("slide");
        Field(vm, "", "时长").Set(0.4);
        Field(vm, "", "缓动").Set("bounce");
        Assert.DoesNotContain(vm.ElementFields, f => f.Title == "余辉时长" && f.Available!());
        Field(vm, "", "强调效果").Set(true);
        Assert.Equal(120.0, Field(vm, "", "描边泛光").Get());
        Field(vm, "", "缩放幅度").Set(10.0);
        Field(vm, "", "震颤").Set(true);
        Assert.Equal((0.5, 20.0), ((double)Field(vm, "", "位移").Get(), (double)Field(vm, "", "闪烁").Get()));
        SceneDocument s = Doc(vm);
        Assert.Equal(("slide", 0.4, "bounce", 0.1), (s.SelectStyle, s.SelectNumber("duration", 0), s.SelectFeel, s.SelectNumber("pulse", "scale", 0)));
        Field(vm, "", "强调效果").Set(false);
        Assert.False(vm.SelectPulses || Doc(vm).SelectNumber("pulse", "scale", 0) > 0);

        vm.Select(new(CanvasElement.Scene));
        Assert.Equal("无", vm.ElementFields.First(f => f.Group == "最小间距").Summary!());
        Field(vm, "最小间距", "最小行高").Set(32.5);
        Assert.Equal((32.5, "已设置"), (Doc(vm).LayoutNumber("item_height"), vm.ElementFields.First(f => f.Group == "最小间距").Summary!()));

        vm.AddPart(ScenePartKind.Ring);
        Field(vm, "内置光源", "启用").Set(true);
        Field(vm, "内置光源", "亮度").Set(250.0);
        Field(vm, "内置光源", "颜色").Set("#FF8800");
        Field(vm, "内置光源", "呼吸").Set(true);
        Field(vm, "内置光源", "呼吸周期").Set(4.5);
        Field(vm, "", "泛光").Set(150.0);
        Field(vm, "", "纵深").Set(40.0);
        ScenePartId ring = vm.SelectedPart;
        Assert.Equal((2.5, "#FF8800", 4.5, 1.5, 0.4), (Doc(vm).LightNumber(ring, "intensity", 0), Doc(vm).LightColor(ring),
            Doc(vm).LightPulseNumber(ring, "period", 0), Doc(vm).Number(ring, "bloom", 0), Doc(vm).Number(ring, "depth", 0)));
        Field(vm, "", "泛光").Set(0.0);
        Field(vm, "内置光源", "启用").Set(false);
        Assert.False(Doc(vm).Has(ring, "bloom") || Doc(vm).HasLight(ring) || vm.PartOwnLightPulses);

        vm.AddModel("crystal.glb", "晶体");
        Field(vm, "", "宝石质感").Set(80.0);
        Field(vm, "", "光照响应").Set(false);
        Assert.Equal((0.8, false), (Doc(vm).Number(vm.SelectedPart, "gem", 0), Doc(vm).IsLit(vm.SelectedPart)));
        Assert.DoesNotContain(vm.ElementFields, f => f.Title is "纵深" or "呼吸" && f.Group != "内置光源");
    }

    /// <summary>没有场景时的效果就是外观里原有的几个键。</summary>
    [Fact]
    public async Task Plain_effects_map_to_the_look()
    {
        AppearanceViewModel vm = await LoadAsync(("shadow_mode", "none"));
        vm.Select(new(CanvasElement.Panel));
        Assert.Equal(new[] { "gradient", "shadow" }, vm.Effects);
        Assert.Equal((EffectState.None, EffectState.None), (vm.EffectOf("gradient"), vm.EffectOf("shadow")));
        vm.AddEffect("shadow");
        vm.AddEffect("gradient");
        Assert.True(vm.ShadowModeIndex == 0 && (string)Field(vm, "渐变", "结束颜色").Get() != vm.DisplayColors.PanelBackground);
        vm.RemoveEffect("shadow");
        vm.RemoveEffect("gradient");
        Assert.Equal((2, vm.DisplayColors.PanelBackground), (vm.ShadowModeIndex, (string)vm.ElementFields.First(f => f.Title == "结束颜色").Get()));

        vm.Select(new(CanvasElement.Highlight));
        vm.AddEffect("outline");
        Assert.Equal(1, vm.HighlightBorderWidth);
        vm.HighlightBorderWidth = 0;
        Assert.Equal(EffectState.Own, vm.EffectOf("outline"));
        vm.HighlightStroke.CornersOnly();
        vm.RemoveEffect("outline");
        Assert.Equal((0, true, EffectState.None), (vm.HighlightBorderWidth, vm.HighlightBorderUniform, vm.EffectOf("outline")));
        vm.AddEffect("shadow");
        Assert.True(vm.HighlightShadow);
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
