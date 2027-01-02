using System.Text;
using System.Text.Encodings.Web;
using System.Text.Json;
using System.Text.Json.Nodes;
using SuzuSettings.Models;

namespace SuzuSettings.Services.ThemeKit;

/// <summary>工作间里的一份主题，一个独立的文件夹：suzu_appearance.json 和 scenes\ 下的场景与模型。</summary>
public sealed record ThemeDraft(string Name, string Folder, AppearanceSettings Settings, SceneDocument Scene);

/// <summary>
/// 给 AI 和脚本用的主题工作间，在用户目录的 theme-drafts 里，不动用户正在用的外观。命令见 <see cref="ThemeCommand"/>，
/// 与 Mac 的 ThemeWorkshop.swift 对应。
/// </summary>
public sealed partial class ThemeWorkshop(string userDir)
{
    private const string SettingsFile = "suzu_appearance.json", RecordFile = "saved.json";

    public static readonly JsonSerializerOptions Plain = new() { Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping };
    public static readonly JsonSerializerOptions Pretty = new() { Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping, WriteIndented = true };

    public static string DefaultUserDir =>
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Suzu", "rime");

    public string UserDir { get; } = userDir;
    private string Cards => Path.Combine(UserDir, "gallery", "themes");

    // ---------------------------------------------------------------- 打开与新建

    private string FolderOf(string name)
    {
        if (name.Length is 0 or > 40 || name[0] == '.' || name[^1] == '.' || name.Trim() != name || name.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0 ||
            Path.GetFileName(Path.GetFullPath(Path.Combine(UserDir, name))) != name)
            throw new ThemeFailure("主题名要在 40 个字以内，不能有 / \\ : * ? \" < > |，也不能以点开头或结尾");
        return Path.Combine(UserDir, "theme-drafts", name);
    }

    public ThemeDraft Open(string name)
    {
        string dir = FolderOf(name), file = Path.Combine(dir, SettingsFile);
        if (!File.Exists(file)) throw new ThemeFailure($"没有叫“{name}”的主题，先用 new 新建");
        using JsonDocument json = JsonDocument.Parse(File.ReadAllText(file));
        AppearanceSettings settings = AppearanceFormat.Parse(json.RootElement);
        string id = settings.Extras.Text("scene_theme"), scene = Path.Combine(dir, "scenes", id + ".json");
        if (id.Length == 0 || !File.Exists(scene) || SceneDocument.Parse(id, File.ReadAllText(scene)) is not { } doc)
            throw new ThemeFailure($"“{name}”的场景文件读不出来");
        return new(name, dir, settings, doc);
    }

    public IReadOnlyList<string> DraftNames()
    {
        var root = new DirectoryInfo(Path.Combine(UserDir, "theme-drafts"));
        if (!root.Exists) return Array.Empty<string>();
        return root.EnumerateDirectories()
            .Where(d => !d.Name.StartsWith('.') && !d.Attributes.HasFlag(FileAttributes.ReparsePoint) &&
                        File.Exists(Path.Combine(d.FullName, SettingsFile)))
            .Select(d => d.Name).OrderBy(n => n, StringComparer.Ordinal).ToList();
    }

    public ThemeDraft Create(string name, string? from, string? fromDraft = null)
    {
        if (from != null && fromDraft != null) throw new ThemeFailure("from 和 fromDraft 只能指定一项");
        string dir = FolderOf(name);
        if (Directory.Exists(dir)) throw new ThemeFailure($"已经有叫“{name}”的主题了，换个名字");
        Dictionary<string, object> look = AppearanceFormat.ToFlat(AppearanceFormat.FromFlat(new Dictionary<string, object?>()));
        SceneDocument scene;
        IReadOnlyDictionary<string, byte[]> models = new Dictionary<string, byte[]>();
        if (fromDraft != null)
        {
            ThemeDraft original = Open(fromDraft);
            var package = ScenePackage.Collect(original.Folder, original.Scene.Id, original.Scene.Text)
                ?? throw new ThemeFailure($"无法复制草稿“{fromDraft}”的场景");
            (scene, models) = (original.Scene, package.Models);
            look = AppearanceFormat.ToFlat(original.Settings);
        }
        else if (from != null)
        {
            string card = (Library().FirstOrDefault(c => c.Meta.Name == from || c.Meta.Id == from) ??
                throw new ThemeFailure($"“我的主题”里没有“{from}”")).Folder;
            AppearanceArchive.Contents contents = AppearanceArchive.ReadFolder(card);
            if (contents.Scene is not { } packed || SceneDocument.Parse(packed.Id, packed.Text) is not { } have)
                throw new ThemeFailure($"“{from}”不是实时渲染的主题，不能照着改");
            (scene, models) = (have, packed.Models);
            look = AppearanceFormat.ToFlat(contents.Settings);
            // 背景图、挂件和边框图片不在这里改，去掉
            foreach (AppearanceKey k in AppearanceSchema.Keys.Where(k => k.Kind == AppearanceKind.File)) look[k.Key] = "";
            look["decorations_enabled"] = false;
        }
        else
        {
            // 空白场景跟随用户的配色。这里要做的是有自己颜色的主题，先放上一套能看清的
            var root = (JsonObject)JsonNode.Parse(SceneDocument.Blank(Settings(look), name).Text)!;
            root.Remove("colors");
            root["text"] = new JsonObject
            {
                ["text"] = "#3A3A3C", ["selected"] = "#1D4ED8", ["preedit"] = "#6B7280", ["label"] = "#8E8E93", ["comment"] = "#8E8E93", ["marker"] = "#8E8E93",
            };
            scene = SceneDocument.Parse(SceneDocument.BlankId, root.ToJsonString(Pretty)) ?? throw new ThemeFailure("建不出空白场景");
            look["scene_custom_colors"] = false;
        }
        scene = scene.SaveAs(name);
        look["scene_theme"] = scene.Id;
        var draft = new ThemeDraft(name, dir, Settings(look), scene);
        try
        {
            Directory.CreateDirectory(Path.Combine(dir, "scenes"));
            foreach (var (file, bytes) in models) File.WriteAllBytes(Path.Combine(dir, "scenes", file), bytes);
            Write(draft);
        }
        catch
        {
            if (Directory.Exists(dir)) Directory.Delete(dir, recursive: true);
            throw;
        }
        return draft;
    }

    private static AppearanceSettings Settings(Dictionary<string, object> flat) => AppearanceFormat.FromFlat(flat.ToDictionary(kv => kv.Key, kv => (object?)kv.Value));

    /// <summary>引擎检查过才写。</summary>
    private static void Write(ThemeDraft d)
    {
        if (Encoding.UTF8.GetByteCount(d.Scene.Text) > ScenePackage.MaxSceneBytes) throw new ThemeFailure($"场景超过 {ScenePackage.MaxSceneBytes / 1024} KB");
        if (ThemeEngine.Check(d.Scene.Text, d.Folder) is { } error) throw new ThemeFailure($"场景有误：{error}");
        Replace(Path.Combine(d.Folder, "scenes", d.Scene.Id + ".json"), d.Scene.Text);
        Replace(Path.Combine(d.Folder, SettingsFile), AppearanceFormat.Serialize(d.Settings));
    }

    private static void Replace(string file, string text)
    {
        File.WriteAllText(file + ".tmp", text);
        File.Move(file + ".tmp", file, overwrite: true);
    }

    // ---------------------------------------------------------------- 我的主题

    public sealed record Card(GalleryThemeMeta Meta, string Folder)
    {
        /// <summary>已上架、实时渲染的主题。</summary>
        public bool Listed => Meta.Source == GalleryThemeSource.Gallery && Directory.Exists(Path.Combine(Folder, "scenes"));
    }

    /// <summary>“我的主题”里的卡片。只读，不经 ThemeLibrary：它打开时会整理排序和当前使用的记录。</summary>
    public IReadOnlyList<Card> Library() => !Directory.Exists(Cards) ? Array.Empty<Card>()
        : Directory.GetDirectories(Cards).Where(d => !Path.GetFileName(d).StartsWith('.'))
            .Select(d => (Meta: GalleryThemeMeta.Read(d), Folder: d)).Where(c => c.Meta != null).Select(c => new Card(c.Meta!, c.Folder))
            .OrderBy(c => c.Meta.Name, StringComparer.CurrentCulture).ToList();

    // ---------------------------------------------------------------- 修改

    /// <summary>依次做绘境里的操作，有一步做不了就都不改。</summary>
    public ThemeDraft Edit(ThemeDraft draft, IReadOnlyList<JsonNode?> ops)
    {
        string text = draft.Scene.Text;
        for (int i = 0; i < ops.Count; ++i)
        {
            JsonObject? reply = AppearanceCore.TryCall("scene.edit", new() { ["scene"] = text, ["ops"] = new JsonArray(ops[i]?.DeepClone()) }, out string error);
            text = reply?["scene"]?.GetValue<string>() ??
                   throw new ThemeFailure($"第 {i + 1} 步做不了，这一批都没有改：{error}。这一步是 {ops[i]?.ToJsonString(Plain) ?? "null"}");
        }
        return Replace(draft, text);
    }

    /// <summary>整份换掉。</summary>
    public ThemeDraft Replace(ThemeDraft draft, string text)
    {
        if (SceneDocument.Parse(draft.Scene.Id, text) is not { } scene) throw new ThemeFailure("不是有效的场景 JSON，或者有重复的键");
        Dictionary<string, object> look = AppearanceFormat.ToFlat(draft.Settings);
        // 改过文字颜色后，整套颜色记在参数里。场景里新写的颜色要跟着换过去，不然写了不起作用
        if (look["scene_custom_colors"] is true)
        {
            SceneColors was = SceneThemes.Read(draft.Scene.Text, scene.Id).Colors, now = SceneThemes.Read(scene.Text, scene.Id).Colors;
            foreach (var (key, pick) in SceneColorKeys)
            {
                if (pick(now) is { } hex && hex != pick(was)) look[key] = hex;
            }
        }
        ThemeDraft next = draft with { Scene = scene, Settings = Settings(look) };
        Write(next);
        return next;
    }

    /// <summary>
    /// 把本机的图片、动图和 .glb 放进主题，和绘境里的导入是同一套检查与换算。part 是已有贴图的序号，省略时新建；
    /// state 是给这个贴图的哪个状态换画面；slot 是把 .glb 里的贴图铺到哪块底板。返回一句说明。
    /// </summary>
    public string Import(ThemeDraft draft, string path, string? name, int? part, string? state, string? slot = null)
    {
        if (!Path.IsPathFullyQualified(path) || !File.Exists(path)) throw new ThemeFailure($"没有这个文件，file 要写完整路径：{path}");
        string title = (name ?? Path.GetFileNameWithoutExtension(path)).Trim();
        if (title.Length > 40) title = title[..40];
        SceneDocument scene = SceneDocument.Parse(draft.Scene.Id, draft.Scene.Text)!;
        bool isModel = Path.GetExtension(path).Equals(".glb", StringComparison.OrdinalIgnoreCase);
        if (slot != null && !isModel) throw new ThemeFailure("底板的贴图也放在 .glb 里：做一个平面，材质带上贴图，导出后再导入");
        if (isModel)
        {
            if (part != null || state != null) throw new ThemeFailure("模型只能新建，part 和 state 用于贴图");
            if (new FileInfo(path).Length > SceneModels.MaxBytes) throw new ThemeFailure($"模型超过 {SceneModels.MaxBytes >> 20} MB");
            byte[] bytes = File.ReadAllBytes(path);
            if (ThemeEngine.CheckModel(bytes) is { } why) throw new ThemeFailure(SceneModels.Explain(why));
            string file = SceneModels.Save(Path.Combine(draft.Folder, "scenes"), bytes);
            SceneModels.Glass look = SceneModels.ReadGlass(bytes);
            if (slot != null)
            {
                if (!look.Textured) throw new ThemeFailure(SceneModels.Explain("has no textures"));
                if (!scene.HasSlot(slot)) throw new ThemeFailure($"没有这块底板：{slot}。先用 slot.enable 打开");
                scene.SetMap(slot, file);
                Replace(draft, scene.Text);
                return $"已给 {slot} 铺上贴图，文件名 {file}。铺多大、多深用 material.map 的 size 和 relief 调";
            }
            ScenePartId model = scene.AddModel(file, title, look);
            if (model.Kind != ScenePartKind.Model) throw new ThemeFailure("模型放不进场景，数量可能已到上限");
            Replace(draft, scene.Text);
            return $"已导入模型“{title}”，编号 [2, {model.Index}]，文件名 {file}{(look.Transmits ? "，已按文件里的透光材质启用 refract" : "")}{(look.Textured ? "，已启用贴图" : "")}";
        }
        try
        {
            SpriteArt art = SpriteArt.Read(path);
            bool Has(int index) => scene.Parts.Contains(new(ScenePartKind.Sprite, index));
            if (state != null)
            {
                if (part is not { } at || !Has(at)) throw new ThemeFailure("state 要和 part 一起给，part 是贴图的序号");
                var to = new ScenePartId(ScenePartKind.Sprite, at);
                int i = (scene.Prop(to, "states") as JsonArray)?.ToList().FindIndex(s => SceneDocument.TextOf(s?["name"]) == state) ?? -1;
                if (i < 0) throw new ThemeFailure($"这个贴图没有叫“{state}”的状态，先用 part.put 写好 states");
                if (!art.Give(scene, to, i)) throw new ThemeFailure("这个贴图没有配色，接不上");
                Replace(draft, scene.Text);
                return $"已把 {art.Frames.Count} 帧给了状态“{state}”";
            }
            if (part is { } own && !Has(own)) throw new ThemeFailure("没有这个序号的贴图");
            ScenePartId p = part is { } index ? new(ScenePartKind.Sprite, index) : scene.Add(ScenePartKind.Sprite);
            if (p.Kind != ScenePartKind.Sprite) throw new ThemeFailure("贴图放不进场景，数量可能已到上限");
            if (part != null && scene.Prop(p, "states") != null) throw new ThemeFailure("这个贴图有状态机，换画面要给出 state");
            art.Replace(scene, p);
            if ((part == null || name != null) && title.Length > 0) scene.SetString(p, "name", title);
            Replace(draft, scene.Text);
            return $"已导入贴图“{scene.NameOf(p)}”，编号 [5, {p.Index}]，{art.Frames.Count} 帧";
        }
        catch (SpriteFailure ex)
        {
            throw new ThemeFailure(ex.Message);
        }
    }

    /// <summary>外观里的颜色键，对应场景的哪一个颜色。箭头没单独设时跟随序号，不用列。</summary>
    private static readonly (string Key, Func<SceneColors, string?> Pick)[] SceneColorKeys =
    {
        ("color_panel_bg", c => c.Panel), ("color_highlight_bg", c => c.Highlight), ("color_text", c => c.Text),
        ("color_highlight_text", c => c.HighlightText), ("color_label", c => c.Label), ("color_comment", c => c.Comment),
    };

    /// <summary>单独改一种文字的颜色之前，先把场景的整套颜色接过来，没改的看上去不变。</summary>
    private static void AdoptColors(Dictionary<string, object> look, SceneDocument scene)
    {
        SceneColors own = SceneThemes.Read(scene.Text, scene.Id).Colors;
        foreach (var (key, pick) in SceneColorKeys) look[key] = pick(own) ?? look[key];
        foreach (string k in new[] { "color_pager", "color_highlight_label", "color_highlight_comment", "color_highlight_marker", "label_color_from", "comment_color_from" })
        {
            look[k] = AppearanceExtras.DefaultOf(k);
        }
        look["scene_custom_colors"] = true;
        look["theme"] = "custom";
    }

    /// <summary>不在场景里的一个参数。Name 是对外的名字，与 Mac 相同；Key 是外观文件里的键。</summary>
    public sealed record Parameter(string Name, string Key, string Kind, double Min, double Max, IReadOnlyList<string> Options, JsonNode Default);

    /// <summary>字号、间距、文字发光等有场景时还起作用的那些。</summary>
    public static readonly IReadOnlyList<Parameter> Parameters = LoadParameters();

    private static List<Parameter> LoadParameters()
    {
        string[] skipped = { "border", "gradient", "background", "sheen", "shadow_", "highlight_shadow", "scene_", "highlight_color", "panel_" };
        string[] kept = { "scene_light", "scene_shadow", "scene_speed", "panel_padding", "panel_m" };
        var list = new List<Parameter>();
        foreach (JsonNode? k in AppearanceCore.Call("schema", new())["keys"]!.AsArray())
        {
            string Text(string field) => k![field]?.GetValue<string>() ?? "";
            string key = Text("key"), name = Text("mac"), kind = Text("kind");
            if (name.Length == 0 || Text("group") != "basic" || kind is "file" or "scene") continue;
            if (NodeTable.Find(key) == null && !kept.Any(p => key.StartsWith(p, StringComparison.Ordinal)) && skipped.Any(key.Contains)) continue;
            // 场景有自己的配色，其余颜色写在场景里
            if (kind.EndsWith("color", StringComparison.Ordinal) && NodeTable.Find(key) == null) continue;
            list.Add(new(name, key, kind, k!["min"]?.GetValue<double>() ?? 0, k["max"]?.GetValue<double>() ?? 0,
                (k["options"] as JsonArray)?.Select(o => o!.GetValue<string>()).ToList() ?? new(), k["default"]!.DeepClone()));
        }
        return list;
    }

    public (ThemeDraft Draft, IReadOnlyList<string> Notes) Set(ThemeDraft draft, JsonObject values)
    {
        Dictionary<string, object> look = AppearanceFormat.ToFlat(draft.Settings);
        var notes = new List<string>();
        List<(Parameter P, JsonNode? Value)> all = values.Select(v => (Parameters.FirstOrDefault(p => p.Name == v.Key) ??
            throw new ThemeFailure($"没有叫“{v.Key}”的参数，用 guide settings 查看"), v.Value)).ToList();
        if (look["scene_custom_colors"] is not true && all.Any(v => NodeTable.Find(v.P.Key)?.Id == "color")) AdoptColors(look, draft.Scene);
        foreach (var (p, value) in all)
        {
            if (value is null)
            {
                look[p.Key] = AppearanceCore.FromNode(p.Default);
                continue;
            }
            JsonNode ok = AppearanceCore.Call("coerce", new() { ["key"] = p.Key, ["value"] = value.DeepClone() })["value"]!;
            bool same = Kind(ok) == Kind(value) && Equals(AppearanceCore.FromNode(ok), AppearanceCore.FromNode(value));
            if (!same && (Kind(ok) != Kind(value) || ok.GetValueKind() is not (JsonValueKind.Number or JsonValueKind.String) || IsDefault(p, ok)))
                throw new ThemeFailure($"“{p.Name}”的取值不对：{value.ToJsonString(Plain)}。{Range(p)}");
            if (!same) notes.Add($"{p.Name} 已收进范围：{ok.ToJsonString(Plain)}");
            look[p.Key] = AppearanceCore.FromNode(ok);
        }
        ThemeDraft next = draft with { Settings = Settings(look) };
        Write(next);
        return (next, notes);

        // 开关的两种取值算同一种类型
        static int Kind(JsonNode v) => v.GetValueKind() switch { JsonValueKind.True or JsonValueKind.False => 1, JsonValueKind.Number => 2, JsonValueKind.String => 3, _ => 0 };
        // 看不懂的文字会换成默认值，不能当作改好了；数字超出范围时才是收进去的
        static bool IsDefault(Parameter p, JsonNode v) => v.GetValueKind() == JsonValueKind.String && v.ToJsonString() == p.Default.ToJsonString();
    }

    public static string Range(Parameter p) => p.Kind switch
    {
        _ when p.Options.Count > 0 => string.Join("、", p.Options),
        "bool" => "true 或 false",
        "color" or "optional_color" => "#RRGGBB 或 #RRGGBBAA",
        "text" => "文字",
        "ramp" => "2 到 4 个色标，由小到大，如 #FF0000@0,#0000FF@1",
        _ => $"{AppearanceSchema.FormatNumber(p.Min)} 到 {AppearanceSchema.FormatNumber(p.Max)}",
    };

    // ---------------------------------------------------------------- 存进“我的主题”

    /// <summary>
    /// 新增一张卡片，不替用户换上。同一个主题再存一次时更新上次那张，免得越存越多。
    /// 用户改过、改了名或正在用的卡片不动，另存一张。
    /// </summary>
    public (string Id, bool Updated) Save(ThemeDraft draft, string name, string author)
    {
        SceneDocument scene = SceneDocument.Parse(draft.Scene.Id, draft.Scene.Text)!;
        scene.Name = name;
        string record = Path.Combine(draft.Folder, RecordFile);
        Card? last = LastSaved(record, name);
        AppearanceSettings s = draft.Settings;
        SceneColors own = SceneThemes.Read(scene.Text, scene.Id).Colors;
        // 包里另记一份实际显示的颜色，不认识场景的版本按它显示
        AppearanceColors shown = s.Extras.Flag("scene_custom_colors") ? s.Colors
            : new(own.Panel ?? s.Colors.PanelBackground, own.Highlight ?? s.Colors.HighlightBackground, own.Text ?? s.Colors.Text,
                own.HighlightText ?? s.Colors.HighlightText, own.Label ?? s.Colors.Label, own.Comment ?? s.Colors.Comment);
        Dictionary<string, byte[]> package = AppearanceArchive.BuildPackage(s, shown, Path.Combine(draft.Folder, "skins"), author,
            ScenePackage.Collect(draft.Folder, scene.Id, scene.Text));
        var now = DateTimeOffset.UtcNow;
        var meta = new GalleryThemeMeta
        {
            Id = last?.Meta.Id ?? Guid.NewGuid().ToString("D"), Name = name, Author = ThemeVerification.SanitizedAuthor(author), Source = GalleryThemeSource.Custom,
            CreatedAt = last?.Meta.CreatedAt ?? now, UpdatedAt = now, Favorite = last?.Meta.Favorite ?? false,
            PackageDigest = ThemeVerification.PackageDigest(package),
        };
        ThemeLibrary.Install(Cards, package, meta, last?.Folder);
        Replace(record, new JsonObject { ["id"] = meta.Id, ["digest"] = meta.PackageDigest }.ToJsonString());
        return (meta.Id, last != null);
    }

    /// <summary>上次存的那张卡片，还和存的时候一样、也没在用时才返回。</summary>
    private Card? LastSaved(string record, string name)
    {
        try
        {
            if (!File.Exists(record) || JsonNode.Parse(File.ReadAllText(record)) is not JsonObject last) return null;
            string id = last["id"]?.GetValue<string>() ?? "", active = Path.Combine(UserDir, "gallery", "active.txt");
            if (File.Exists(active) && File.ReadAllText(active).Trim() == id) return null;
            return Library().FirstOrDefault(c => c.Meta.Id == id && c.Meta.Name == name && c.Meta.PackageDigest == last["digest"]?.GetValue<string>());
        }
        catch (JsonException)
        {
            return null;
        }
    }
}
