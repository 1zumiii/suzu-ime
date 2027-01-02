using System.IO.Compression;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

/// <summary>外观包带着自制场景和模型，换一台电脑也能还原。每个 Machine 是一台电脑的用户目录。</summary>
public sealed class ScenePackageTests : IDisposable
{
    private const string Night = """
        { "version": 1, "name": "夜航", "materials": { "a": { "base": "#202040" } }, "slots": { "panel": { "material": "a" } },
          "lights": [ { "position": [0.5, -1, 80] } ] }
        """;

    private readonly string _root = Directory.CreateTempSubdirectory("suzu-pack-").FullName;
    public void Dispose() => Directory.Delete(_root, recursive: true);

    private sealed class Machine
    {
        public string Dir { get; }
        public string Scenes => Path.Combine(Dir, "scenes");
        public FakeSettingsService Service { get; } = new();
        public RecordingFeedback Feedback { get; } = new();
        public AppearanceViewModel Vm { get; }

        public Machine(string root, string name)
        {
            Dir = Path.Combine(root, name);
            Directory.CreateDirectory(Scenes);
            Service.Status = (ControlStatus.Ok, FakeSettingsService.Info("writer") with { UserDir = Dir });
            Service.Appearance = new AppearanceSettings("horizontal", 16, 5, true, "light");
            Vm = new(Service, Feedback, new CountingBusy()) { SaveDelay = TimeSpan.FromMilliseconds(20) };
        }

        public string[] Files(string pattern) => Directory.GetFiles(Scenes, pattern).Select(f => Path.GetFileName(f)!).ToArray();
        public SceneDocument Current() => SceneDocument.Parse(Vm.SceneDraft.Id, Vm.SceneDraft.Text)!;
    }

    private async Task<Machine> StartAsync(string name, bool withScene = false)
    {
        var m = new Machine(_root, name);
        if (withScene) File.WriteAllText(Path.Combine(m.Scenes, "night.json"), Night);
        await m.Vm.ActivateAsync(CancellationToken.None);
        return m;
    }

    /// <summary>选中夜航，导入一个模型，得到自己的一份。</summary>
    private async Task<Machine> AuthorAsync()
    {
        Machine a = await StartAsync("author", withScene: true);
        a.Vm.SceneIndex = a.Vm.SceneChoices.ToList().IndexOf("夜航");
        string glb = Path.Combine(_root, "cat.glb");
        File.WriteAllBytes(glb, new byte[] { 7, 7, 7 });
        await a.Vm.ImportModelAsync(glb, _ => null);
        return a;
    }

    [Fact]
    public async Task Exported_look_restores_the_scene_and_model_elsewhere_without_piling_up()
    {
        Machine a = await AuthorAsync();
        string zip = Path.Combine(_root, "look.zip");
        await a.Vm.ExportThemeAsync(zip);   // 不等自动保存，也要带上最新内容
        Assert.Equal(FeedbackSeverity.Success, a.Feedback.Last.Severity);

        Machine b = await StartAsync("friend");
        await b.Vm.ImportThemeAsync(zip);
        Assert.True(b.Vm.SceneIsOwn);
        Assert.Equal("夜航", b.Vm.SceneSummary);
        Assert.Equal(a.Current().TextWithoutName(), b.Current().TextWithoutName());
        Assert.Equal(a.Files("*.glb"), b.Files("*.glb"));
        Assert.Equal(b.Vm.SceneDraft.Id, b.Service.SavedAppearance!.Extras.Text("scene_theme"));

        // 再导入一次、改了名字再导入，都还是这一份
        await b.Vm.ImportThemeAsync(zip);
        b.Vm.SceneName = "朋友的夜航";
        await b.Vm.ImportThemeAsync(zip);
        Assert.Single(b.Files("my-*.json"));
        Assert.Equal("朋友的夜航", b.Vm.SceneSummary);

        // 改过内容再导入：改过的那份保留，另存一份原样的
        b.Vm.AddPart(ScenePartKind.Ring);
        b.Vm.SceneName = "夜航";
        await b.Vm.ImportThemeAsync(zip);
        Assert.Equal(2, b.Files("my-*.json").Length);
        Assert.Equal("夜航 2", b.Vm.SceneSummary);
        Assert.DoesNotContain(b.Current().Parts, p => p.Kind == ScenePartKind.Ring);

        // 作者自己导回去，用的还是原来那份
        await a.Vm.ImportThemeAsync(zip);
        Assert.Equal("draft-night", a.Vm.SceneDraft.Id);
        Assert.Empty(a.Files("my-*.json"));
    }

    /// <summary>只铺在底板上、没有模型用到的文件，也要打进包、装得下来、清理时留着。</summary>
    [Fact]
    public async Task Surface_textures_travel_with_the_scene()
    {
        const string stone = """
            { "version": 1, "name": "石", "materials": { "a": { "base": "#ffffff", "texture": { "file": "wall.glb", "size": 80 } } }, "slots": { "panel": { "material": "a" } } }
            """;
        Machine a = await StartAsync("author");
        File.WriteAllText(Path.Combine(a.Scenes, "my-stone-000001.json"), stone);
        File.WriteAllBytes(Path.Combine(a.Scenes, "wall.glb"), new byte[] { 7, 7, 7 });
        await a.Vm.ActivateAsync(CancellationToken.None);
        a.Vm.SceneIndex = a.Vm.SceneChoices.ToList().IndexOf("石");
        Assert.Equal(new[] { "wall.glb" }, a.Current().ModelFiles());
        string zip = Path.Combine(_root, "stone.zip");
        await a.Vm.ExportThemeAsync(zip);

        Machine b = await StartAsync("friend");
        await b.Vm.ImportThemeAsync(zip);
        Assert.StartsWith("model-", Assert.Single(b.Files("*.glb")));
        Assert.Equal(b.Files("*.glb"), b.Current().ModelFiles());
        SceneModels.Prune(b.Scenes, Array.Empty<string>());
        Assert.Single(b.Files("*.glb"));
    }

    [Fact]
    public async Task Gallery_copy_survives_deleting_the_scene()
    {
        Machine a = await AuthorAsync();
        var snapshot = (await a.Vm.SnapshotForGalleryAsync("我"))!.Value;
        var library = new ThemeLibrary(a.Dir);
        GalleryThemeItem item = library.SaveCurrent(snapshot.Package, "夜航", "我");
        string id = item.Settings.Extras.Text("scene_theme");
        Assert.True(File.Exists(Path.Combine(item.Folder, "scenes", id + ".json")));

        a.Vm.SaveSceneAs("夜灯");
        await a.Vm.DeleteSceneAsync();
        Assert.Empty(a.Files("my-*.json"));
        Assert.Empty(a.Files("model-*.glb"));
        Assert.NotNull(await a.Vm.ApplyGalleryThemeAsync(item));
        Assert.True(a.Vm.SceneIsOwn);
        Assert.Single(a.Files("model-*.glb"));

        // 从画廊导出的包同样完整
        string zip = Path.Combine(_root, "gallery.zip");
        library.Export(item, zip);
        AppearanceArchive.Contents c = AppearanceArchive.Read(zip);
        Assert.Equal(id, c.Scene!.Id);
        Assert.Single(c.Scene.Models);
        Assert.Equal(item.Meta.PackageDigest, c.PackageDigest);
    }

    [Fact]
    public async Task Packaged_scenes_never_replace_existing_ones()
    {
        Machine a = await StartAsync("author", withScene: true);
        a.Vm.SceneIndex = 1;
        string zip = Path.Combine(_root, "look.zip");
        await a.Vm.ExportThemeAsync(zip);

        Machine b = await StartAsync("friend");
        string mine = Night.Replace("#202040", "#FFFFFF");
        File.WriteAllText(Path.Combine(b.Scenes, "night.json"), mine);
        await b.Vm.ImportThemeAsync(zip);
        Assert.Equal(mine, File.ReadAllText(Path.Combine(b.Scenes, "night.json")));
        Assert.StartsWith("my-night-", b.Vm.SceneDraft.Id);
        Assert.Equal("夜航 2", b.Vm.SceneSummary);
    }

    [Fact]
    public async Task Gallery_scene_theme_works_without_builtin_scenes()
    {
        Machine m = await StartAsync("fresh");
        Assert.Single(m.Vm.SceneChoices);   // 只有“无”
        await m.Vm.ImportThemeAsync(Path.Combine(AppContext.BaseDirectory, "Resources", "CelestialOrrery.zip"));
        Assert.StartsWith("my-celestial_orrery-", m.Vm.SceneDraft.Id);
        Assert.Equal("天界仪轨", m.Vm.SceneSummary);
        Assert.StartsWith("model-", Assert.Single(m.Files("*.glb")));
        Assert.Equal(m.Files("*.glb"), m.Current().ModelFiles());
    }

    [Fact]
    public async Task Bad_packages_are_refused_and_leave_nothing_behind()
    {
        Machine a = await AuthorAsync();
        string zip = Path.Combine(_root, "look.zip");
        await a.Vm.ExportThemeAsync(zip);
        string sceneId = AppearanceArchive.Read(zip).Scene!.Id, sceneEntry = $"scenes/{sceneId}.json";
        Assert.StartsWith("my-night-", sceneId);   // 草稿的编号不出本机

        async Task<Machine> Refused(string name, Action<ZipArchive> damage)
        {
            string bad = Path.Combine(_root, name + ".zip");
            File.Copy(zip, bad);
            using (ZipArchive z = ZipFile.Open(bad, ZipArchiveMode.Update)) damage(z);
            Machine m = await StartAsync(name);
            await m.Vm.ImportThemeAsync(bad);
            Assert.Equal(FeedbackSeverity.Error, m.Feedback.Last.Severity);
            Assert.Null(m.Service.SavedAppearance);
            Assert.Empty(m.Files("*.json"));
            return m;
        }
        void Rewrite(ZipArchive z, string text)
        {
            z.GetEntry(sceneEntry)!.Delete();
            using var w = new StreamWriter(z.CreateEntry(sceneEntry).Open());
            w.Write(text);
        }

        Machine missing = await Refused("missing", z => z.Entries.Single(e => e.FullName.EndsWith(".glb")).Delete());
        Assert.Contains("缺少", missing.Feedback.Last.Message);
        await Refused("broken", z => Rewrite(z, "{"));
        await Refused("escape", z => Rewrite(z, """{"name":"x","models":[{"file":"../../evil.glb","position":[0,0]}]}"""));

        // 没带场景的旧包照常导入，场景编号原样保留
        string old = Path.Combine(_root, "old.zip");
        File.Copy(zip, old);
        using (ZipArchive z = ZipFile.Open(old, ZipArchiveMode.Update))
            foreach (ZipArchiveEntry e in z.Entries.Where(e => e.FullName.StartsWith("scenes/")).ToList()) e.Delete();
        Machine plain = await StartAsync("plain");
        await plain.Vm.ImportThemeAsync(old);
        Assert.Equal(FeedbackSeverity.Success, plain.Feedback.Last.Severity);
        Assert.Equal(sceneId, plain.Service.SavedAppearance!.Extras.Text("scene_theme"));
    }

    [Fact]
    public async Task Failed_save_removes_the_scene_it_just_wrote()
    {
        Machine a = await AuthorAsync();
        string zip = Path.Combine(_root, "look.zip");
        await a.Vm.ExportThemeAsync(zip);
        Machine b = await StartAsync("friend");
        b.Service.AppearanceSaveResult = (false, "磁盘满");
        await b.Vm.ImportThemeAsync(zip);
        Assert.Empty(b.Files("*.json"));
        Assert.False(b.Vm.SceneIsOwn);
    }

    /// <summary>本机已有一样的只读场景时直接用，不再多出“夜航 2”。</summary>
    [Fact]
    public async Task Installing_a_scene_that_is_already_here_does_not_duplicate_it()
    {
        Machine m = await StartAsync("same", withScene: true);
        var package = new PackagedScene("night", Night, new Dictionary<string, byte[]>());
        Assert.Equal("night", ScenePackage.Install(m.Dir, package, out string? created));
        Assert.Null(created);
        Assert.Single(m.Files("*.json"));

        string other = Night.Replace("#202040", "#404020");
        Assert.NotEqual("night", ScenePackage.Install(m.Dir, package with { Text = other }, out created));
        Assert.NotNull(created);
    }
}
