using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

public sealed class SceneEditTests : IDisposable
{
    private const string Orbit = """
        {
          "version": 1, "name": "轨道",
          "materials": { "a": { "base": "#202040" } },
          "slots": { "panel": { "material": "a" } },
          "lights": [ { "name": "主灯", "position": [0.5, -1, 80], "color": "#FFEEDD" }, { "position": [0, 0, 40] } ],
          "models": [ { "file": "gem.glb", "position": [0.5, 0], "offset": [0, -6], "size": 30, "spin": [0, 40, 0] } ],
          "rings": [ { "size": [1.2, 1.4], "color": "#E5C687", "opacity": [0.7, 0.4], "speed": 10 } ]
        }
        """;

    private static readonly ScenePartId Main = new(ScenePartKind.Light, 0), Second = new(ScenePartKind.Light, 1),
        Gem = new(ScenePartKind.Model, 0), Ring = new(ScenePartKind.Ring, 0);

    private readonly string _dir = Directory.CreateTempSubdirectory("suzu-scene-").FullName;
    private readonly FakeSettingsService _service = new();
    private readonly RecordingFeedback _feedback = new();

    private string Scenes => Path.Combine(_dir, "scenes");

    public void Dispose() => Directory.Delete(_dir, recursive: true);

    private async Task<AppearanceViewModel> LoadAsync()
    {
        Directory.CreateDirectory(Scenes);
        File.WriteAllText(Path.Combine(Scenes, "orbit.json"), Orbit);
        _service.Status = (ControlStatus.Ok, FakeSettingsService.Info("writer") with { UserDir = _dir });
        _service.Appearance = new AppearanceSettings("horizontal", 16, 5, true, "light")
        {
            Extras = AppearanceExtras.From(new Dictionary<string, object> { ["scene_theme"] = "orbit" }),
        };
        var vm = new AppearanceViewModel(_service, _feedback, new CountingBusy()) { SaveDelay = TimeSpan.FromMilliseconds(20) };
        await vm.ActivateAsync(CancellationToken.None);
        return vm;
    }

    /// <summary>改出来的场景文件：草稿和自己保存的。</summary>
    private string[] OwnFiles() => Directory.GetFiles(Scenes, "my-*.json").Concat(Directory.GetFiles(Scenes, "draft-*.json")).ToArray();
    private SceneDocument Saved() => SceneDocument.Parse(Path.GetFileNameWithoutExtension(OwnFiles().Single()), File.ReadAllText(OwnFiles().Single()))!;

    [Fact]
    public void Moving_sticks_to_edges_outside_and_stays_proportional_inside()
    {
        SceneDocument s = SceneDocument.Parse("orbit", Orbit)!;
        double At(ScenePartId p, string key, int i) => s.Number(p, key, 0, i);

        s.Move(Gem, 330, -20, 300, 60);   // 右上角外面：贴着右边和上边，距离固定
        Assert.Equal((1, 0, 30, -20), (At(Gem, "position", 0), At(Gem, "position", 1), At(Gem, "offset", 0), At(Gem, "offset", 1)));
        s.Move(Gem, 75, 45, 300, 60);     // 里面：按比例，不再有固定距离
        Assert.Equal((0.25, 0.75), (At(Gem, "position", 0), At(Gem, "position", 1)));
        Assert.False(s.Has(Gem, "offset"));
        s.Move(Gem, 152, 28, 300, 60);    // 靠近正中吸附
        Assert.Equal((0.5, 0.5), (At(Gem, "position", 0), At(Gem, "position", 1)));

        s.Move(Main, -60, 9000, 300, 60); // 灯光可以在外面，高度不变，越界收回
        Assert.Equal((-0.2, 5, 80), (At(Main, "position", 0), At(Main, "position", 1), At(Main, "position", 2)));
        s.Move(Ring, 150, 30, 0, 0);      // 矩形没有大小时不动
        Assert.False(s.Has(Ring, "position"));
    }

    [Fact]
    public void Broken_documents_are_rejected_and_names_have_a_fallback()
    {
        Assert.Null(SceneDocument.Parse("x", "{"));
        Assert.Null(SceneDocument.Parse("x", "[]"));
        Assert.Null(SceneDocument.Parse("x", """{"lights":[1]}"""));
        Assert.Null(SceneDocument.Parse("x", """{"rings":{}}"""));
        SceneDocument s = SceneDocument.Parse("orbit", Orbit)!;
        Assert.Equal(new[] { "主灯", "灯光 2", "模型", "光环" }, s.Parts.Select(s.NameOf));

        SceneDocument draft = s.Draft(), own = draft.SaveAs(SceneDocument.UniqueName("轨道", new[] { "轨道", "轨道 2" }));
        Assert.Equal((SceneOwner.Original, SceneOwner.Draft, SceneOwner.Own), (s.Owner, draft.Owner, own.Owner));
        Assert.Equal(("draft-orbit", "orbit", "轨道"), (draft.Id, draft.BaseId, draft.Name));
        Assert.Equal(("orbit", "轨道 3", "轨道"), (own.BaseId, own.Name, s.Name));
        Assert.Equal("orbit", own.SaveAs("x").BaseId);
        Assert.True(AppearanceSchema.IsValidFileName(own.Id) && AppearanceSchema.IsValidFileName(draft.Id));
    }

    [Fact]
    public async Task Structure_lists_parts_and_follows_the_selection()
    {
        AppearanceViewModel vm = await LoadAsync();
        int scene = vm.ElementNames.ToList().IndexOf("场景");
        Assert.Equal(new[] { "场景", "主灯", "灯光 2", "模型", "光环", "装饰" }, vm.ElementNames.Skip(scene).Take(6));
        Assert.Equal(new[] { "候选框", "候选词", "翻页", "场景", "装饰" }, vm.Structure.Where(i => i.IsGroup).Select(i => i.Name));

        vm.SelectedElementIndex = scene + 3;
        Assert.Equal(new CanvasTarget(CanvasElement.ScenePart, Gem), vm.Selected);
        Assert.Equal((ScenePartKind.Model, 30, 40), (vm.PartKind, vm.PartSize, vm.PartTurn));

        // 灯光的 size 是发光面，不能当成模型大小或光环比例来读写
        vm.SelectedElementIndex = scene + 1;
        vm.PartLightWidth = 30;
        Assert.Equal((ScenePartKind.Light, 24, 100), (vm.PartKind, vm.PartSize, vm.PartScaleX));
        vm.PartSize = 50;
        vm.PartScaleX = 150;
        Assert.Equal(30, vm.PartLightWidth);

        vm.Select(new(CanvasElement.ScenePart, Ring));
        Assert.Equal(scene + 4, vm.SelectedElementIndex);
        IReadOnlyList<StructureItem> parts = vm.SceneRows;
        Assert.Equal(new[] { "主灯", "灯光 2", "模型", "光环", "候选框" }, parts.Select(i => i.Name));
        vm.Select(parts[0].Target);
        Assert.Same(parts, vm.SceneRows);   // 换着选，不重建列表

        vm.SceneIndex = 0;
        Assert.Equal(CanvasElement.Scene, vm.SelectedElement);
        Assert.Empty(vm.SceneRows);
        Assert.Equal("装饰", vm.ElementNames[scene + 1]);
    }

    [Fact]
    public async Task First_edit_starts_a_draft_and_undo_removes_it()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.Select(new(CanvasElement.ScenePart, Main));
        // 控件回传原值不算改动
        vm.PartStrength = vm.PartStrength;
        vm.PartAnchor = vm.PartAnchor;
        vm.SetPartColor("#ffeedd");
        vm.PartShown = true;
        Assert.False(vm.SceneCanRestore);

        vm.PartStrength = 150;
        Assert.True(vm.SceneCanRestore);
        Assert.Equal(new CanvasTarget(CanvasElement.ScenePart, Main), vm.Selected);
        Assert.Equal(("轨道 · 已修改", "draft-orbit"), (vm.SceneSummary, vm.SceneDraft.Id));
        Assert.Equal(new[] { "无", "轨道 · 已修改" }, vm.SceneChoices);
        Assert.Contains("1.5", vm.SceneDraft.Text);
        await vm.PendingSave;
        Assert.Equal(1.5, Saved().Number(Main, "intensity", 1));
        Assert.Equal(Orbit, File.ReadAllText(Path.Combine(Scenes, "orbit.json")));
        Assert.Equal(vm.SceneDraft.Id, _service.SavedAppearance!.Extras.Text("scene_theme"));

        vm.SetPartColor("#11223380");
        await vm.PendingSave;
        Assert.Equal("#112233", Saved().String(Main, "color", ""));

        vm.UndoCommand.Execute(null);
        Assert.Equal((true, "#FFEEDD", 150), (vm.SceneCanRestore, vm.PartColor, vm.PartStrength));
        await vm.PendingSave;
        Assert.Equal("#FFEEDD", Saved().String(Main, "color", ""));
        vm.UndoCommand.Execute(null);
        Assert.Equal((false, 100, "轨道"), (vm.SceneCanRestore, vm.PartStrength, vm.SceneSummary));
        await vm.PendingSave;
        Assert.Empty(OwnFiles());
        Assert.Equal(new[] { "无", "轨道" }, vm.SceneChoices);

        vm.RedoCommand.Execute(null);
        vm.RedoCommand.Execute(null);
        await vm.PendingSave;
        Assert.Equal("#112233", Saved().String(Main, "color", ""));
        Assert.True(vm.SceneCanRestore);
    }

    [Fact]
    public async Task Dragging_shows_on_the_canvas_first_and_counts_as_one_step()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.MovePart(Ring, 150, 90, 300, 60);   // 自带的先另存一份
        await vm.PendingSave;
        string before = vm.SceneDraft.Text;

        vm.DragPart(Ring, 100, 90, 300, 60, 3);
        vm.DragPart(Ring, 60, 90, 300, 60, 3);
        Assert.Equal(before, vm.SceneDraft.Text);
        Assert.NotEqual(before, vm.CanvasDraft.Text);

        string moved = vm.CanvasDraft.Text;
        vm.CommitDrag();
        Assert.Equal(moved, vm.SceneDraft.Text);
        Assert.Equal(moved, vm.CanvasDraft.Text);
        await vm.PendingSave;
        vm.UndoCommand.Execute(null);
        Assert.Equal(before, vm.SceneDraft.Text);

        // 吸附距离由画布给：差 2 时，3 会吸到正中，1 不会
        vm.DragPart(Ring, 152, 90, 300, 60, 1);
        vm.CommitDrag();
        Assert.NotEqual(0.5, RingX());
        vm.DragPart(Ring, 152, 90, 300, 60, 3);
        vm.CommitDrag();
        Assert.Equal(0.5, RingX());

        double RingX() => SceneDocument.Parse(vm.SceneDraft.Id, vm.SceneDraft.Text)!.Number(Ring, "position", 0, 0);
    }

    [Fact]
    public async Task Hidden_parts_follow_the_eye_and_own_scenes_can_be_renamed_and_deleted()
    {
        AppearanceViewModel vm = await LoadAsync();
        StructureItem Row(ScenePartId p) => vm.Structure.Single(i => i.Part == p);
        Assert.True(Row(Gem).CanHide);
        Row(Gem).Toggle();
        Assert.False(Row(Gem).Shown);
        Assert.True(Row(Ring).Shown);
        vm.MovePart(Ring, 150, 90, 300, 60);
        await vm.PendingSave;
        Assert.True(Saved().IsHidden(Gem));
        Assert.Equal(1.5, Saved().Number(Ring, "position", 0, 1));
        Row(Gem).Toggle();
        await vm.PendingSave;
        Assert.False(Saved().Has(Gem, "hidden"));

        vm.SaveSceneAs("夜灯");
        Assert.True(vm.SceneIsOwn);
        vm.SceneName = "  夜航 ";
        Assert.Equal("夜航", vm.SceneSummary);
        vm.SceneName = "";
        Assert.Equal("夜航", vm.SceneName);
        await vm.PendingSave;
        Assert.Equal("夜航", Saved().Name);

        // 重新读到同一份外观，撤销记录还在
        _service.Appearance = _service.SavedAppearance;
        await vm.ActivateAsync(CancellationToken.None);
        Assert.True(vm.UndoCommand.CanExecute(null));

        await vm.DeleteSceneAsync();
        Assert.Empty(OwnFiles());
        Assert.Equal("轨道", vm.SceneSummary);
        Assert.Equal("orbit", _service.SavedAppearance!.Extras.Text("scene_theme"));
        Assert.False(vm.UndoCommand.CanExecute(null));
    }

    [Fact]
    public async Task Parts_can_pulse_sway_and_centre_and_keep_what_the_scene_wrote()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.Select(new(CanvasElement.ScenePart, Main));
        Assert.False(vm.PartPulses || vm.PartSways);
        vm.PartPulses = false;
        Assert.False(vm.SceneCanRestore);

        vm.PartPulses = true;
        Assert.Equal((35, 3), (vm.PartPulseAmount, vm.PartPulsePeriod));
        vm.PartPulseAmount = 60;
        vm.PartSways = true;
        Assert.True(vm.PartSwaysByRatio && !vm.PartSwaysByDistance && vm.SceneMoves);
        vm.PartSwayX = -20;
        await vm.PendingSave;
        SceneDocument s = Saved();
        Assert.Equal(0.6, s.MoveNumber(Main, "pulse", "amount", 0));
        Assert.Equal((-0.2, 0.1, 3.5), (s.MoveNumber(Main, "motion", "amplitude", 0, 0), s.MoveNumber(Main, "motion", "amplitude", 0, 1), s.MoveNumber(Main, "motion", "period", 0)));
        vm.PartPulses = false;
        await vm.PendingSave;
        Assert.False(Saved().Has(Main, "pulse"));

        // 改周期时，场景里写的相位等其他项不动
        SceneDocument kept = SceneDocument.Parse("a", """{"halos":[{"pulse":{"amount":0.4,"period":6,"phase":90},"position":[0.2,0],"offset":[5,-6]}]}""")!;
        var halo = new ScenePartId(ScenePartKind.Halo, 0);
        kept.SetMoveNumber(halo, "pulse", "period", 4);
        Assert.Equal((90, 4), (kept.MoveNumber(halo, "pulse", "phase", 0), kept.MoveNumber(halo, "pulse", "period", 0)));
        kept.Center(halo, 0);
        Assert.Equal((0.5, 0, -6), (kept.Number(halo, "position", 0, 0), kept.Number(halo, "offset", 0, 0), kept.Number(halo, "offset", 0, 1)));
        kept.Center(halo, 1);
        Assert.False(kept.Has(halo, "offset"));
    }

    [Fact]
    public async Task Added_parts_show_the_values_they_were_given()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.AddModel("crystal.glb", "晶体");
        Assert.Equal((36, 12, 40), (vm.PartSize, vm.PartTilt, vm.PartTurn));
        vm.AddPart(ScenePartKind.Ring);
        Assert.Equal(-2, vm.PartTilt);
    }

    [Fact]
    public async Task Rings_models_and_the_whole_scene_expose_their_details()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.Select(new(CanvasElement.ScenePart, Ring));
        vm.PartTicks = vm.PartTicks;
        vm.PartRingGlow = vm.PartRingGlow;
        vm.SceneTemplateIndex = vm.SceneTemplateIndex;
        vm.SceneGlarePercent = vm.SceneGlarePercent;
        vm.SceneAmbientPercent = vm.SceneAmbientPercent;
        vm.SetSceneAmbientColor(vm.SceneAmbientColor);
        Assert.False(vm.SceneCanRestore);

        vm.PartCount = 12;
        vm.PartStart = -90;
        vm.PartRingGlow = 6;
        vm.PartTicks = 4;
        Assert.False(vm.PartHasArc);
        vm.PartRingGlow = 0;
        vm.Select(new(CanvasElement.ScenePart, Gem));
        vm.PartYaw = 30;
        vm.PartRoll = -45;
        vm.SceneTemplateIndex = 3;
        vm.SceneGlarePercent = 20;
        vm.SceneAmbientPercent = 55;
        vm.SetSceneAmbientColor("#DDE2FFFF");
        await vm.PendingSave;
        SceneDocument s = Saved();
        Assert.Equal((12, -90, 4, false), (s.Number(Ring, "count", 0), s.Number(Ring, "start", 0), s.Number(Ring, "ticks", 0), s.Has(Ring, "glow")));
        Assert.Equal((30, -45), (s.Number(Gem, "rotation", 0, 1), s.Number(Gem, "rotation", 0, 2)));
        Assert.Equal(("card_grid", 0.2, 0.55, "#DDE2FF"), (s.Template, s.Glare, s.AmbientIntensity, s.AmbientColor));
        vm.SceneTemplateIndex = 0;
        vm.SceneGlarePercent = 0;
        Assert.DoesNotContain("template", vm.SceneDraft.Text);
        Assert.DoesNotContain("glare", vm.SceneDraft.Text);
    }

    /// <summary>滑块绑定后会把值压进自己的范围再写回来，范围容不下就等于擅自改了场景。</summary>
    [Fact]
    public async Task Motion_tracks_never_clamp_the_speed_a_scene_came_with()
    {
        Directory.CreateDirectory(Scenes);
        AppearanceViewModel vm = await LoadAsync();
        File.WriteAllText(Path.Combine(Scenes, "orbit.json"), Orbit.Replace("\"speed\": 10", "\"speed\": -300").Replace("[0, 40, 0]", "[0, 720, 0]"));
        await vm.ActivateAsync(CancellationToken.None);
        MotionTrack gem = vm.MotionTracks.Single(t => t.Target.Part == Gem), ring = vm.MotionTracks.Single(t => t.Target.Part == Ring);
        Assert.Equal((-180.0, 720.0, 720.0), (gem.Minimum, gem.Maximum, gem.Speed));
        Assert.Equal((-300.0, 180.0, -300.0), (ring.Minimum, ring.Maximum, ring.Speed));
        foreach (MotionTrack t in new[] { gem, ring }) t.Speed = Math.Clamp(t.Speed, t.Minimum, t.Maximum);
        Assert.Empty(OwnFiles());

        // 拖慢之后范围不变，滑块不会在手里跳
        ring.Speed = -100;
        await vm.PendingSave;
        Assert.Equal(-100, Saved().Number(Ring, "speed", 0));
        Assert.Same(ring, vm.MotionTracks.Single(t => t.Target.Part == Ring));
        ring.Reverse();
        Assert.Equal(100, ring.Speed);
        ring.Stop();
        Assert.False(ring.IsActive);
        Assert.Equal(720, gem.Speed);
    }

    [Fact]
    public async Task Pausing_the_scene_remembers_the_speed()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.SceneSpeedPercent = 150;
        vm.ToggleScenePlay();
        Assert.Equal(0, vm.SceneSpeedPercent);
        Assert.False(vm.ScenePlaying);
        vm.ToggleScenePlay();
        Assert.Equal(150, vm.SceneSpeedPercent);
    }

    [Fact]
    public async Task Layers_follow_depth_and_can_be_dragged()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.Select(new(CanvasElement.ScenePart, Gem));
        string Order() => string.Join(" ", vm.SceneRows.Select(i => i.Name));
        // from、to 是大纲里的第几行；两个灯光排在最上面，不算层
        void Drag(int from, int to)
        {
            List<StructureItem> list = vm.SceneRows.ToList();
            StructureItem item = list[from];
            list.RemoveAt(from);
            list.Insert(to, item);
            vm.PlaceLayer(item, list.TakeWhile(i => i != item).Count(i => i.CanDrag || i.IsDivider));
        }

        Assert.True(vm.CanReorderLayers && vm.PartHasDepth);
        Assert.Equal(("主灯 灯光 2 模型 光环 候选框", 5), (Order(), vm.PartDepth));
        Drag(2, 4);   // 越过候选框
        Assert.Equal("主灯 灯光 2 光环 候选框 模型", Order());
        Assert.True(vm.PartDepth < 0);
        Assert.Equal(new CanvasTarget(CanvasElement.ScenePart, Gem), vm.Selected);
        Drag(4, 0);   // 放到灯光上面：收到最前
        Assert.Equal("主灯 灯光 2 模型 光环 候选框", Order());
        Assert.False(vm.CanMoveLayer(Gem, LayerMove.Forward));
        double front = vm.PartDepth;
        Drag(2, 0);   // 已经在最前，列表要恢复原样
        Assert.Equal(("主灯 灯光 2 模型 光环 候选框", front), (Order(), vm.PartDepth));

        vm.MoveLayer(Gem, LayerMove.Backward);
        Assert.Equal("主灯 灯光 2 光环 模型 候选框", Order());
        vm.MoveLayer(Gem, LayerMove.Back);
        Assert.Equal("主灯 灯光 2 光环 候选框 模型", Order());
        Assert.False(vm.CanMoveLayer(Gem, LayerMove.Back));
        vm.PartDepth = 40;
        Assert.Equal(("主灯 灯光 2 模型 光环 候选框", 40), (Order(), vm.PartDepth));
        await vm.PendingSave;
        Assert.Equal((40, "3.1.0"), (Saved().Depth(Gem), Saved().MinAppVersion));

        vm.PartSways = true;
        vm.PartSwayX = 200;
        vm.PartSwayZ = 60;
        vm.PartSwayPhaseZ = 90;
        Assert.Equal((200, 60, 90), (vm.PartSwayX, vm.PartSwayZ, vm.PartSwayPhaseZ));

        // 灯光没有前后
        vm.Select(new(CanvasElement.ScenePart, Main));
        vm.PartDepth = 9;
        Assert.True(!vm.PartHasDepth && vm.PartDepth == 0 && !vm.CanMoveLayer(Main, LayerMove.Front));
        while (vm.UndoCommand.CanExecute(null)) vm.UndoCommand.Execute(null);
        vm.Select(new(CanvasElement.ScenePart, Gem));
        Assert.Equal(("主灯 灯光 2 模型 光环 候选框", 5), (Order(), vm.PartDepth));
    }

    [Fact]
    public async Task Linked_parts_move_in_depth_together()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.AddPart(ScenePartKind.Ring);
        ScenePartId first = vm.SelectedPart;
        vm.AddPart(ScenePartKind.Ring);
        ScenePartId second = vm.SelectedPart;
        Assert.True(vm.PartHasLinks);
        vm.PartDepth = 30;
        vm.Select(new(CanvasElement.ScenePart, first));
        Assert.Equal(30, vm.PartDepth);
        vm.PartLinked = false;
        vm.PartDepth = 50;
        vm.PartLinked = true;
        vm.PartDepth = 60;   // 相互的距离不变
        vm.Select(new(CanvasElement.ScenePart, second));
        Assert.Equal(40, vm.PartDepth);
    }

    [Fact]
    public async Task Parts_can_be_added_duplicated_and_deleted_with_undo()
    {
        AppearanceViewModel vm = await LoadAsync();
        int before = vm.Structure.Count;
        foreach (ScenePartKind kind in new[] { ScenePartKind.Light, ScenePartKind.Ring, ScenePartKind.Halo })
        {
            vm.AddPart(kind);
            Assert.Equal(kind, vm.PartKind);
            Assert.Equal(vm.Selected, vm.Structure[vm.SelectedElementIndex].Target);
            Assert.Contains(vm.SceneRows, i => i.Target == vm.Selected);
            await vm.PendingSave;
        }
        vm.AddModel("crystal.glb", "金色晶体");
        Assert.Equal(("金色晶体", before + 4), (vm.PartName, vm.Structure.Count));
        await vm.PendingSave;
        Assert.Equal(new[] { 3, 2, 2, 1 }, new[] { ScenePartKind.Light, ScenePartKind.Model, ScenePartKind.Ring, ScenePartKind.Halo }
            .Select(k => Saved().Parts.Count(p => p.Kind == k)));

        vm.DuplicatePart();
        Assert.Equal("金色晶体 副本", vm.PartName);
        await vm.PendingSave;
        Assert.Equal((14, -12), (Saved().Number(vm.SelectedPart, "offset", 0, 0), Saved().Number(vm.SelectedPart, "offset", 0, 1)));

        // 删掉前面的，后面的序号前移；撤销后原样回来，也不会选错部件
        vm.Select(new(CanvasElement.ScenePart, Gem));
        vm.DeletePart();
        Assert.Equal(CanvasElement.Scene, vm.SelectedElement);
        await vm.PendingSave;
        Assert.Equal("金色晶体", Saved().NameOf(Gem));
        vm.Select(new(CanvasElement.ScenePart, Gem));
        vm.UndoCommand.Execute(null);
        Assert.Equal(CanvasElement.Scene, vm.SelectedElement);
        await vm.PendingSave;
        Assert.Equal("gem.glb", Saved().String(Gem, "file", ""));

        // 一路撤销，回到原来的场景
        while (vm.UndoCommand.CanExecute(null)) vm.UndoCommand.Execute(null);
        await vm.PendingSave;
        Assert.Equal(("轨道", before), (vm.SceneSummary, vm.Structure.Count));
        Assert.Empty(OwnFiles());
    }

    /// <summary>图层列表里选几个一起隐藏、删除，撤销一步回来；删的顺序不影响剩下的是谁。</summary>
    [Fact]
    public async Task Several_layers_can_be_hidden_and_deleted_at_once()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.NewScene();
        for (int i = 0; i < 4; i++) { vm.AddPart(ScenePartKind.Halo); vm.PartName = $"光柱 {i}"; }
        vm.AddPart(ScenePartKind.Light);
        await vm.PendingSave;
        CanvasTarget Halo(int i) => new(CanvasElement.ScenePart, new(ScenePartKind.Halo, i));
        SceneDocument Now() => SceneDocument.Parse(vm.SceneDraft.Id, vm.SceneDraft.Text)!;
        CanvasTarget light = new(CanvasElement.ScenePart, new(ScenePartKind.Light, 0));

        vm.Select(Halo(0));
        vm.SelectLayers(new[] { Halo(0), Halo(2), light }, light);
        Assert.Equal((Halo(0), 3), (vm.Selected, vm.SelectedParts.Count));   // 属性栏还是先点的那个
        vm.ShowSelectedParts(false);
        Assert.Equal(new[] { true, false, true, false }, Enumerable.Range(0, 4).Select(i => Now().IsHidden(Halo(i).Part)));
        await vm.PendingSave;
        vm.DeletePart();
        Assert.Equal(new[] { "光柱 1", "光柱 3" }, Now().Parts.Select(Now().NameOf));
        Assert.Equal((CanvasElement.Scene, 0), (vm.SelectedElement, vm.SelectedParts.Count));
        await vm.PendingSave;
        vm.UndoCommand.Execute(null);
        Assert.Equal(5, Now().Parts.Count);

        // 再点其中一个就只剩它；别的分组不能多选
        vm.SelectLayers(new[] { Halo(1), Halo(2) }, Halo(2));
        vm.Select(vm.Selected);
        Assert.Single(vm.SelectedParts);
        vm.SelectLayers(new CanvasTarget[] { new(CanvasElement.Panel), new(CanvasElement.Preedit) }, new(CanvasElement.Preedit));
        Assert.Equal((CanvasElement.Preedit, 0), (vm.SelectedElement, vm.SelectedParts.Count));
    }

    [Fact]
    public async Task Adding_stops_at_the_engine_limit_and_works_without_a_scene()
    {
        AppearanceViewModel vm = await LoadAsync();
        for (int i = 0; i < 5; i++) vm.AddPart(ScenePartKind.Light);
        await vm.PendingSave;
        Assert.Equal(4, Saved().Parts.Count(p => p.Kind == ScenePartKind.Light));
        Assert.Equal("灯光已经有 4 个", _feedback.Last.Title);

        vm.SceneIndex = 0;
        vm.AddPart(ScenePartKind.Ring);
        Assert.Equal(("无 · 已修改", ScenePartKind.Ring), (vm.SceneSummary, vm.PartKind));   // 没有场景时从原版候选框起一份
        await vm.PendingSave;

        vm.SceneIndex = 1;
        vm.SceneFailed = true;   // 场景文件有误时不动它
        vm.AddPart(ScenePartKind.Ring);
        Assert.Equal("这个场景打不开", _feedback.Last.Title);
    }

    [Fact]
    public async Task Renaming_and_speed_update_the_list_and_the_motion_tab()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.Select(new(CanvasElement.ScenePart, Second));
        vm.PartName = " 侧光 ";
        Assert.Equal("侧光", vm.ElementNames[vm.SelectedElementIndex]);
        vm.PartName = "";
        Assert.Equal("灯光 2", vm.PartName);

        Assert.True(vm.SceneMoves);
        vm.Select(new(CanvasElement.ScenePart, Gem));
        vm.PartTurn = 0;
        Assert.True(vm.SceneMoves);
        vm.Select(new(CanvasElement.ScenePart, Ring));
        vm.PartTurn = 0;
        Assert.False(vm.SceneMoves);
        vm.PartArc = 40;
        vm.PartTrail = true;
        await vm.PendingSave;
        Assert.Equal((40, true), (Saved().Number(Ring, "arc", 0), Saved().Flag(Ring, "trail")));
    }

    [Fact]
    public async Task Imported_models_are_checked_stored_once_and_cleaned_up()
    {
        AppearanceViewModel vm = await LoadAsync();
        string file = Path.Combine(_dir, "小猫.glb");
        File.WriteAllBytes(file, new byte[] { 1, 2, 3 });
        string[] Models() => Directory.GetFiles(Scenes, "*.glb");
        File.WriteAllText(Path.Combine(Scenes, "mine.glb"), "user file");

        await vm.ImportModelAsync(file, _ => "textures are not supported");
        Assert.Contains("贴图", _feedback.Last.Message);
        Assert.False(vm.SceneCanRestore);
        Assert.Single(Models());

        await vm.ImportModelAsync(file, _ => null);
        Assert.Equal("小猫", vm.PartName);
        await vm.ImportModelAsync(file, _ => null);
        Assert.Equal(2, Models().Length);
        await vm.PendingSave;
        string stored = Saved().String(vm.SelectedPart, "file", "");
        Assert.True(File.Exists(Path.Combine(Scenes, stored)));
        Assert.True(AppearanceSchema.IsValidFileName(stored));

        // 还能撤销时不清理；重新打开设置后，没有场景引用的才删，用户自己放的不动
        vm.SaveSceneAs("猫");
        await vm.DeleteSceneAsync();
        Assert.Equal(new[] { "mine.glb" }, Models().Select(Path.GetFileName));

        File.WriteAllBytes(file, new byte[SceneModels.MaxBytes + 1]);
        await vm.ImportModelAsync(file, _ => null);
        Assert.Contains("8 MB", _feedback.Last.Message);
    }

    [Theory]
    [InlineData("too many vertices", "减面")]
    [InlineData("too much overlapping surface", "叠在一起")]
    [InlineData("skinning is not supported", "骨骼")]
    [InlineData("unsupported extension KHR_draco_mesh_compression", "压缩")]
    [InlineData("no triangles", "没有可以显示")]
    [InlineData("truncated chunk", "不是有效")]
    public void Model_errors_are_explained(string reason, string expected) => Assert.Contains(expected, SceneModels.Explain(reason));

    /// <summary>天界仪轨：线、两种刻度和两颗流星在同一条轨道上，另有一条外环。</summary>
    [Fact]
    public async Task Coinciding_rings_are_picked_by_what_is_visible_and_resized_together()
    {
        AppearanceViewModel vm = await LoadAsync();
        string root = AppContext.BaseDirectory;
        while (!Directory.Exists(Path.Combine(root, "core", "render", "themes"))) root = Path.GetDirectoryName(root)!;
        // 晶体改用自带的灯以后，主题里不再有它身后的光晕，这里补一个同心的
        var theme = (System.Text.Json.Nodes.JsonObject)System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(Path.Combine(root, "core", "render", "themes", "celestial_orrery.json")))!;
        System.Text.Json.Nodes.JsonArray halos = theme["halos"]!.AsArray();
        halos.Add(System.Text.Json.Nodes.JsonNode.Parse("""{ "name": "晶体光晕", "position": [0.5, 0], "offset": [0, -6], "diameter": 60, "color": "#FBE3A7" }"""));
        File.WriteAllText(Path.Combine(Scenes, "celestial_orrery.json"), theme.ToJsonString());
        await vm.ActivateAsync(CancellationToken.None);
        vm.SceneIndex = vm.SceneChoices.ToList().IndexOf("天界仪轨");
        ScenePartId R(int i) => new(ScenePartKind.Ring, i);
        string Name(CanvasTarget t) => vm.Structure.Single(i => i.Target == t).Name;

        // 引擎给的五个环位置完全相同，点在轨道上选中的是看得见的那条线
        var parts = Enumerable.Range(1, 5).Select(i => new CanvasPart(R(i), false, 300, 100, 280, 60) { Sparse = vm.IsSparsePart(R(i)) }).ToList();
        List<CanvasRegion> all = CanvasHit.Compose(Array.Empty<CanvasRegion>(), new CanvasPanel(50, 70, 500, 60, 1), DecorPreview.None, parts);
        List<CanvasTarget> hits = CanvasHit.At(all, 580, 100, 3);
        Assert.Equal(5, hits.Count);
        vm.Select(CanvasHit.Pick(hits, vm.Selected, again: false));
        Assert.Equal("金色轨道", Name(vm.Selected));
        Assert.True(vm.PartHasLinks && vm.PartLinked);

        // 调宽度，重合的一起变；外环和颜色不受影响
        vm.PartScaleX = 150;
        vm.PartTilt = 5;
        vm.SetPartColor("#FF0000");
        await vm.PendingSave;
        foreach (int i in new[] { 1, 2, 3, 4, 5 }) Assert.Equal((1.5, 5), (Saved().Number(R(i), "size", 0, 0), Saved().Number(R(i), "tilt", 0)));
        Assert.Equal(1.2, Saved().Number(R(0), "size", 0, 0));
        Assert.Equal("#E5C687", Saved().String(R(2), "color", ""));

        // 点别处再点回来，还是这个环，值也还在；紧接着连点才往下选
        var text = new CanvasTarget(CanvasElement.Text);
        CanvasTarget orbit = vm.Selected;
        Assert.Equal(orbit, CanvasHit.Pick(hits, orbit, again: false));
        vm.Select(text);
        vm.Select(CanvasHit.Pick(hits, vm.Selected, again: false));
        Assert.Equal((orbit, 150, "#FF0000"), (vm.Selected, vm.PartScaleX, vm.PartColor));
        CanvasTarget below = CanvasHit.Pick(hits, orbit, again: true);
        Assert.NotEqual(orbit, below);
        vm.Select(below);
        Assert.Equal(150, vm.PartScaleX);
        Assert.Equal(below, CanvasHit.Pick(hits, below, again: false));

        // 关掉联动只动自己，动过之后就不再重合；换一个部件时联动恢复
        vm.PartLinked = false;
        vm.PartScaleX = 80;
        Assert.False(vm.PartHasLinks);
        vm.Select(orbit);
        Assert.Equal((true, 150), (vm.PartLinked, vm.PartScaleX));

        // 晶体和它身后的光晕一起移动
        vm.Select(new(CanvasElement.ScenePart, Gem));
        Assert.Contains("晶体光晕", vm.PartLinkSummary);
        vm.MovePart(Gem, 320, -10, 300, 60);
        await vm.PendingSave;
        var gemHalo = new ScenePartId(ScenePartKind.Halo, halos.Count - 1);
        Assert.Equal((1, 20, -10), (Saved().Number(gemHalo, "position", 0, 0), Saved().Number(gemHalo, "offset", 0, 0), Saved().Number(gemHalo, "offset", 0, 1)));
    }

    [Fact]
    public async Task Switching_right_after_an_edit_still_saves_it()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.Select(new(CanvasElement.ScenePart, Gem));
        vm.PartSize = 50;
        vm.SceneIndex = 0;
        await vm.PendingSave;
        Assert.Equal(50, Saved().Number(Gem, "size", 0));
        Assert.Equal(new[] { "无", "轨道 · 已修改" }, vm.SceneChoices);
        Assert.Equal(0, vm.SceneIndex);
        vm.SceneIndex = 1;   // 切回来还是改过的样子
        vm.Select(new(CanvasElement.ScenePart, Gem));
        Assert.Equal(50, vm.PartSize);
    }

    [Fact]
    public async Task Save_as_resets_the_original_and_restore_can_be_undone()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.Select(new(CanvasElement.ScenePart, Main));
        vm.PartStrength = 150;
        await vm.PendingSave;
        Assert.Equal("轨道 2", vm.SuggestedSceneName);

        vm.RestoreScene();
        Assert.Equal(("轨道", false, 100.0), (vm.SceneSummary, vm.SceneCanRestore, vm.PartStrength));
        await vm.PendingSave;
        Assert.Empty(OwnFiles());
        vm.UndoCommand.Execute(null);
        Assert.Equal(("轨道 · 已修改", 150.0), (vm.SceneSummary, vm.PartStrength));
        await vm.PendingSave;
        Assert.Equal("draft-orbit", Saved().Id);

        vm.SaveSceneAs("夜灯");
        Assert.Equal(("夜灯", true, 150.0), (vm.SceneSummary, vm.SceneIsOwn, vm.PartStrength));
        Assert.Equal(new[] { "无", "夜灯", "轨道" }.Order(), vm.SceneChoices.Order());
        await vm.PendingSave;
        Assert.StartsWith("my-orbit-", Saved().Id);   // 草稿没有了，只剩另存的

        vm.UndoCommand.Execute(null);
        await vm.PendingSave;
        Assert.Equal(("draft-orbit", "轨道 · 已修改"), (Saved().Id, vm.SceneSummary));

        // 重新打开设置，修改还在
        _service.Appearance = _service.SavedAppearance;
        var again = new AppearanceViewModel(_service, _feedback, new CountingBusy());
        await again.ActivateAsync(CancellationToken.None);
        Assert.Equal(("轨道 · 已修改", true), (again.SceneSummary, again.SceneCanRestore));
    }

    /// <summary>用回原样（例如应用外观包）后又改：之前的草稿不能悄悄盖掉。</summary>
    [Fact]
    public async Task An_older_draft_is_kept_when_the_original_is_edited_again()
    {
        AppearanceViewModel vm = await LoadAsync();
        SceneDocument old = SceneDocument.Parse("orbit", Orbit)!.Draft();
        old.SetNumber(Main, "intensity", 3);
        File.WriteAllText(Path.Combine(Scenes, "draft-orbit.json"), old.Text);
        await vm.ActivateAsync(CancellationToken.None);
        Assert.False(vm.SceneCanRestore);
        vm.Select(new(CanvasElement.ScenePart, Main));
        vm.PartStrength = 150;
        await vm.PendingSave;
        Assert.Equal("之前的修改已另存", _feedback.Last.Title);
        double[] kept = OwnFiles().Select(f => SceneDocument.Parse(Path.GetFileNameWithoutExtension(f), File.ReadAllText(f))!)
            .OrderBy(d => d.Owner).Select(d => d.Number(Main, "intensity", 1)).ToArray();
        Assert.Equal(new[] { 3, 1.5 }, kept);
    }

    [Fact]
    public async Task A_light_added_along_the_way_is_announced_and_can_be_taken_back()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.NewScene();
        vm.Select(new(CanvasElement.Panel));
        double ambient = vm.SceneAmbientPercent;
        vm.MaterialSmooth = 70;   // 只改一项不加灯，只提示
        Assert.Equal((true, false, ambient), (vm.MaterialNeedsLight, vm.LightAdded, vm.SceneAmbientPercent));
        vm.AddMainLight();
        Assert.Equal((false, true), (vm.MaterialNeedsLight, vm.LightAdded));
        Assert.StartsWith("已添加主灯", vm.LightNotice);
        vm.RemoveAddedLight();
        Assert.Equal((true, false, ambient), (vm.MaterialNeedsLight, vm.LightAdded, vm.SceneAmbientPercent));
    }

    /// <summary>换材质顺带放的主灯，换回哑光时一起去掉；自己调过的留着。</summary>
    [Fact]
    public async Task Going_back_to_matte_takes_back_the_light_it_brought()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.NewScene();
        string blank = SceneDocument.Parse(vm.SceneDraft.Id, vm.SceneDraft.Text)!.TextWithoutName();
        double ambient = vm.SceneAmbientPercent;
        int Material(string name) => vm.MaterialChoices.ToList().IndexOf(name);
        int Lights() => SceneDocument.Parse(vm.SceneDraft.Id, vm.SceneDraft.Text)!.Parts.Count(p => p.Kind == ScenePartKind.Light);
        vm.Select(new(CanvasElement.Panel));
        vm.MaterialIndex = Material("金属");
        vm.MaterialIndex = Material("玻璃");          // 中间换过别的也一样
        Assert.Equal(1, Lights());
        vm.Select(new(CanvasElement.Scene));
        vm.Select(new(CanvasElement.Panel));
        vm.MaterialIndex = Material("哑光");
        Assert.Equal((0, ambient), (Lights(), vm.SceneAmbientPercent));

        vm.MaterialIndex = Material("金属");
        vm.SceneAmbientPercent = 77;
        vm.MaterialIndex = Material("哑光");
        Assert.Equal((1, 77), (Lights(), vm.SceneAmbientPercent));
    }

    [Fact]
    public async Task Removing_the_scene_returns_to_the_plain_look_and_can_be_undone()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.NewScene();
        await vm.PendingSave;
        Assert.False(vm.HasOtherScenes);
        vm.RemoveScene();
        Assert.True(vm.SceneInactive && vm.HasOtherScenes);
        await vm.PendingSave;
        vm.UndoCommand.Execute(null);
        Assert.True(vm.SceneActive);
    }

    [Fact]
    public void Parts_are_hit_by_shape_and_layer()
    {
        CanvasRegion[] native =
        {
            new(CanvasElement.Panel, 100, 100, 400, 80),
            new(CanvasElement.Highlight, 110, 105, 100, 70),
            new(CanvasElement.HighlightText, 130, 120, 60, 40),
        };
        var halo = new ScenePartId(ScenePartKind.Halo, 0);
        CanvasPart[] parts =
        {
            new(halo, true, 300, 140, 280, 100),
            new(Ring, false, 300, 140, 240, 60) { Stroke = 2 },
            new(Gem, false, 300, 90, 30, 30),
            new(Main, false, 300, 90, 0, 0),
        };
        List<CanvasRegion> all = CanvasHit.Compose(native, new CanvasPanel(100, 100, 400, 80, 2), DecorPreview.None, parts);
        List<CanvasElement> Kinds(double x, double y, bool lights = false) => CanvasHit.At(all, x, y, 3, lights).Select(h => h.Element).ToList();

        Assert.Equal(new[] { CanvasElement.HighlightText, CanvasElement.Highlight, CanvasElement.Panel, CanvasElement.ScenePart }, Kinds(160, 140));
        Assert.Equal(Gem, CanvasHit.At(all, 300, 90, 3, lights: false)[0].Part);
        Assert.Equal(Main, CanvasHit.At(all, 300, 90, 3)[0].Part);
        Assert.Equal(Ring, CanvasHit.At(all, 540, 140, 3)[0].Part);
        Assert.Equal(halo, CanvasHit.At(all, 560, 140, 3)[0].Part);
        Assert.Empty(CanvasHit.At(all, 575, 50, 3));   // 外框里、椭圆外

        // 光环倾斜 90 度后，长轴在竖直方向
        CanvasRegion turned = all.Single(r => r.Part.Id == Ring) is var r ? r with { Part = r.Part with { Tilt = Math.PI / 2 } } : default;
        Assert.True(turned.Contains(300, 380, 3) && turned.Contains(360, 140, 3) && !turned.Contains(540, 140, 3));
    }
}
