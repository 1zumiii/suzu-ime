using System.Text.Json.Nodes;

namespace SuzuSettings.Services;

/// <summary>环境反射、接触阴影，和罩在文字前面的玻璃。</summary>
public sealed partial class SceneDocument
{
    private JsonObject? Environment => _view["environment"] as JsonObject;

    /// <summary>intensity、turn、size、soft。强度为 0 就是没有。</summary>
    public double EnvironmentNumber(string key) => Real(Environment?[key], -1) ?? 0;
    public void SetEnvironmentNumber(string key, double value) => Apply("environment", ("key", key), ("value", value));

    /// <summary>自己设的颜色，没设时为 null。key 为 sky、ground、window。</summary>
    public string? EnvironmentOwnColor(string key) => Environment?[key]?.GetValue<string>() is { Length: >= 7 } color ? color[..7] : null;

    /// <summary>映出来的颜色，没设时是引擎从主题的光里取到的。</summary>
    public string EnvironmentColor(string key) =>
        EnvironmentOwnColor(key) ?? (Environment?["auto"] as JsonObject)?[key]?.GetValue<string>() ?? "#FFFFFF";

    /// <summary>null 为跟随主题的光。</summary>
    public void SetEnvironmentColor(string key, string? hex) => Apply("environment_color", ("key", key), ("color", hex ?? ""));

    /// <summary>接触阴影，0～1。</summary>
    public double Contact
    {
        get => Real(_view["contact"], -1) ?? 0;
        set => Apply("contact", ("value", value));
    }

    private JsonObject? Glass(string slot) => Slot(slot)?["glass"] as JsonObject;

    /// <summary>thickness、bend、dispersion、shine、soft、tint。</summary>
    public double GlassNumber(string slot, string key) => Real(Glass(slot)?[key], -1) ?? 0;
    public void SetGlassNumber(string slot, string key, double value) => Apply("slot.glass", ("slot", slot), ("key", key), ("value", value));
    public string GlassColor(string slot) => Glass(slot)?["color"]?.GetValue<string>() ?? "#FFFFFF";
    public void SetGlassColor(string slot, string hex) => Apply("slot.glass_color", ("slot", slot), ("color", hex));
}
