using System.Text;
using System.Text.Json.Nodes;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.Services.ThemeKit;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

/// <summary>粒子、透光材质、色散和高动态范围。与 Mac 的 SceneSelfCheck+Parts.swift 对应。</summary>
public sealed class ParticleTests : IDisposable
{
    private readonly string _dir = Path.Combine(Path.GetTempPath(), "suzu-particle-" + Guid.NewGuid().ToString("N"));
    private readonly FakeSettingsService _service = new();
    private readonly RecordingFeedback _feedback = new();

    public ParticleTests() => Directory.CreateDirectory(Path.Combine(_dir, "scenes"));
    public void Dispose() => Directory.Delete(_dir, recursive: true);

    private async Task<AppearanceViewModel> LoadAsync()
    {
        _service.Status = (ControlStatus.Ok, FakeSettingsService.Info("writer") with { UserDir = _dir });
        _service.Appearance = new AppearanceSettings("horizontal", 16, 5, true, "light");
        var vm = new AppearanceViewModel(_service, _feedback, new CountingBusy()) { SaveDelay = TimeSpan.FromMilliseconds(20) };
        await vm.ActivateAsync(CancellationToken.None);
        vm.NewScene();
        return vm;
    }

    private static string Needs(AppearanceViewModel vm) => SceneDocument.Parse(vm.SceneDraft.Id, vm.SceneDraft.Text)!.MinAppVersion;
    private static JsonObject Part(AppearanceViewModel vm, string list) => (JsonObject)JsonNode.Parse(vm.SceneDraft.Text)![list]![vm.SelectedPart.Index]!;
    private static ElementField Row(AppearanceViewModel vm, string title, string section = "") =>
        vm.ElementFields.Single(f => f.Label == title && (section.Length == 0 || f.Section == section) && f.Available?.Invoke() != false);

    /// <summary>引擎认这份场景：界面上调到两头也不能写出引擎不收的值。</summary>
    private void Loads(AppearanceViewModel vm) => Assert.Null(ThemeEngine.Check(vm.SceneDraft.Text, _dir));

    [Fact]
    public async Task Particles_are_added_and_edited()
    {
        AppearanceViewModel vm = await LoadAsync();
        foreach (var (id, name) in new[] { ("sparks", "火花"), ("stardust", "星屑"), ("bubbles", "气泡"), ("snow", "飘雪"), ("petals", "花瓣") })
        {
            vm.AddParticles(id);
            Assert.Equal((ScenePartKind.Particles, name, "4.2.0"), (vm.PartKind, vm.PartName, Needs(vm)));
            Assert.Equal(new[] { "变换", "外观", "发射", "运动" }, vm.InspectorCards.Where(c => c.Effect.Length == 0).Select(c => c.Title));
            Assert.Equal(new[] { 0, 0, 1, 1 }, vm.InspectorCards.Where(c => c.Effect.Length == 0).Select(vm.PageOf));
            // 每条滑块拉到两头，引擎都收
            foreach (ElementField f in vm.ElementFields.Where(f => f.Kind == ElementFieldKind.Slider && f.Effect.Length == 0))
            {
                if (f.Available?.Invoke() == false) continue;
                f.Set(f.Minimum);
                f.Set(f.Maximum);
            }
            Loads(vm);
        }

        vm.UseParticlePreset("snow");
        Assert.Equal(("飘雪", "dot", false), (vm.PartName, vm.ParticleShape, vm.EffectOf("bloom") == EffectState.Own));
        vm.PartName = "我的雪";
        vm.UseParticlePreset("sparks");
        Assert.Equal("我的雪", vm.PartName);
        double seed = Part(vm, "particles")["seed"]?.GetValue<double>() ?? 1;
        vm.ReseedParticles();
        Assert.NotEqual(seed, Part(vm, "particles")["seed"]!.GetValue<double>());

        // 两个数推着走
        Row(vm, "大小最小值").Set(10.0);
        Assert.Equal(new[] { 10.0, 10.0 }, Part(vm, "particles")["size"]!.AsArray().Select(v => v!.GetValue<double>()));

        vm.ParticleRamp = false;
        Assert.Single(vm.ParticleStops);
        Assert.Null(Part(vm, "particles")["stops"]);
        vm.ParticleRamp = true;
        Assert.Equal(2, Part(vm, "particles")["stops"]!.AsArray().Count);

        vm.ParticleShape = "picture";
        Assert.NotNull(Part(vm, "particles")["rows"]);
        Loads(vm);
        await vm.ImportParticlePictureAsync(SpriteTests.Picture(Path.Combine(_dir, "雪.png"), 6, 6, 0xFF336699));
        Assert.Equal((6, null), (Part(vm, "particles")["rows"]!.AsArray().Count, Part(vm, "particles")["colors"]));
        Loads(vm);

        vm.AddParticles("petals");
        vm.AddParticles("petals");   // 第七个放不下
        Assert.Contains("已经有 6 个", _feedback.Last.Title + _feedback.Last.Message);
    }

    [Fact]
    public async Task Clear_material_comes_from_presets_or_the_model()
    {
        AppearanceViewModel vm = await LoadAsync();
        byte[] plain = File.ReadAllBytes(FindModel("crystal.glb"));
        File.WriteAllBytes(Path.Combine(_dir, "scenes", "crystal.glb"), plain);
        vm.AddModel("crystal.glb", "晶体");
        Assert.False(vm.PartClear);
        Assert.NotNull(Row(vm, "宝石质感"));
        vm.AddEffect("refract");
        Assert.Equal((true, "gem", "4.2.0"), (vm.PartClear, vm.PartClearPreset, Needs(vm)));
        Assert.DoesNotContain(vm.ElementFields, f => f.Label == "宝石质感" && f.Available?.Invoke() != false);
        foreach (string id in new[] { "glass", "ice", "own", "gem", "water" })
        {
            vm.PartClearPreset = id;
            Assert.Equal(id, vm.PartClearPreset);
            Loads(vm);
        }
        Row(vm, "透光度").Set(60.0);
        Assert.Equal(("", 1.33, 60.0), (vm.PartClearPreset, Row(vm, "折射率").Get(), Row(vm, "透光度").Get()));
        vm.RemoveEffect("refract");
        Assert.DoesNotContain("refract", vm.SceneDraft.Text);

        string file = Path.Combine(_dir, "glassy.glb");
        File.WriteAllBytes(file, Glassy(plain));
        await vm.ImportModelAsync(file, NativeCheck);
        Assert.Equal(("glassy", true, "own"), (vm.PartName, vm.PartClear, vm.PartClearPreset));
        Assert.Equal((90.0, 1.7), (Row(vm, "透光度").Get(), Row(vm, "折射率").Get()));
    }

    [Fact]
    public async Task Dispersion_and_dynamic_range_are_saved()
    {
        AppearanceViewModel vm = await LoadAsync();
        vm.Select(new(CanvasElement.Scene));
        vm.AddEffect("hdr");
        Assert.Equal((50.0, "4.2.0"), (vm.SceneHdrStrength, Needs(vm)));
        vm.SceneHdrStrength = 0;              // 调到 0 还在，移除才没有
        Assert.Equal(EffectState.Own, vm.EffectOf("hdr"));
        Loads(vm);
        vm.RemoveEffect("hdr");
        Assert.DoesNotContain("hdr", vm.SceneDraft.Text);

        vm.Select(new(CanvasElement.Panel));
        vm.AddEffect("glass");
        vm.GlassBend = 0;
        Assert.DoesNotContain(vm.ElementFields, f => f.Label == "色散强度" && f.Available?.Invoke() != false);
        vm.GlassBend = 50;
        Row(vm, "色散强度").Set(40.0);
        Assert.Equal((40.0, "4.2.0"), (vm.GlassDispersion, Needs(vm)));
        Loads(vm);
    }

    private static string? NativeCheck(byte[] bytes) => ThemeEngine.CheckModel(bytes);

    private static string FindModel(string name)
    {
        for (DirectoryInfo? d = new(AppContext.BaseDirectory); d != null; d = d.Parent)
        {
            string path = Path.Combine(d.FullName, "core", "render", "themes", name);
            if (File.Exists(path)) return path;
        }
        throw new FileNotFoundException(name);
    }

    /// <summary>自带的晶体换成透光的材质，当作建模软件导出的玻璃模型。</summary>
    private static byte[] Glassy(byte[] raw)
    {
        int json = BitConverter.ToInt32(raw, 12);
        string text = Encoding.UTF8.GetString(raw, 20, json).Replace("{\"name\":\"gold\",",
            "{\"name\":\"gold\",\"extensions\":{\"KHR_materials_transmission\":{\"transmissionFactor\":0.9},\"KHR_materials_ior\":{\"ior\":1.7}},");
        while (Encoding.UTF8.GetByteCount(text) % 4 != 0) text += " ";
        byte[] body = Encoding.UTF8.GetBytes(text), rest = raw[(20 + json)..];
        return raw[..8].Concat(BitConverter.GetBytes(20 + body.Length + rest.Length)).Concat(BitConverter.GetBytes(body.Length)).Concat(raw[16..20]).Concat(body).Concat(rest).ToArray();
    }
}
