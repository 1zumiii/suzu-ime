using System.Text.Json;
using System.Text.Json.Nodes;

namespace SuzuSettings.Services;

/// <summary>
/// 部件的通用属性：挂在哪、选中时的样子、动作、路线、伸缩，以及贴图、底板花样和像素化。
/// 都按路径读写场景文件，没写的由调用处给引擎的默认值。
/// </summary>
public sealed partial class SceneDocument
{
    private static JsonNode? Dig(JsonNode? node, string[] path)
    {
        foreach (string key in path)
        {
            node = node switch
            {
                JsonObject o => o[key],
                JsonArray a when int.TryParse(key, out int i) && i >= 0 && i < a.Count => a[i],
                _ => null,
            };
        }
        return node;
    }

    private static JsonArray Keys(string[] path) => new(path.Select(p => (JsonNode)p).ToArray());

    public JsonNode? Prop(ScenePartId part, params string[] path) => Dig(At(part), path);

    /// <summary>value 为 null 即删掉，回到默认。</summary>
    public void SetProp(ScenePartId part, string[] path, JsonNode? value) =>
        Apply("part.put", ("part", Id2(part)), ("path", Keys(path)), ("value", value?.DeepClone()));

    /// <summary>改数组里的一个数。</summary>
    public void SetProp(ScenePartId part, string[] path, int index, double value, double[] defaults) =>
        Apply("part.put", ("part", Id2(part)), ("path", Keys(path)), ("value", value), ("index", index), ("defaults", Numbers(defaults)));

    public JsonNode? SlotProp(string slot, params string[] path) => Dig((_root["slots"] as JsonObject)?[slot], path);
    public void SetSlotProp(string slot, string[] path, JsonNode? value) => Apply("slot.put", ("slot", slot), ("path", Keys(path)), ("value", value));

    public JsonNode? SceneProp(params string[] path) => Dig(_root, path);
    public void SetSceneProp(string[] path, JsonNode? value) => Apply("scene.put", ("path", Keys(path)), ("value", value));

    /// <summary>不是这种类型时为 null。</summary>
    public static double? NumberOf(JsonNode? node) => node is JsonValue v && v.GetValueKind() == JsonValueKind.Number ? v.GetValue<double>() : null;
    public static string? TextOf(JsonNode? node) => node is JsonValue v && v.GetValueKind() == JsonValueKind.String ? v.GetValue<string>() : null;
    public static bool? FlagOf(JsonNode? node) => node?.GetValueKind() switch { JsonValueKind.True => true, JsonValueKind.False => false, _ => null };
}
