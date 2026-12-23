using System.Runtime.InteropServices;
using System.Text.Encodings.Web;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace SuzuSettings.Services;

/// <summary>
/// 共享外观配置（core/render/include/suzu/appearance，与 Mac、候选窗同一份）：键表、默认值、整理、外观包转换和场景的编辑规则。
/// 方法和参数见 core/render/src/appearance/README.md。
/// </summary>
public static class AppearanceCore
{
    [DllImport("SuzuControl.dll", CallingConvention = CallingConvention.Cdecl)]
    private static extern IntPtr suzu_win_control_appearance([MarshalAs(UnmanagedType.LPUTF8Str)] string method, [MarshalAs(UnmanagedType.LPUTF8Str)] string args);

    [DllImport("SuzuControl.dll", CallingConvention = CallingConvention.Cdecl)]
    private static extern void suzu_win_control_free_string(IntPtr text);

    private static readonly JsonSerializerOptions Plain = new() { Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping };

    /// <summary>出错时返回 null，error 为原因。</summary>
    public static JsonObject? TryCall(string method, JsonObject args, out string error)
    {
        IntPtr text = suzu_win_control_appearance(method, args.ToJsonString(Plain));
        if (text == IntPtr.Zero) throw new InvalidOperationException("共享外观配置没有返回结果");
        try
        {
            var reply = (JsonObject)JsonNode.Parse(Marshal.PtrToStringUTF8(text)!)!;
            error = reply["error"]?.GetValue<string>() ?? "";
            return error.Length == 0 ? reply : null;
        }
        finally
        {
            suzu_win_control_free_string(text);
        }
    }

    /// <summary>不该出错的调用：参数由程序拼出，出错说明写错了。</summary>
    public static JsonObject Call(string method, JsonObject args) =>
        TryCall(method, args, out string error) ?? throw new InvalidOperationException($"{method}：{error}");

    /// <summary>字段值和 JSON 互转：数是 double，开关是 bool，其余是字符串。</summary>
    public static JsonNode? ToNode(object? value) => value switch
    {
        double d => double.IsFinite(d) ? JsonValue.Create(d) : null,
        bool b => JsonValue.Create(b),
        string s => JsonValue.Create(s),
        _ => null,
    };

    public static object FromNode(JsonNode node) => node.GetValueKind() switch
    {
        JsonValueKind.Number => node.GetValue<double>(),
        JsonValueKind.True => true,
        JsonValueKind.False => false,
        _ => node.GetValue<string>(),
    };

    public static JsonObject ToObject(IEnumerable<KeyValuePair<string, object?>> flat)
    {
        var o = new JsonObject();
        foreach (var (k, v) in flat) o[k] = ToNode(v);
        return o;
    }

    public static Dictionary<string, object> FromObject(JsonObject flat) => flat.ToDictionary(kv => kv.Key, kv => FromNode(kv.Value!));
}
