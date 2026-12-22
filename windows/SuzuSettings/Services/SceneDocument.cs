using System.Text.Encodings.Web;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Text.RegularExpressions;

namespace SuzuSettings.Services;

/// <summary>场景里的部件种类，数值与 suzu::render::ScenePartKind 相同。</summary>
public enum ScenePartKind
{
    None,
    Light,
    Model,
    Ring,
    Halo,
}

/// <summary>场景里的一个部件：种类和它在主题文件对应列表里的序号。</summary>
public readonly record struct ScenePartId(ScenePartKind Kind, int Index);

/// <summary>
/// 一份正在编辑的场景主题（格式见 core/render/themes/README.md）。只改动到的键，其余内容和顺序照旧；
/// 内置场景和别人的场景不改，先用 <see cref="Fork"/> 另存一份自己的。
/// </summary>
public sealed partial class SceneDocument
{
    private static readonly JsonSerializerOptions Format = new()
    {
        WriteIndented = true,
        Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping,
    };

    private static readonly (ScenePartKind Kind, string Key, string Name)[] Lists =
    {
        (ScenePartKind.Light, "lights", "灯光"),
        (ScenePartKind.Model, "models", "模型"),
        (ScenePartKind.Ring, "rings", "光环"),
        (ScenePartKind.Halo, "halos", "光晕"),
    };

    private readonly JsonObject _root;
    private string? _text;

    private SceneDocument(string id, JsonObject root)
    {
        Id = id;
        _root = root;
        Parts = ListParts();
    }

    private IReadOnlyList<ScenePartId> ListParts() =>
        Lists.SelectMany(l => Enumerable.Range(0, (_root[l.Key] as JsonArray)?.Count ?? 0).Select(i => new ScenePartId(l.Kind, i))).ToList();

    /// <summary>不含扩展名的文件名。</summary>
    public string Id { get; }

    /// <summary>在设置页里改出来的，可以直接改。</summary>
    public bool IsOwn => OwnId().IsMatch(Id);

    /// <summary>由哪个场景改来；不是改来的就是它自己。</summary>
    public string BaseId => OwnId().Match(Id) is { Success: true } m ? m.Groups[1].Value : Id;

    /// <summary>全部部件，含隐藏的。</summary>
    public IReadOnlyList<ScenePartId> Parts { get; private set; }

    public string Name
    {
        get => _root["name"] is JsonValue v && v.TryGetValue(out string? s) && s.Trim().Length > 0 ? s : Id;
        set => Set(_root, "name", value);
    }

    public string Text => _text ??= _root.ToJsonString(Format);

    /// <summary>内容不是有效的主题结构时返回 null。数值是否越界由引擎检查。</summary>
    public static SceneDocument? Parse(string id, string text)
    {
        try
        {
            if (JsonNode.Parse(text) is not JsonObject root) return null;
            foreach (var (_, key, _) in Lists)
            {
                if (root[key] is { } list && (list is not JsonArray a || a.Any(e => e is not JsonObject))) return null;
            }
            return new(id, root) { _text = text };
        }
        catch (Exception ex) when (ex is JsonException or ArgumentException or InvalidOperationException)
        {
            return null;   // ArgumentException：对象里有重复的键
        }
    }

    /// <summary>另存一份自己的，名称不与已有的重复。</summary>
    public SceneDocument Fork(IReadOnlyCollection<string> takenNames) => CopyAs(Name + "（我的）", "", takenNames);

    /// <summary>从外观包装进来的一份，沿用原来的名称，重名时加序号。</summary>
    public SceneDocument Copy(IReadOnlyCollection<string> takenNames) => CopyAs(Name, " ", takenNames);

    private SceneDocument CopyAs(string first, string gap, IReadOnlyCollection<string> takenNames)
    {
        string name = first, from = BaseId.Length > 160 ? BaseId[..160] : BaseId;
        for (int n = 2; takenNames.Contains(name); n++) name = $"{first}{gap}{n}";
        return new($"my-{from}-{Guid.NewGuid().ToString("N")[..6]}", (JsonObject)_root.DeepClone()) { Name = name };
    }

    /// <summary>比较两份场景是否只差名称用；排版不同也算相同。</summary>
    public string TextWithoutName()
    {
        var copy = (JsonObject)_root.DeepClone();
        copy.Remove("name");
        return copy.ToJsonString();
    }

    /// <summary>用到的模型文件名，不重复。</summary>
    public IReadOnlyList<string> ModelFiles() => Parts.Where(p => p.Kind == ScenePartKind.Model)
        .Select(p => String(p, "file", "")).Where(f => f.Length > 0).Distinct(StringComparer.OrdinalIgnoreCase).ToList();

    // ---------------------------------------------------------------- 部件

    public static string KindName(ScenePartKind kind) => Lists.First(l => l.Kind == kind).Name;

    /// <summary>每种最多几个，与引擎 scene_theme.cpp 相同。</summary>
    public static int Limit(ScenePartKind kind) => kind == ScenePartKind.Light ? 4 : 8;

    /// <summary>新增一个灯光、光环或光晕，给一套在任何场景里都看得出来的默认值。</summary>
    public ScenePartId Add(ScenePartKind kind) => Append(kind, kind switch
    {
        ScenePartKind.Light => new JsonObject
        {
            ["position"] = Numbers(0.5, -0.4, 60), ["size"] = Numbers(60, 0), ["color"] = "#FFE2B0", ["intensity"] = 0.8,
        },
        ScenePartKind.Ring => new JsonObject
        {
            ["position"] = Numbers(0.5, 0.5), ["size"] = Numbers(1.15, 2.2), ["tilt"] = -2, ["width"] = 1.5,
            ["color"] = "#E5C687", ["opacity"] = Numbers(0.5, 0.9),
        },
        ScenePartKind.Halo => new JsonObject
        {
            ["position"] = Numbers(0.5, 0.5), ["size"] = Numbers(1.3, 2.2), ["color"] = "#9D8ED1", ["opacity"] = 0.5,
        },
        _ => throw new ArgumentOutOfRangeException(nameof(kind)),
    });

    /// <summary>新增一个模型，悬在上边正中，慢慢自转。</summary>
    public ScenePartId AddModel(string file, string name)
    {
        var o = new JsonObject
        {
            ["file"] = file, ["position"] = Numbers(0.5, 0), ["offset"] = Numbers(0, -12), ["size"] = 36,
            ["rotation"] = Numbers(12, 0, 0), ["spin"] = Numbers(0, 40, 0),
        };
        if (name.Length > 0) o["name"] = name;
        return Append(ScenePartKind.Model, o);
    }

    /// <summary>复制一个，往右错开一点，免得和原来的完全重合。</summary>
    public ScenePartId Duplicate(ScenePartId part)
    {
        if (At(part)?.DeepClone() is not JsonObject copy) return default;
        ScenePartId added = Append(part.Kind, copy);
        string name = String(part, "name", "").Trim();
        if (name.Length > 0) SetString(added, "name", name + " 副本");
        double dx = Number(added, "offset", 0, 0) + 14;
        if (part.Kind == ScenePartKind.Model || (part.Kind == ScenePartKind.Halo && Has(part, "diameter")))
            SetNumber(added, "offset", 0, Distance(dx), 0, 0);
        else if (part.Kind == ScenePartKind.Light)
            SetNumber(added, "position", 0, Ratio(Number(added, "position", 0.5, 0) + 0.06, -4, 5), 0.5, 0, 60);
        else
            SetNumber(added, "position", 0, Ratio(Number(added, "position", 0.5, 0) + 0.03, -1, 2), 0.5, 0.5);
        return added;
    }

    public void Delete(ScenePartId part)
    {
        if (At(part) is not { } o) return;
        ((JsonArray)o.Parent!).RemoveAt(part.Index);
        Changed();
    }

    private ScenePartId Append(ScenePartKind kind, JsonObject part)
    {
        string key = Lists.First(l => l.Kind == kind).Key;
        if (_root[key] is not JsonArray list) _root[key] = list = new JsonArray();
        list.Add((JsonNode)part);
        Changed();
        return new(kind, list.Count - 1);
    }

    private void Changed()
    {
        _text = null;
        Parts = ListParts();
    }

    private static JsonArray Numbers(params double[] values) => new(values.Select(v => (JsonNode)JsonValue.Create(v)).ToArray());

    /// <summary>主题里起的名字；没有就按种类和序号叫，例如“灯光 2”。</summary>
    public string NameOf(ScenePartId part)
    {
        string name = String(part, "name", "").Trim();
        if (name.Length > 0) return name;
        string kind = KindName(part.Kind);
        return Parts.Count(p => p.Kind == part.Kind) > 1 ? $"{kind} {part.Index + 1}" : kind;
    }

    public bool IsHidden(ScenePartId part) => Flag(part, "hidden");
    public void SetHidden(ScenePartId part, bool hidden) => SetFlag(part, "hidden", hidden);

    public string String(ScenePartId part, string key, string fallback) =>
        At(part)?[key] is JsonValue v && v.TryGetValue(out string? s) ? s : fallback;

    public void SetString(ScenePartId part, string key, string value)
    {
        if (At(part) is { } o) Set(o, key, value);
    }

    public bool Has(ScenePartId part, string key) => At(part)?[key] is not null;

    /// <summary>一个数，或数组里的第 index 个。</summary>
    public double Number(ScenePartId part, string key, double fallback, int index = -1)
    {
        JsonNode? node = At(part)?[key];
        if (index >= 0) node = node is JsonArray a && index < a.Count ? a[index] : null;
        return Real(node) ?? fallback;
    }

    /// <summary>文件里读来的数和代码里用整数写进去的都认。</summary>
    private static double? Real(JsonNode? node) =>
        node is not JsonValue v ? null : v.TryGetValue(out double d) ? d : v.TryGetValue(out int i) ? i : null;

    public void SetNumber(ScenePartId part, string key, double value)
    {
        if (At(part) is { } o) Set(o, key, value);
    }

    /// <summary>改数组里的一个数；原来没有这个键时，其余的取 defaults。</summary>
    public void SetNumber(ScenePartId part, string key, int index, double value, params double[] defaults)
    {
        double[] all = defaults.Select((d, i) => i == index ? value : Number(part, key, d, i)).ToArray();
        SetNumbers(part, key, all);
    }

    public void SetNumbers(ScenePartId part, string key, params double[] values)
    {
        if (At(part) is { } o) Set(o, key, Numbers(values));
    }

    public void SetFlag(ScenePartId part, string key, bool on)
    {
        if (At(part) is { } o) Set(o, key, on ? true : null);
    }

    public bool Flag(ScenePartId part, string key) => At(part)?[key] is JsonValue v && v.TryGetValue(out bool b) && b;

    public void Remove(ScenePartId part, string key)
    {
        if (At(part) is { } o) Set(o, key, null);
    }

    /// <summary>
    /// 把部件的中心移到 (x, y)：相对它所跟随的矩形左上角，w、h 是矩形大小，单位都是 dp。
    /// 模型和光晕在矩形外时贴着最近的边、按固定距离离开，候选框变长变短都不会走样；在矩形里按比例。
    /// 靠近正中时吸附过去。
    /// </summary>
    public void Move(ScenePartId part, double x, double y, double w, double h)
    {
        if (!(w > 0 && h > 0)) return;
        const double snap = 3;
        if (Math.Abs(x - w / 2) < snap) x = w / 2;
        if (Math.Abs(y - h / 2) < snap) y = h / 2;
        double u = x / w, v = y / h;
        switch (part.Kind)
        {
            case ScenePartKind.Light:
                SetNumbers(part, "position", Ratio(u, -4, 5), Ratio(v, -4, 5), Number(part, "position", 60, 2));
                break;
            case ScenePartKind.Ring:
                SetNumbers(part, "position", Ratio(u, -1, 2), Ratio(v, -1, 2));
                break;
            default:
                u = Ratio(u, 0, 1);
                v = Ratio(v, 0, 1);
                SetNumbers(part, "position", u, v);
                double dx = u is > 0 and < 1 ? 0 : Distance(x - u * w), dy = v is > 0 and < 1 ? 0 : Distance(y - v * h);
                if (dx == 0 && dy == 0) Remove(part, "offset");
                else SetNumbers(part, "offset", dx, dy);
                break;
        }
    }

    /// <summary>对齐到所跟随矩形的正中：axis 0 水平，1 垂直。</summary>
    public void Center(ScenePartId part, int axis)
    {
        if (part.Kind == ScenePartKind.Light) SetNumber(part, "position", axis, 0.5, 0.5, 0.5, 60);
        else SetNumber(part, "position", axis, 0.5, 0.5, 0.5);
        if (!Has(part, "offset")) return;
        SetNumber(part, "offset", axis, 0, 0, 0);
        if (Number(part, "offset", 0, 0) == 0 && Number(part, "offset", 0, 1) == 0) Remove(part, "offset");
    }

    // ---------------------------------------------------------------- 呼吸和摆动

    /// <summary>pulse 或 motion 里的一项；index 用于 amplitude。没有这一段时返回 fallback。</summary>
    public double MoveNumber(ScenePartId part, string group, string key, double fallback, int index = -1)
    {
        JsonNode? node = (At(part)?[group] as JsonObject)?[key];
        if (index >= 0) node = node is JsonArray a && index < a.Count ? a[index] : null;
        return Real(node) ?? fallback;
    }

    /// <summary>打开时给一套看得出来的默认值；灯光的摆幅是比例，其余是 dp。</summary>
    public void SetMove(ScenePartId part, string group, bool on)
    {
        if (At(part) is not { } o || on == o[group] is JsonObject) return;
        Set(o, group, !on ? null
            : group == "pulse" ? new JsonObject { ["amount"] = 0.35, ["period"] = 3 }
            : new JsonObject { ["amplitude"] = part.Kind == ScenePartKind.Light ? Numbers(0.15, 0.1) : Numbers(0, 4), ["period"] = 3.5 });
    }

    public void SetMoveNumber(ScenePartId part, string group, string key, double value, int index = -1)
    {
        if (At(part)?[group] is not JsonObject o) return;
        if (index < 0) Set(o, key, value);
        else Set(o, key, Numbers(Enumerable.Range(0, 2).Select(i => i == index ? value : MoveNumber(part, group, key, 0, i)).ToArray()));
    }

    /// <summary>
    /// 和它完全重合、看起来是一体的其他部件：同一条轨道上的线、刻度和流星，或者模型和它身后的光晕。
    /// 调整大小、位置时应当一起动。
    /// </summary>
    public IReadOnlyList<ScenePartId> Linked(ScenePartId part)
    {
        if (part.Kind is ScenePartKind.Light or ScenePartKind.None) return Array.Empty<ScenePartId>();
        bool ring = part.Kind == ScenePartKind.Ring;
        (string, double, double, double, double, double) Key(ScenePartId p) => ring
            ? (String(p, "anchor", "panel"), Number(p, "position", 0.5, 0), Number(p, "position", 0.5, 1),
               Number(p, "size", 1, 0), Number(p, "size", 1, 1), Number(p, "tilt", 0))
            : (String(p, "anchor", "panel"), Number(p, "position", 0.5, 0), Number(p, "position", 0.5, 1),
               Number(p, "offset", 0, 0), Number(p, "offset", 0, 1), 0);
        var key = Key(part);
        List<ScenePartId> same = Parts.Where(p => (ring ? p.Kind == ScenePartKind.Ring : p.Kind is ScenePartKind.Model or ScenePartKind.Halo) && Key(p) == key).ToList();
        // 几个光晕碰巧同心不算一体，要有模型
        if (!ring && !same.Any(p => p.Kind == ScenePartKind.Model)) return Array.Empty<ScenePartId>();
        same.Remove(part);
        return same;
    }

    /// <summary>光环只画出一部分：几段弧、流星或刻度。整圈的线更显眼，点选时排在前面。</summary>
    public bool IsSparse(ScenePartId part) =>
        part.Kind == ScenePartKind.Ring && (Number(part, "ticks", 0) > 0 || Number(part, "arc", 360) < 360 || Flag(part, "trail"));

    private static double Ratio(double value, double min, double max) => Math.Round(Math.Clamp(value, min, max), 4);
    private static double Distance(double value) => Math.Round(Math.Clamp(value, -200, 200), 1);

    private JsonObject? At(ScenePartId part)
    {
        string? key = Lists.FirstOrDefault(l => l.Kind == part.Kind).Key;
        return key != null && _root[key] is JsonArray a && part.Index >= 0 && part.Index < a.Count ? a[part.Index] as JsonObject : null;
    }

    private void Set(JsonObject target, string key, JsonNode? value)
    {
        if (value is null) target.Remove(key);
        else target[key] = value;
        _text = null;
    }

    [GeneratedRegex(@"\Amy-(.+)-[0-9a-f]{6}\z")]
    private static partial Regex OwnId();
}
