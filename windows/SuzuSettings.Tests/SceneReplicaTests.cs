using System.Text.Json;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

/// <summary>
/// 内置场景能用的东西，绘境里都要能调：把每个内置场景在各控件上的读数记下来，从空白场景起逐项拨成同样的值。
/// 设了 SUZU_REPLICA_DIR 时把结果写到那里，用来和原场景比画面。
/// </summary>
public sealed class SceneReplicaTests : IDisposable
{
    private const double W = 424, H = 68;   // 示例候选框的大小

    private static readonly string[] SlotControls =
    {
        "MaterialSmooth", "MaterialThickness", "MaterialGrain", "MaterialMetal", "MaterialGlow", "MaterialOpacity",
        "MaterialHasGradient", "MaterialGradientAngle", "MaterialTexture", "TextureInFront", "MaterialReflect", "MaterialLit", "DotSpacing", "DotRadius", "DotStrength",
        "ShapeChamfer", "ShapeElevation", "ShapeLift", "OutlineWidth", "OutlineOpacity", "OutlineSpeed", "OutlineBloom", "OutlineAlign",
    };

    private static readonly string[] PartControls =
    {
        "PartAnchorIndex", "PartDepth", "PartStrength", "PartHeight", "PartLightWidth", "PartLightHeight", "PartSize", "PartTilt",
        "PartYaw", "PartRoll", "PartTurn", "PartFixedSize", "PartDiameter", "PartScaleX", "PartScaleY", "PartLine", "PartTicks", "PartArc",
        "PartTrail", "PartRingGlow", "PartCount", "PartStart", "PartOpacity", "PartFront", "PartBack",
        "PartPulses", "PartPulseAmount", "PartPulsePeriod", "PartPulsePhase",
        "PartSways", "PartSwayX", "PartSwayY", "PartSwayPeriod", "PartSwayPhaseX", "PartSwayPhaseY", "PartSwayZ", "PartSwayPhaseZ",
        "PartShadow", "PartBloom", "PartRingDepth", "PartGem", "PartLit", "PartGlowsItself", "PartOwnLightStrength", "PartOwnLightHeight",
        "PartOwnLightPulses", "PartOwnLightAmount", "PartOwnLightPeriod", "PartOwnLightPhase",
    };

    private static readonly string[] Boards = { "HasPanelBoard", "HasItemBoard", "HasHeaderBoard" };

    private readonly string _dir = Directory.CreateTempSubdirectory("suzu-rep-").FullName;
    public void Dispose() => Directory.Delete(_dir, recursive: true);

    private static string Repo()
    {
        string? d = AppContext.BaseDirectory;
        while (d != null && !Directory.Exists(Path.Combine(d, "core", "render", "themes"))) d = Path.GetDirectoryName(d);
        return d!;
    }

    private async Task<AppearanceViewModel> LoadAsync(string scene)
    {
        var service = new FakeSettingsService { Status = (ControlStatus.Ok, FakeSettingsService.Info("writer") with { UserDir = _dir }) };
        var extras = new Dictionary<string, object>();
        if (scene.Length > 0) extras["scene_theme"] = scene;
        service.Appearance = new AppearanceSettings("horizontal", 16, 5, true, "light") { Extras = AppearanceExtras.From(extras) };
        var vm = new AppearanceViewModel(service, new RecordingFeedback(), new CountingBusy()) { SaveDelay = TimeSpan.FromMilliseconds(20) };
        await vm.ActivateAsync(CancellationToken.None);
        return vm;
    }

    private static object Get(AppearanceViewModel vm, string name) => typeof(AppearanceViewModel).GetProperty(name)!.GetValue(vm)!;
    private static void Put(AppearanceViewModel vm, string name, object value) => typeof(AppearanceViewModel).GetProperty(name)!.SetValue(vm, value);

    /// <summary>逐项拨成原场景的读数，再确认读回来一样，并且属性栏里的滑块都够得着。</summary>
    private static void Copy(AppearanceViewModel from, AppearanceViewModel to, IEnumerable<string> controls, string where)
    {
        List<(string Name, object Value)> want = controls.Select(c => (c, Get(from, c))).ToList();
        foreach (var (name, value) in want) Put(to, name, value);
        foreach (var (name, value) in want) Assert.True(value.Equals(Get(to, name)), $"{where} {name}：要 {value}，得到 {Get(to, name)}");
        foreach (ElementField f in to.ElementFields.Where(f => f.Kind == ElementFieldKind.Slider && f.Available?.Invoke() != false))
        {
            double d = (double)f.Get();
            Assert.True(d == 0 || (d >= f.Minimum && d <= f.Maximum), $"{where} {f.Label}：{d} 超出滑块范围");
        }
    }

    [Theory]
    [InlineData("crystal")]
    [InlineData("frosted_glass")]
    [InlineData("paper_light")]
    [InlineData("liquid_prism")]
    [InlineData("celestial_orrery")]
    public async Task Built_in_scene_can_be_rebuilt_from_a_blank_one(string id)
    {
        string repo = Repo(), text = File.ReadAllText(Path.Combine(repo, "core", "render", "themes", id + ".json"));
        Directory.CreateDirectory(Path.Combine(_dir, "scenes"));
        File.WriteAllText(Path.Combine(_dir, "scenes", "origin.json"), text);
        SceneDocument origin = SceneDocument.Parse("origin", text)!;
        AppearanceViewModel a = await LoadAsync("origin"), b = await LoadAsync("");

        AppearanceColors c = a.DisplayColors;
        foreach (var (key, hex) in new[]
                 {
                     ("panel_bg", c.PanelBackground), ("highlight_bg", c.HighlightBackground), ("text", c.Text), ("highlight_text", c.HighlightText),
                     ("label", c.Label), ("comment", c.Comment), ("color_ai_badge", a.AiBadgeDisplayColor),
                 }) b.SetColor(key, hex[..7]);
        b.NewScene();

        // 灯先放，免得改材质时自动补一盏
        foreach (ScenePartId part in origin.Parts.OrderBy(p => p.Kind == ScenePartKind.Light ? 0 : 1))
        {
            a.Select(new(CanvasElement.ScenePart, part));
            if (part.Kind == ScenePartKind.Model) b.AddModel(origin.String(part, "file", ""), a.PartName);
            else b.AddPart(part.Kind);
            b.PartLinked = false;
            Copy(a, b, PartControls, $"{id} {a.PartName}");
            b.SetPartColor(a.PartColor);
            b.SetPartOwnLightColor(a.PartOwnLightColor);
            Assert.Equal(a.PartOwnLightColor, b.PartOwnLightColor);
            b.PartName = a.PartName;
            double At(string key, int i, double fallback) => origin.Number(part, key, fallback, i);
            b.MovePart(b.SelectedPart, At("position", 0, 0.5) * W + At("offset", 0, 0), At("position", 1, 0.5) * H + At("offset", 1, 0), W, H);
        }

        a.Select(new(CanvasElement.Panel));
        b.Select(new(CanvasElement.Panel));
        b.SceneTemplateIndex = a.SceneTemplateIndex;
        Copy(a, b, Boards, id);
        Assert.Equal(a.MaterialSlotNames, b.MaterialSlotNames);
        var boards = a.MaterialSlotNames.Select((_, i) => (Element: CanvasElement.Panel, Slot: i)).ToList();
        if (a.HasItemBoard) boards.Add((CanvasElement.Card, 0));
        boards.Add((CanvasElement.Highlight, 0));
        foreach (var (element, slot) in boards)
        {
            foreach (AppearanceViewModel vm in new[] { a, b })
            {
                vm.Select(new(element));
                if (element == CanvasElement.Panel) vm.MaterialSlotIndex = slot;
            }
            string where = $"{id} {element} {slot}";
            if (b.MaterialHasOwnColor) b.SetMaterialColor("base", a.MaterialColor);
            Copy(a, b, SlotControls, where);
            if (a.MaterialTexture != "none") b.SetMaterialColor("texture", a.TextureColor);
            Assert.Equal(a.TextureColor, b.TextureColor);
            if (a.MaterialHasGradient) b.SetMaterialColor("gradient", a.MaterialGradientColor);
            if (a.HasOutline)
            {
                b.SetOutlineColor(false, a.OutlineFrom);
                b.SetOutlineColor(true, a.OutlineTo);
                while (b.HasOutlineMiddle) b.RemoveOutlineMiddle();
                if (a.HasOutlineMiddle) b.AddOutlineMiddle();
                if (a.HasOutlineMiddle2) b.AddOutlineMiddle();
                b.SetOutlineMiddle(0, a.OutlineMiddle1);
                b.SetOutlineMiddle(1, a.OutlineMiddle2);
                b.OutlineAngle = a.OutlineAngle;
                Assert.Equal((a.OutlineFrom, a.OutlineTo, a.OutlineMiddle1, a.OutlineMiddle2, a.OutlineAngle),
                    (b.OutlineFrom, b.OutlineTo, b.OutlineMiddle1, b.OutlineMiddle2, b.OutlineAngle));
            }
            Assert.Equal(a.MaterialGradientColor, b.MaterialGradientColor);
        }

        b.SetSceneAmbientColor(a.SceneAmbientColor);
        b.SceneAmbientPercent = a.SceneAmbientPercent;
        b.SceneGlarePercent = a.SceneGlarePercent;
        b.SetSceneTextColor("preedit", a.ScenePreeditColor);
        b.SetSceneTextColor("marker", a.SceneMarkerColor);
        Assert.Equal((a.ScenePreeditColor, a.SceneMarkerColor, a.SceneAmbientColor), (b.ScenePreeditColor, b.SceneMarkerColor, b.SceneAmbientColor));
        await b.PendingSave;

        if (Environment.GetEnvironmentVariable("SUZU_REPLICA_DIR") is { Length: > 0 } dump)
        {
            AppearanceColors d = b.DisplayColors;
            File.WriteAllText(Path.Combine(dump, id + ".scene.json"), b.SceneDraft.Text);
            File.WriteAllText(Path.Combine(dump, id + ".look.json"), JsonSerializer.Serialize(new Dictionary<string, string>
            {
                ["theme"] = "custom", ["color_panel_bg"] = d.PanelBackground, ["color_highlight_bg"] = d.HighlightBackground, ["color_text"] = d.Text,
                ["color_highlight_text"] = d.HighlightText, ["color_label"] = d.Label, ["color_comment"] = d.Comment, ["color_ai_badge"] = b.AiBadgeDisplayColor,
            }));
        }
    }
}
