using System.Diagnostics;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace SuzuSettings.Services;

/// <summary>场景里的部件种类，数值与 suzu::render::ScenePartKind 相同。</summary>
public enum ScenePartKind
{
    None,
    Light,
    Model,
    Ring,
    Halo,
    Sprite,
    Particles,
}

public static class ScenePartKinds
{
    /// <summary>停在某个状态时传给引擎的种类，见 suzu_win_control_preview_hold_state。粒子没有状态。</summary>
    public static int HoldKind(this ScenePartKind kind) => kind switch
    {
        ScenePartKind.Model => 0, ScenePartKind.Sprite => 1, ScenePartKind.Halo => 2, ScenePartKind.Ring => 3, ScenePartKind.Light => 4, _ => -1,
    };

    /// <summary>能演动作、能有状态。</summary>
    public static bool Reacts(this ScenePartKind kind) => kind is not (ScenePartKind.None or ScenePartKind.Particles);

    /// <summary>能不能每个候选各挂一个。</summary>
    public static bool PerCandidate(this ScenePartKind kind) => kind.Reacts() && kind != ScenePartKind.Light;

    /// <summary>有没有自己的形状，能压扁、转动。</summary>
    public static bool Shaped(this ScenePartKind kind) => kind is ScenePartKind.Model or ScenePartKind.Ring or ScenePartKind.Sprite;
}

/// <summary>场景里的一个部件：种类和它在主题文件对应列表里的序号。</summary>
public readonly record struct ScenePartId(ScenePartKind Kind, int Index);

/// <summary>把部件往前或往后挪：置于顶层、上移一层、下移一层、置于底层。</summary>
public enum LayerMove { Front, Forward, Backward, Back }

/// <summary>场景文件是谁的：内置或别人的（只读）、自己保存的、对只读场景的修改。</summary>
public enum SceneOwner { Original, Own, Draft }

/// <summary>
/// 一份正在编辑的场景主题（格式见 core/render/themes/README.md）。怎么改由共享外观配置决定（<see cref="AppearanceCore"/>），
/// 这里只传操作、读结果。内置和别人的场景不改，先用 <see cref="Draft"/> 起一份草稿。
/// </summary>
public sealed partial class SceneDocument
{
    private static readonly (ScenePartKind Kind, string Key, string Name)[] Lists =
    {
        (ScenePartKind.Light, "lights", "灯光"),
        (ScenePartKind.Model, "models", "模型"),
        (ScenePartKind.Ring, "rings", "光环"),
        (ScenePartKind.Halo, "halos", "光晕"),
        (ScenePartKind.Sprite, "sprites", "贴图"),
        (ScenePartKind.Particles, "particles", "粒子"),
    };

    private readonly JsonObject _identity;
    private JsonObject _root = new();
    private JsonObject _view = new();
    internal JsonObject LayerView() => new()
    {
        ["layers"] = _view["layers"]!.DeepClone(),
        ["parts"] = _view["parts"]!.DeepClone(),
    };

    private SceneDocument(string id, string text, JsonObject view)
    {
        Id = id;
        _identity = Identity(id);
        Read(text, view);
    }

    private void Read(string text, JsonObject view)
    {
        Text = text;
        _view = view;
        _root = (JsonObject)JsonNode.Parse(text)!;
        Parts = view["parts"]!.AsArray().Select(PartOf).ToList();
        Layers = view["layers"]!.AsArray().Select(IdOf).ToList();
    }

    private static ScenePartId PartOf(JsonNode? p) => new((ScenePartKind)(int)p!["kind"]!.GetValue<double>(), (int)p["index"]!.GetValue<double>());

    private static ScenePartId IdOf(JsonNode? a) => new((ScenePartKind)(int)a![0]!.GetValue<double>(), (int)a[1]!.GetValue<double>());

    private static readonly System.Collections.Concurrent.ConcurrentDictionary<string, JsonObject> Identities = new();
    private static JsonObject Identity(string id) => Identities.GetOrAdd(id, i => AppearanceCore.Call("scene.identity", new() { ["id"] = i }));

    private static SceneOwner OwnerIn(JsonObject identity) =>
        identity["kind"]!.GetValue<string>() switch { "own" => SceneOwner.Own, "draft" => SceneOwner.Draft, _ => SceneOwner.Original };

    /// <summary>只看编号：是谁的，由哪个场景改来。</summary>
    public static (SceneOwner Owner, string BaseId) Identify(string id) => (OwnerIn(Identity(id)), Identity(id)["base"]!.GetValue<string>());

    /// <summary>对一个只读场景的修改存在哪个编号下。</summary>
    public static string DraftIdOf(string originalId) => Identity(originalId)["draft"]!.GetValue<string>();

    /// <summary>不含扩展名的文件名。</summary>
    public string Id { get; }

    public SceneOwner Owner => OwnerIn(_identity);

    /// <summary>由哪个场景改来；不是改来的就是它自己。</summary>
    public string BaseId => _identity["base"]!.GetValue<string>();

    /// <summary>全部部件，含隐藏的。</summary>
    public IReadOnlyList<ScenePartId> Parts { get; private set; } = Array.Empty<ScenePartId>();

    /// <summary>从前到后，不含灯光；种类为 None 的一项是候选框。</summary>
    public IReadOnlyList<ScenePartId> Layers { get; private set; } = Array.Empty<ScenePartId>();

    public string Name
    {
        get => _view["name"]!.GetValue<string>() is { Length: > 0 } name ? name : Id;
        set => Apply("name", ("name", value));
    }

    public string Text { get; private set; } = "";

    /// <summary>内容不是有效的主题结构时返回 null。数值是否越界由引擎检查。</summary>
    public static SceneDocument? Parse(string id, string text)
    {
        text = text.TrimStart('\uFEFF');
        return AppearanceCore.TryCall("scene.view", new() { ["scene"] = text }, out _) is { } reply ? new(id, text, (JsonObject)reply["view"]!) : null;
    }

    /// <summary>对这个场景的修改，每个场景最多一份。名称不变，界面上写“已修改”。</summary>
    public SceneDocument Draft() => new(_identity["draft"]!.GetValue<string>(), Text, _view);

    /// <summary>另存成自己的一份。</summary>
    public SceneDocument SaveAs(string name) =>
        new($"{_identity["own_prefix"]!.GetValue<string>()}{Guid.NewGuid().ToString("N")[..6]}", Text, _view) { Name = name };

    /// <summary>用到了旧版不认识的内容时，能完整显示它的最低版本；没有时为空。</summary>
    public string MinAppVersion => _view["needs"]!.GetValue<string>();

    /// <summary>用到了光线追踪：透光的模型，或者灯的追踪阴影。</summary>
    public bool Traced => _view["traced"]?.GetValue<bool>() == true;

    /// <summary>不与已有的重复的名称，重名时加序号。</summary>
    public static string UniqueName(string name, IReadOnlyCollection<string> taken)
    {
        string free = name;
        for (int n = 2; taken.Contains(free); n++) free = $"{name} {n}";
        return free;
    }

    /// <summary>比较两份场景是否只差名称用；排版不同也算相同。</summary>
    public string TextWithoutName()
    {
        var copy = (JsonObject)_root.DeepClone();
        copy.Remove("name");
        return copy.ToJsonString();
    }

    /// <summary>用到的 .glb 文件名，不重复：模型，以及底板铺的贴图。</summary>
    public IReadOnlyList<string> ModelFiles() => (_view["files"] as JsonArray)?.Select(f => TextOf(f) ?? "").Where(f => f.Length > 0).ToList() ?? new List<string>();

    public void RenameFile(string from, string to) => Apply("files.rename", ("from", from), ("to", to));

    /// <summary>给底板铺贴图，file 为带贴图的 .glb。</summary>
    public void SetMap(string slot, string file) => Apply("material.map", ("slot", slot), ("file", file));

    // ---------------------------------------------------------------- 修改

    /// <summary>做一步修改，返回新加的部件（没有新加时为空）。做不了的（例如给没有描边的部位改颜色）保持原样。</summary>
    private ScenePartId Apply(string op, params (string Key, JsonNode? Value)[] args)
    {
        var step = new JsonObject { ["op"] = op };
        foreach (var (key, value) in args) step[key] = value;
        return Run(new[] { step });
    }

    private ScenePartId Run(IEnumerable<JsonObject> steps)
    {
        JsonObject? reply = AppearanceCore.TryCall("scene.edit", new() { ["scene"] = Text, ["ops"] = new JsonArray(steps.ToArray<JsonNode?>()) }, out string error);
        if (reply == null)
        {
            Trace.TraceWarning($"场景没有改动：{error}");
            return default;
        }
        Read(reply["scene"]!.GetValue<string>(), (JsonObject)reply["view"]!);
        return reply["added"] is JsonArray a ? IdOf(a) : default;
    }

    private static JsonArray Id2(ScenePartId part) => Numbers((int)part.Kind, part.Index);
    private static JsonArray Numbers(params double[] values) => new(values.Select(v => (JsonNode)JsonValue.Create(v)).ToArray());

    // ---------------------------------------------------------------- 部件

    public static string KindName(ScenePartKind kind) => Lists.First(l => l.Kind == kind).Name;

    /// <summary>每种最多几个，与引擎 scene_theme.cpp 相同。</summary>
    public static int Limit(ScenePartKind kind) => kind switch { ScenePartKind.Light => 4, ScenePartKind.Sprite => 12, ScenePartKind.Particles => 6, _ => 8 };

    /// <summary>新增一个灯光、光环、光晕或贴图，给一套在任何场景里都看得出来的默认值。</summary>
    public ScenePartId Add(ScenePartKind kind) => Apply("part.add", ("kind", (int)kind));

    /// <summary>新增一个模型，悬在上边正中，慢慢自转。look 为模型文件自带的材质。</summary>
    public ScenePartId AddModel(string file, string name, SceneModels.Glass look = default) =>
        Apply("part.add_model", ("file", file), ("name", name), ("refract", look.Transmits), ("texture", look.Textured));

    /// <summary>新增一组粒子，preset 见引擎的 particle_presets.cpp。</summary>
    public ScenePartId AddParticles(string preset, string name)
    {
        ScenePartId p = Apply("part.add", ("kind", (int)ScenePartKind.Particles), ("preset", preset));
        if (p.Kind == ScenePartKind.Particles) SetString(p, "name", name);
        return p;
    }

    /// <summary>粒子换成一组现成的参数，名字、前后和种子不变。</summary>
    public void UsePreset(ScenePartId part, string preset) => Apply("part.preset", ("part", Id2(part)), ("preset", preset));

    /// <summary>复制一个，往右错开一点，免得和原来的完全重合。</summary>
    public ScenePartId Duplicate(ScenePartId part) => Apply("part.duplicate", ("part", Id2(part)), ("suffix", " 副本"));

    public void Delete(ScenePartId part) => Apply("part.delete", ("part", Id2(part)));

    /// <summary>没有灯。材质看不出质感，模型没有明暗。</summary>
    public bool Unlit => !_view["lit"]!.GetValue<bool>();

    /// <summary>在斜上方放一盏主灯；环境光太亮时调低，总的亮度差不多。已经有灯（隐藏的也算）时不动，返回空。</summary>
    public ScenePartId AddMainLight() => Apply("main_light", ("name", "主灯"));

    private JsonObject? PartView(ScenePartId part) => _view["parts"]!.AsArray().FirstOrDefault(p => PartOf(p) == part) as JsonObject;

    /// <summary>主题里起的名字；没有就按种类和序号叫，例如“灯光 2”。</summary>
    public string NameOf(ScenePartId part)
    {
        if (PartView(part)?["name"]?.GetValue<string>() is { Length: > 0 } name) return name;
        string kind = KindName(part.Kind);
        return Parts.Count(p => p.Kind == part.Kind) > 1 ? $"{kind} {part.Index + 1}" : kind;
    }

    public bool IsHidden(ScenePartId part) => Flag(part, "hidden");
    public void SetHidden(ScenePartId part, bool hidden) => SetFlag(part, "hidden", hidden);

    public string String(ScenePartId part, string key, string fallback) =>
        At(part)?[key] is JsonValue v && v.TryGetValue(out string? s) ? s : fallback;

    /// <summary>部件的全部内容，比较有没有改过用；没有这个部件时为空。</summary>
    public string PartText(ScenePartId part) => At(part)?.ToJsonString() ?? "";

    public bool Has(ScenePartId part, string key) => At(part)?[key] is not null;

    public bool Flag(ScenePartId part, string key) => At(part)?[key] is JsonValue v && v.TryGetValue(out bool b) && b;

    /// <summary>一个数，或数组里的第 index 个。</summary>
    public double Number(ScenePartId part, string key, double fallback, int index = -1) => Real(At(part)?[key], index) ?? fallback;

    /// <summary>pulse 或 motion 里的一项；index 用于 amplitude。没有这一段时返回 fallback。</summary>
    public double MoveNumber(ScenePartId part, string group, string key, double fallback, int index = -1) =>
        Real((At(part)?[group] as JsonObject)?[key], index) ?? fallback;

    private static double? Real(JsonNode? node, int index)
    {
        if (index >= 0) node = node is JsonArray a && index < a.Count ? a[index] : null;
        return node is JsonValue v && v.GetValueKind() == JsonValueKind.Number ? v.GetValue<double>() : null;
    }

    public void SetString(ScenePartId part, string key, string value) => Apply("part.set", ("part", Id2(part)), ("key", key), ("value", value));
    public void SetNumber(ScenePartId part, string key, double value) => Apply("part.set", ("part", Id2(part)), ("key", key), ("value", value));
    public void SetFlag(ScenePartId part, string key, bool on) => Apply("part.set", ("part", Id2(part)), ("key", key), ("value", on));
    public void Remove(ScenePartId part, string key) => Apply("part.set", ("part", Id2(part)), ("key", key));

    /// <summary>改数组里的一个数；原来没有这个键时，其余的取 defaults。</summary>
    public void SetNumber(ScenePartId part, string key, int index, double value, params double[] defaults) =>
        Apply("part.set_item", ("part", Id2(part)), ("key", key), ("index", index), ("value", value), ("defaults", Numbers(defaults)));

    /// <summary>
    /// 把部件的中心移到 (x, y)：相对它所跟随的矩形左上角，w、h 是矩形大小，单位都是 dp。靠近正中时吸附过去。
    /// </summary>
    public void Move(ScenePartId part, double x, double y, double w, double h) => Move(new[] { part }, x, y, w, h);

    /// <summary>几个部件一次移到同一处，只重读一遍。离正中不到 snap 时吸附过去。</summary>
    public void Move(IEnumerable<ScenePartId> parts, double x, double y, double w, double h, double snap = 3)
    {
        if (!(w > 0 && h > 0)) return;
        Run(parts.Select(p => new JsonObject { ["op"] = "part.move", ["part"] = Id2(p), ["x"] = x, ["y"] = y, ["w"] = w, ["h"] = h, ["snap"] = snap }));
    }

    /// <summary>编号和内容都一样的另一份，改它不影响这一份。</summary>
    public SceneDocument Copy() => new(Id, Text, _view);

    /// <summary>换成 other 的内容。</summary>
    public void Take(SceneDocument other) => Read(other.Text, other._view);

    /// <summary>对齐到所跟随矩形的正中：axis 0 水平，1 垂直。</summary>
    public void Center(ScenePartId part, int axis) => Apply("part.center", ("part", Id2(part)), ("axis", axis));

    /// <summary>前后位置，候选框的表面为 0，数值大的在前。灯光没有。</summary>
    public double Depth(ScenePartId part) => PartView(part)?["z"]?.GetValue<double>() ?? 0;
    public void SetDepth(ScenePartId part, double z) => Apply("part.depth", ("part", Id2(part)), ("value", z));

    /// <summary>已经完全在最前（或最后），不能再往那边挪。</summary>
    public bool AtEnd(ScenePartId part, bool front) => PartView(part)?[front ? "frontmost" : "backmost"]?.GetValue<bool>() ?? true;
    public void Arrange(ScenePartId part, LayerMove to) => Apply("part.arrange", ("part", Id2(part)), ("to", to.ToString().ToLowerInvariant()));

    /// <summary>放到 <see cref="Layers"/> 的第 row 行。</summary>
    public void Place(ScenePartId part, int row) => Apply("part.place", ("part", Id2(part)), ("row", row));

    /// <summary>打开或关掉 pulse（呼吸）、motion（摆动）；打开时给一套看得出来的默认值。</summary>
    public void SetMove(ScenePartId part, string group, bool on) => Apply("part.animate", ("part", Id2(part)), ("group", group), ("on", on));

    public void SetMoveNumber(ScenePartId part, string group, string key, double value, int index = -1) =>
        Apply("part.animate_number", ("part", Id2(part)), ("group", group), ("key", key), ("value", value), ("index", index));

    /// <summary>
    /// 和它完全重合、看起来是一体的其他部件：同一条轨道上的线、刻度和流星，或者模型和它身后的光晕。
    /// 调整大小、位置时应当一起动。
    /// </summary>
    public IReadOnlyList<ScenePartId> Linked(ScenePartId part) =>
        PartView(part)?["linked"] is JsonArray all
            ? all.Select(IdOf).ToList()
            : Array.Empty<ScenePartId>();

    /// <summary>光环只画出一部分：几段弧、流星或刻度。整圈的线更显眼，点选时排在前面。</summary>
    public bool IsSparse(ScenePartId part) => PartView(part)?["sparse"]?.GetValue<bool>() == true;

    private JsonObject? At(ScenePartId part)
    {
        string? key = Lists.FirstOrDefault(l => l.Kind == part.Kind).Key;
        return key != null && _root[key] is JsonArray a && part.Index >= 0 && part.Index < a.Count ? a[part.Index] as JsonObject : null;
    }
}
