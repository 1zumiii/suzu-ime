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
        vm.SetOutlineRamp(ColorRamp.Paint(ColorRamp.Add(vm.OutlineRamp).Stops, 0, "#38BDF8"));
        Assert.True(vm.OutlineCanFlow);
        vm.OutlineSpeed = 40;
        Assert.True(vm.SceneMoves);
        vm.SetOutlineRamp(new ColorStop[] { new(0, "#38BDF8FF") });
        Assert.Equal(new ColorStop[] { new(0, "#38BDF8") }, vm.OutlineRamp);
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
        vm.SetOutlineRamp(ColorRamp.Paint(vm.OutlineRamp, vm.OutlineRamp.Count - 1, "#FF0000"));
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
        // 新描边是纯色，选“渐变”才有条带；加、挪、上色、删都在条带上，哪个都能删
        vm.Select(new(CanvasElement.Base));
        ElementField Row(string title) => vm.ElementFields.Single(f => (f.Group, f.Title) == ("", title));
        ElementField fill = Row("填充"), one = Row("颜色"), bar = Row("色标颜色");
        Assert.Equal(("solid", "颜色", false), (fill.Get(), one.Label, bar.Available!()));
        one.Set("#0000FF");
        fill.Set("ramp");
        Assert.Equal(new ColorStop[] { new(0, "#0000FF"), new(1, "#0000FF") }, vm.OutlineRamp);
        Assert.Equal(("起始颜色", true), (one.Label, bar.Available!()));
        bar.Set(ColorRamp.Paint(vm.OutlineRamp, 1, "#FF0000"));
        one.Set("#00FF00");                       // 渐变时改的是第一个色标
        Assert.Equal(new ColorStop[] { new(0, "#00FF00"), new(1, "#FF0000") }, vm.OutlineRamp);
        one.Set("#0000FF");
        bar.Set(ColorRamp.Add(vm.OutlineRamp, 0.5).Stops);
        Assert.Equal("#800080", vm.OutlineRamp[1].Hex);   // 加在哪里就取那里的颜色，样子不变
        Assert.DoesNotContain("stops", vm.SceneDraft.Text);
        bar.Set(ColorRamp.Move(vm.OutlineRamp, 1, 0.2));
        Assert.Equal((0.2, "3.4.0"), (vm.OutlineRamp[1].At, Doc(vm).MinAppVersion));
        Assert.Equal(0.99, ColorRamp.Move(vm.OutlineRamp, 1, 5)[1].At);   // 不越过旁边的
        bar.Set(ColorRamp.Add(vm.OutlineRamp).Stops);
        Assert.Equal((4, 0.6, -1), (vm.OutlineRamp.Count, vm.OutlineRamp[2].At, ColorRamp.Add(vm.OutlineRamp).Index));
        vm.OutlineAngle = 45;
        Assert.True(vm.OutlineCanFlow && vm.OutlineAngle == 45);
        bar.Set(ColorRamp.Remove(vm.OutlineRamp, 0));
        Assert.Equal("#800080", vm.OutlineRamp[0].Hex);
        fill.Set("solid");
        Assert.Equal(new ColorStop[] { new(0, "#800080") }, vm.OutlineRamp);
        Assert.Single(ColorRamp.Remove(vm.OutlineRamp, 0));   // 至少留一个
    }

    /// <summary>每项属性恰好在一张卡片里；效果在第二页，换选别的元素回到第一页。</summary>
    [Fact]
    public async Task Inspector_deals_every_field_into_cards()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.NewScene();
        foreach (CanvasElement e in Enum.GetValues<CanvasElement>().Where(e => e != CanvasElement.ScenePart))
        {
            vm.Select(new(e));
            Assert.Equal(vm.ElementFields.Count, vm.InspectorCards.SelectMany(c => c.All).Distinct().Count());
            Assert.Equal(vm.InspectorCards.Count(c => c.Title.Length > 0), vm.InspectorCards.Where(c => c.Title.Length > 0).Select(c => c.Title).Distinct().Count());
            Assert.Same(vm.InspectorCards, vm.InspectorCards);
        }
        vm.Select(new(CanvasElement.Panel));
        Assert.Equal((0, "", ""), (vm.InspectorPage, vm.AddEffectTitle, vm.NoEffectHint));
        foreach (string e in new[] { "glow", "gradient", "shadow", "outline", "texture", "sheen" }.Where(e => vm.EffectOf(e) == EffectState.Own)) vm.RemoveEffect(e);
        vm.InspectorPage = 1;
        Assert.Equal(("添加背景效果", "还没有添加效果。"), (vm.AddEffectTitle, vm.NoEffectHint));
        vm.AddEffect("texture");
        Assert.Equal((1, 1, ""), (vm.InspectorPage, vm.InspectorTabs!.Value.SecondCount, vm.NoEffectHint));
        Assert.DoesNotContain("texture", vm.EffectsToAdd.SelectMany(g => g.Effects));
        vm.Select(new(CanvasElement.Text));
        Assert.Equal(0, vm.InspectorPage);
        vm.InspectorPage = 1;
        vm.Select(new(CanvasElement.HighlightText));   // 同一个元素的另一种状态，留在原来那页
        Assert.Equal(1, vm.InspectorPage);
    }

    /// <summary>用户选中图层就能改大小、颜色和粗细；光影、动画和特殊质感加上才占地方。</summary>
    [Fact]
    public async Task Basics_are_flat_and_effects_take_no_room_until_added()
    {
        AppearanceViewModel vm = await LoadAsync();
        string[] Basics() => vm.ElementFields.Where(f => !f.Advanced && f.Effect.Length == 0 && f.Available?.Invoke() != false).Select(f => f.Label).ToArray();
        bool Room() => vm.ElementFields.Any(f => f.Effect.Length > 0 && f.Available?.Invoke() != false);
        void Has(params string[] titles) => Assert.Empty(titles.Except(Basics()));
        vm.Select(new(CanvasElement.Text));
        Has("字体", "字号", "字重", "斜体", "填充", "颜色", "不透明度");
        Assert.Equal(new[] { "outline", "glow", "shadow", "inner_glow", "inner_shadow", "blur" }, vm.Effects);
        Assert.False(Room());
        vm.NewScene();
        vm.Select(new(CanvasElement.Base));
        vm.OutlineWidth = 2;
        Has("类型", "描边宽度", "颜色", "不透明度", "快捷样式");
        vm.Select(new(CanvasElement.Highlight));
        Has("显示底板", "圆角半径", "预设", "填充", "颜色", "不透明度");
        vm.Select(new(CanvasElement.Item));
        Assert.Equal(new[] { "emphasis", "tremble" }, vm.Effects);
        Assert.False(Room());

        var parts = new Dictionary<ScenePartKind, string[]>
        {
            [ScenePartKind.Light] = new[] { "breathe", "sway", "on_appear", "on_select", "on_page", "states" }, [ScenePartKind.Halo] = new[] { "breathe", "sway", "on_appear", "on_select", "on_page", "states" },
            [ScenePartKind.Ring] = new[] { "turn", "soft_shadow", "bloom", "ring_glow", "trail", "light", "on_appear", "on_select", "on_page", "states" },
        };
        foreach (var (kind, effects) in parts)
        {
            vm.AddPart(kind);
            Assert.Equal(effects, vm.Effects);
            foreach (string e in effects) vm.RemoveEffect(e);
            Assert.False(Room());
            string bare = Doc(vm).Text;
            foreach (string e in effects)
            {
                vm.AddEffect(e);
                Assert.True(Room() && Doc(vm).Text != bare, $"{kind} {e}");
                vm.RemoveEffect(e);
                Assert.False(Room());
            }
        }
        vm.Select(new(CanvasElement.Scene));
        foreach (string e in vm.Effects) vm.RemoveEffect(e);
        Assert.Equal(new[] { "bloom", "contact", "environment", "pixelate", "hdr" }, vm.Effects);
        Assert.False(Room());
    }

    /// <summary>已经在主题里的效果直接显示出来，不用再加。</summary>
    [Fact]
    public async Task Effects_already_in_the_look_show_by_themselves()
    {
        AppearanceViewModel vm = await LoadAsync(("text_outline_color", "#FF0000"), ("text_outline_width", 2.0), ("glass_sheen", true));
        vm.Select(new(CanvasElement.Text));
        Assert.Equal((EffectState.Own, 2.0), (vm.EffectOf("outline"), Field(vm, "描边", "描边宽度").Get()));
        vm.Select(new(CanvasElement.Panel));
        Assert.Equal(EffectState.Own, vm.EffectOf("sheen"));
        vm.RemoveEffect("sheen");
        Assert.False((bool)AppearanceFormat.ToFlat(vm.ToSettings())["glass_sheen"]);
    }

    private static ElementField Field(AppearanceViewModel vm, string group, string title) =>
        vm.ElementFields.Single(f => (f.Group, f.Label) == (group, title) && f.Available?.Invoke() != false);

    /// <summary>填充：纯色和渐变可以来回换，色标能加、能删、能挪；第一个颜色和配色里的是同一个。</summary>
    [Fact]
    public async Task Fill_switches_between_solid_and_a_ramp()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.SetColor("highlight_bg", "#6080A080");
        vm.NewScene();
        vm.Select(new(CanvasElement.Highlight));
        ElementField fill = Field(vm, "", "填充");
        Assert.Equal(("solid", "#6080A0"), (fill.Get(), Field(vm, "", "颜色").Get()));
        Assert.DoesNotContain("gradient", vm.Effects);
        Field(vm, "", "颜色").Set("#708090");
        Assert.Equal("#70809080", vm.GetColor("highlight_bg"));     // 只换颜色，透明度不动

        fill.Set("ramp");
        Assert.Equal(new ColorStop[] { new(0, "#708090"), new(1, "#54606C") }, vm.MaterialFill);
        var three = new ColorStop[] { new(0, "#112233"), new(0.3, "#00FF00"), new(1, "#0000FF") };
        Field(vm, "", "色标颜色").Set(three);
        Assert.Equal(three, vm.MaterialFill);
        Assert.Equal("#11223380", vm.GetColor("highlight_bg"));
        vm.MaterialGlow = 100;
        Assert.Equal(three, vm.MaterialFill);
        vm.MaterialGlow = 0;
        Assert.Equal(three, vm.MaterialFill);
        fill.Set("solid");
        Assert.Equal(new ColorStop[] { new(0, "#112233") }, vm.MaterialFill);
        Assert.DoesNotContain("gradient", vm.SceneDraft.Text);
    }

    [Fact]
    public async Task Selected_plate_can_be_turned_off_with_or_without_a_scene()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.Select(new(CanvasElement.Highlight));
        Field(vm, "", "显示底板").Set(false);
        Assert.False((bool)AppearanceFormat.ToFlat(vm.ToSettings())["show_highlight"]);
        Assert.DoesNotContain(vm.ElementFields, f => f.Label == "高度" && f.Available?.Invoke() != false);
        vm.NewScene();                                              // 起的场景也没有
        vm.Select(new(CanvasElement.Highlight));
        Assert.False(vm.HasHighlightBoard || Doc(vm).HasSlot("selected"));
        Field(vm, "", "显示底板").Set(true);
        Assert.True(vm.HasHighlightBoard && Doc(vm).HasSlot("selected"));
        Assert.Equal(vm.GetColor("highlight_bg")[..7], Field(vm, "", "颜色").Get());
    }

    [Fact]
    public async Task Shadow_can_have_its_own_colour_and_offset()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.NewScene();
        vm.Select(new(CanvasElement.Highlight));
        vm.AddEffect("shadow");
        ElementField type = Field(vm, "投影", "类型");
        Assert.Equal("light", type.Get());
        type.Set("own");
        Field(vm, "投影", "阴影颜色").Set("#8250DFFF");
        Field(vm, "投影", "不透明度").Set(60.0);
        Field(vm, "投影", "模糊").Set(12.0);
        Field(vm, "投影", "X 轴偏移").Set(-5.0);
        SceneDocument s = Doc(vm);
        Assert.Equal(("#8250DF", 0.6, 12.0, -5.0, 3.0), (s.ShadowColor("selected"), s.ShadowNumber("selected", "opacity"),
            s.ShadowNumber("selected", "blur"), s.ShadowNumber("selected", "x"), s.ShadowNumber("selected", "y")));
        type.Set("light");
        Assert.True(!Doc(vm).HasOwnShadow("selected") && vm.EffectOf("shadow") == EffectState.Own);
        type.Set("own");
        vm.RemoveEffect("shadow");
        Assert.DoesNotContain("shadow", vm.SceneDraft.Text);
    }

    [Fact]
    public async Task Corners_text_styles_and_highlight_height()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.Select(new(CanvasElement.Panel));
        ElementField corner = Field(vm, "单独圆角", "右上");
        Assert.True(corner.Following && (double)corner.Get() == vm.CornerRadius);
        corner.Set(30.0);
        Assert.Equal(30.0, AppearanceFormat.ToFlat(vm.ToSettings())["corner_top_right"]);
        corner.Reset!();
        Assert.True(corner.Following);

        vm.Select(new(CanvasElement.Highlight));
        vm.ItemHeight = 34;
        ElementField height = Field(vm, "", "高度");
        Assert.Equal(34.0, height.Get());                            // 没设时与行同高
        vm.ItemHeight = 18;                                          // 字号 16，行被文字撑高
        Assert.Equal(22.0, height.Get());
        height.Set(50.0);                                            // 不受行高限制，行会跟着撑高
        Assert.Equal((50.0, 60.0), ((double)height.Get(), height.MaximumNow?.Invoke() ?? height.Maximum));
        height.Reset!();

        vm.Select(new(CanvasElement.Text));
        ElementField Of(string title) => vm.ElementFields.Single(f => f.Label == title && f.Effect.Length == 0);
        ElementField Line(string title) => vm.ElementFields.Single(f => (f.Effect, f.Title) == ("outline", title));
        Of("字间距").Set(2.5);
        Of("斜体").Set(true);
        vm.SetColor("text", "#202020");
        Dictionary<string, object> Now() => AppearanceFormat.ToFlat(vm.ToSettings());
        // 描边加上就看得见
        vm.AddEffect("outline");
        Assert.Equal((EffectState.Own, 1.0, "#FFFFFF"), (vm.EffectOf("outline"), Line("描边宽度").Get(), Line("颜色").Get()));
        Dictionary<string, object> now = Now();
        Assert.Equal((2.5, true, "#FFFFFF", 1.0), (now["text_letter_spacing"], now["text_italic"], now["text_outline_color"], now["text_outline_width"]));
        vm.Select(new(CanvasElement.Label));
        Assert.Equal((1.0, EffectState.Inherited), (Line("描边宽度").Get(), vm.EffectOf("outline")));
        Line("描边位置").Set("inside");                                  // 改一项，其余的照抄跟随来的
        Assert.Equal(("#FFFFFF", 1.0, "inside", ""), (Now()["label_outline_color"], Now()["label_outline_width"], Now()["label_outline_position"], Now()["text_outline_position"] is "outside" ? "" : "?"));
        vm.RemoveEffect("outline");                                  // 单独不要描边
        Assert.Equal((EffectState.Off, "none", 1.0), (vm.EffectOf("outline"), Now()["label_outline_color"], Now()["text_outline_width"]));
        vm.FollowEffect("outline");
        Assert.Equal((1.0, EffectState.Inherited, "outside"), (Line("描边宽度").Get(), vm.EffectOf("outline"), Line("描边位置").Get()));
        vm.Select(new(CanvasElement.Text));
        Line("填充").Set("ramp");
        Line("不透明度").Set(50.0);
        Assert.Equal(("#FFFFFF@0,#808080@1", "#FFFFFF80"), (Now()["text_outline_ramp"], Now()["text_outline_color"]));
        Line("填充").Set("solid");
        Assert.Equal("", Now()["text_outline_ramp"]);

        // 填充：换成渐变从现在的颜色起，换回纯色后颜色还在
        Of("填充").Set("linear");
        Assert.Equal(("linear", "#202020@0,#909090@1"), (Now()["text_fill"], Now()["text_fill_ramp"]));
        Assert.False(Of("颜色").Available!());
        Of("色标颜色").Set(new ColorStop[] { new(0.1, "#112233"), new(0.5, "#445566"), new(1, "#778899") });
        Assert.Equal(("#112233@0.1,#445566@0.5,#778899@1", 3), (Now()["text_fill_ramp"], ((IReadOnlyList<ColorStop>)Of("色标颜色").Get()).Count));
        Of("填充").Set("solid");
        Of("不透明度").Set(50.0);
        Assert.Equal(("#202020", 50.0, "#20202080"), (Of("颜色").Get(), Of("不透明度").Get(), Now()["color_text"]));

        // 投影、内发光、内阴影、模糊可以同时有
        string[] all = { "outline", "shadow", "inner_glow", "inner_shadow", "blur" };
        foreach (string e in all) vm.AddEffect(e);
        foreach (string e in all) Assert.Equal((e, EffectState.Own), (e, vm.EffectOf(e)));
        vm.ElementFields.Single(f => f.Effect == "shadow" && f.Label == "X 轴偏移").Set(5.0);
        vm.Select(new(CanvasElement.Label));
        Assert.Equal((EffectState.Inherited, EffectState.None), (vm.EffectOf("shadow"), vm.EffectOf("blur")));
        vm.ElementFields.Single(f => f.Effect == "shadow" && f.Label == "模糊").Set(7.0);
        Assert.Equal((5.0, 7.0, 2.0), (Now()["label_shadow_x"], Now()["label_shadow_blur"], Now()["text_shadow_blur"]));
        vm.RemoveEffect("shadow");
        Assert.Equal((EffectState.Off, "none"), (vm.EffectOf("shadow"), Now()["label_shadow_color"]));
        vm.Select(new(CanvasElement.Text));
        foreach (string e in all) vm.RemoveEffect(e);
        foreach (string e in all) Assert.Equal((e, EffectState.None), (e, vm.EffectOf(e)));
    }

    /// <summary>实体边框：从普通样式加起，四边、圆角、填缝和自己的材质互不影响背景。</summary>
    [Fact]
    public async Task Solid_border_has_its_own_material_and_sides()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.Select(new(CanvasElement.Base));
        Assert.Equal((BorderKind.None, 1), (vm.Border, vm.ElementFields.Count));   // 默认样式没有描边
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

    /// <summary>属性栏每次刷新会把所有项读一遍，暂时不显示的也读：效果加了又删，哪一步都不能出错。</summary>
    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public async Task Adding_and_removing_any_effect_keeps_the_fields_readable(bool scene)
    {
        AppearanceViewModel vm = await LoadAsync();
        if (scene) vm.NewScene();
        var failed = new List<string>();
        void Read(string step)
        {
            foreach (ElementField f in vm.ElementFields)
            {
                try
                {
                    _ = (f.Get(), f.Label, f.Note?.Invoke(), f.ChoicesNow?.Invoke(), f.MaximumNow?.Invoke(), f.Enabled?.Invoke(), f.Available?.Invoke(), f.Summary?.Invoke(), f.Changed, f.SectionNow?.Invoke());
                }
                catch (Exception ex)
                {
                    failed.Add($"{step} {f.Title}：{ex.GetType().Name}");
                }
            }
        }
        foreach (CanvasTarget target in vm.Structure.Where(i => !i.IsDivider).Select(i => i.Target).ToList())
        {
            vm.Select(target);
            for (int state = 0; state < Math.Max(1, vm.StateNames.Count); state++)
            {
                if (vm.StateNames.Count > 0) vm.StateIndex = state;
                Read($"{target.Element}/{state}");
                foreach (string effect in vm.Effects.ToList())
                {
                    vm.AddEffect(effect);
                    Read($"{target.Element}/{state} 加 {effect}");
                    vm.RemoveEffect(effect);
                    Read($"{target.Element}/{state} 删 {effect}");
                }
            }
        }
        vm.Select(new(CanvasElement.Base));
        foreach (BorderKind kind in new[] { BorderKind.Line, BorderKind.Solid, BorderKind.Image, BorderKind.None, BorderKind.Line })
        {
            Field(vm, "", "类型").Set(kind.ToString());
            Read($"边框 {kind}");
        }
        Assert.Empty(failed.Distinct());
    }

    /// <summary>边框可以没有：选“无”一步去掉线条和实体，撤销回来；再选“线条”还是原来的颜色。普通样式也一样。</summary>
    [Fact]
    public async Task Border_can_be_none()
    {
        AppearanceViewModel vm = await LoadAsync();
        void Type(BorderKind kind) => Field(vm, "", "类型").Set(kind.ToString());
        string Shown() => (string)Field(vm, "", "类型").Get();
        vm.Select(new(CanvasElement.Base));
        vm.BorderWidth = 2;
        Assert.Equal(BorderKind.Line, vm.BorderInUse);
        await vm.PendingSave;
        Type(BorderKind.None);
        Assert.Equal((0.0, BorderKind.None, "None", 1), (vm.BorderWidth, vm.BorderInUse, Shown(), vm.ElementFields.Count(f => f.Available?.Invoke() != false)));
        await vm.PendingSave;
        vm.UndoCommand.Execute(null);
        Assert.Equal((2.0, "Line"), (vm.BorderWidth, Shown()));
        vm.PanelStroke.LeftBar();   // 只有一边的也能去掉
        Type(BorderKind.None);
        Assert.Equal(BorderKind.None, vm.BorderInUse);
        Type(BorderKind.Line);
        Assert.Equal((1.0, true), (vm.BorderWidth, vm.BorderUniform));

        vm.NewScene();
        vm.Select(new(CanvasElement.Base));
        vm.SetOutlineRamp(new ColorStop[] { new(0, "#FF2E9A") });
        Type(BorderKind.Solid);
        Field(vm, "", "启用实体边框").Set(true);
        await vm.PendingSave;
        Type(BorderKind.None);
        Assert.Equal((false, 0.0, BorderKind.None), (Doc(vm).HasSlot("base"), Doc(vm).OutlineNumber("panel", "width", 0), vm.BorderInUse));
        vm.Select(new(CanvasElement.Panel));
        vm.Select(new(CanvasElement.Base));
        Assert.Equal("None", Shown());
        await vm.PendingSave;
        Type(BorderKind.Line);
        Assert.Equal((1.0, "#FF2E9A"), (vm.OutlineWidth, vm.OutlineRamp[0].Hex));
        vm.OutlineOpacity = 0;                  // 拉到看不见：正在调的滑块还在，回来时算没有
        Assert.Equal("Line", Shown());
        vm.Select(new(CanvasElement.Panel));
        vm.Select(new(CanvasElement.Base));
        Assert.Equal("None", Shown());
        Type(BorderKind.Line);
        Assert.Equal(100, vm.OutlineOpacity);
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
        Assert.DoesNotContain(vm.ElementFields, f => f.Title == "切换方式" && f.Available!());
        vm.NewScene();
        vm.Select(new(CanvasElement.Item));
        Field(vm, "", "切换方式").Set("slide");
        Field(vm, "切换动画", "时长").Set(0.4);
        Field(vm, "切换动画", "缓动").Set("bounce");
        Assert.DoesNotContain(vm.ElementFields, f => f.Title == "余辉时长" && f.Available!());
        vm.AddEffect("emphasis");
        Assert.Equal(120.0, Field(vm, "强调效果", "描边泛光").Get());
        Field(vm, "强调效果", "缩放幅度").Set(10.0);
        vm.AddEffect("tremble");
        Assert.Equal((0.5, 20.0), ((double)Field(vm, "震颤", "位移").Get(), (double)Field(vm, "震颤", "闪烁").Get()));
        SceneDocument s = Doc(vm);
        Assert.Equal(("slide", 0.4, "bounce", 0.1), (s.SelectStyle, s.SelectNumber("duration", 0), s.SelectFeel, s.SelectNumber("pulse", "scale", 0)));
        vm.RemoveEffect("emphasis");
        Assert.False(vm.SelectPulses || Doc(vm).SelectNumber("pulse", "scale", 0) > 0);

        vm.Select(new(CanvasElement.Scene));
        Assert.Equal("", vm.ElementFields.First(f => f.Group == "最小间距").Summary!());
        Field(vm, "最小间距", "最小行高").Set(32.5);
        Assert.Equal((32.5, "已设置"), (Doc(vm).LayoutNumber("item_height"), vm.ElementFields.First(f => f.Group == "最小间距").Summary!()));

        vm.AddPart(ScenePartKind.Ring);
        vm.AddEffect("light");
        Field(vm, "内置光源", "亮度").Set(250.0);
        Field(vm, "内置光源", "颜色").Set("#FF8800");
        Field(vm, "内置光源", "呼吸").Set(true);
        Field(vm, "内置光源", "呼吸周期").Set(4.5);
        vm.AddEffect("bloom");
        Field(vm, "泛光", "强度").Set(150.0);
        Field(vm, "", "纵深").Set(40.0);
        ScenePartId ring = vm.SelectedPart;
        Assert.Equal((2.5, "#FF8800", 4.5, 1.5, 0.4), (Doc(vm).LightNumber(ring, "intensity", 0), Doc(vm).LightColor(ring),
            Doc(vm).LightPulseNumber(ring, "period", 0), Doc(vm).Number(ring, "bloom", 0), Doc(vm).Number(ring, "depth", 0)));
        vm.RemoveEffect("bloom");
        vm.RemoveEffect("light");
        Assert.False(Doc(vm).Has(ring, "bloom") || Doc(vm).HasLight(ring) || vm.PartOwnLightPulses);

        vm.AddModel("crystal.glb", "晶体");
        Field(vm, "", "宝石质感").Set(80.0);
        Field(vm, "", "光照响应").Set(false);
        Assert.Equal((0.8, false), (Doc(vm).Number(vm.SelectedPart, "gem", 0), Doc(vm).IsLit(vm.SelectedPart)));
        Assert.DoesNotContain(vm.ElementFields, f => f.Title is "纵深" or "呼吸" && f.Group != "内置光源");
    }

    /// <summary>环境光影、玻璃覆层和旋转过渡：能改、能读回，关掉就从文件里去掉，旧版又能打开。</summary>
    [Fact]
    public async Task Surroundings_glass_and_turning_round_trip()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.NewScene();
        string before = Doc(vm).MinAppVersion;
        vm.Select(new(CanvasElement.Scene));
        ElementField Around(string title) => Field(vm, "环境反射", title);
        bool Shown(string title) => vm.ElementFields.Any(f => f.Group == "环境反射" && f.Title == title && f.Available?.Invoke() != false);
        Assert.False(Shown("窗光大小") || Shown("天光颜色"));
        vm.AddEffect("contact");
        vm.AddEffect("environment");
        Field(vm, "接触阴影", "强度").Set(60.0);
        Around("强度").Set(80.0);
        Assert.True(Shown("窗光大小") && Shown("天光颜色"));
        Around("窗光大小").Set(150.0);
        Around("窗光方位").Set(-45.0);
        Around("柔和度").Set(20.0);
        string sky = (string)Around("天光颜色").Get();
        Around("天光颜色").Set("#112233");
        SceneDocument s = Doc(vm);
        Assert.Equal((0.6, 0.8, 1.5, -45.0, 0.2, "#112233"), (s.Contact, s.EnvironmentNumber("intensity"), s.EnvironmentNumber("size"),
            s.EnvironmentNumber("turn"), s.EnvironmentNumber("soft"), s.EnvironmentOwnColor("sky")));
        Assert.Equal("3.4.0", s.MinAppVersion);
        Assert.True(vm.EnvironmentRecolored);
        vm.ResetEnvironmentColors();
        Assert.Equal((false, sky), (vm.EnvironmentRecolored, vm.EnvironmentColor("sky")));

        // 有环境可映时不再提示缺灯
        vm.Select(new(CanvasElement.Highlight));
        vm.AddEffect("reflect");
        vm.MaterialMetal = 100;
        Assert.False(vm.ReflectNeedsLight || vm.MaterialNeedsLight);
        vm.EnvironmentStrength = 0;
        vm.SceneContact = 0;
        Assert.True(vm.ReflectNeedsLight);
        vm.WindowSize = 50;
        Assert.Equal((0, before), (Doc(vm).EnvironmentNumber("intensity"), vm.EffectOf("reflect") == EffectState.Own ? before : ""));
        Assert.NotEqual("3.4.0", Doc(vm).MinAppVersion);

        vm.AddEffect("glass");
        Assert.Equal((6.0, 50.0), (vm.GlassThickness, vm.GlassBend));
        Field(vm, "玻璃覆层", "厚度").Set(14.5);
        Field(vm, "玻璃覆层", "折射强度").Set(0.0);
        Field(vm, "玻璃覆层", "反射强度").Set(250.0);
        Assert.Equal(0, vm.GlassTint);
        Field(vm, "玻璃覆层", "染色颜色").Set("#AABBCC");   // 还没有染色时选了颜色，要看得出来
        s = Doc(vm);
        Assert.Equal((14.5, 0.0, 2.5, 0.3, "#AABBCC"), (s.GlassNumber("selected", "thickness"), s.GlassNumber("selected", "bend"),
            s.GlassNumber("selected", "shine"), s.GlassNumber("selected", "tint"), s.GlassColor("selected")));
        Assert.Equal("3.4.0", s.MinAppVersion);
        vm.RemoveEffect("glass");
        Assert.Equal(EffectState.None, vm.EffectOf("glass"));
        vm.GlassTint = 40;
        Assert.DoesNotContain("glass", Doc(vm).Text);

        vm.AddModel("crystal.glb", "晶体");
        vm.AddEffect("react");
        Field(vm, "旋转过渡", "每次转动").Set(-90.0);
        Assert.Equal(-90, Doc(vm).Number(vm.SelectedPart, "react", 0));
        vm.RemoveEffect("react");
        Assert.False(Doc(vm).Has(vm.SelectedPart, "react"));
    }

    /// <summary>没有场景时的效果就是外观里原有的几个键。</summary>
    [Fact]
    public async Task Plain_effects_map_to_the_look()
    {
        AppearanceViewModel vm = await LoadAsync(("shadow_mode", "none"));
        vm.Select(new(CanvasElement.Panel));
        Assert.Equal(new[] { "gradient", "sheen", "shadow" }, vm.Effects);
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
