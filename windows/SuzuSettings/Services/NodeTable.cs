using System.Text.Json.Nodes;

namespace SuzuSettings.Services;

/// <summary>候选框里一种文字在一种状态下的一个属性。</summary>
/// <param name="Id">在模块里的名字，如 glow_size。</param>
/// <param name="Key">外观文件里的键。</param>
/// <param name="Follow">没设时跟随哪个键，没有的为空。</param>
public sealed record NodeParam(string Id, string Key, string Kind, double Minimum, double Maximum, string Follow, double Step, string Unit)
{
    public bool IsColor => Kind.EndsWith("color", StringComparison.Ordinal);
}

/// <summary>一组属性。Extra 为 true 的是效果，由用户加上或移除，其余始终显示。</summary>
public sealed record NodeModule(string Id, bool Extra, IReadOnlyList<string> Params);

/// <summary>文字的属性表，取自共享核心（core/render/src/appearance/nodes.cpp）。范围、步长、单位和跟随关系都在那里登记，这里不另写。</summary>
public static class NodeTable
{
    public const string Normal = "normal";

    public static readonly IReadOnlyList<NodeModule> Modules;

    /// <summary>节点、状态、属性名。</summary>
    private static readonly Dictionary<(string Node, string State), Dictionary<string, NodeParam>> Text = new();
    private static readonly Dictionary<string, NodeParam> ByKey = new();

    static NodeTable()
    {
        JsonObject source = AppearanceCore.Call("nodes", new());
        List<JsonObject> modules = Objects(source["modules"]).ToList();
        Modules = modules.Select(m => new NodeModule(Str(m["id"]), Str(m["tier"]) == "extra", Objects(m["params"]).Select(p => Str(p["id"])).ToList())).ToList();
        Dictionary<string, JsonObject> looks = modules.SelectMany(m => Objects(m["params"])).ToDictionary(p => Str(p["id"]));
        foreach (JsonObject n in Objects(source["nodes"]).Where(n => Str(n["type"]) == "text"))
        {
            foreach (string state in n["states"]!.AsArray().Select(Str))
            {
                var all = Text[(Str(n["id"]), state)] = new();
                foreach (var (id, v) in n[state]!.AsObject())
                {
                    double least = Num(v!["least"]), high = Num(v["max"]);
                    // -1 和 0 这类“没设”的记号不算在能拖的范围里
                    double low = least > 0 ? least : v["default"] is JsonValue d && d.TryGetValue(out double unset) && unset == -1 ? 0 : Num(v["min"]);
                    all[id] = new(id, Str(v["key"]), Str(v["kind"]), low, high, Str(v["follow"]), Num(looks[id]["step"]), Str(looks[id]["unit"]));
                    ByKey[all[id].Key] = all[id];
                }
            }
        }
    }

    /// <summary>这个状态没有单独一份时为 null。</summary>
    public static NodeParam? Find(string node, string state, string id) => Text.GetValueOrDefault((node, state))?.GetValueOrDefault(id);

    public static NodeParam? Find(string key) => ByKey.GetValueOrDefault(key);

    private static IEnumerable<JsonObject> Objects(JsonNode? list) => list!.AsArray().Select(i => i!.AsObject());
    private static string Str(JsonNode? v) => v?.GetValue<string>() ?? "";
    private static double Num(JsonNode? v) => v?.GetValue<double>() ?? 0;
}
