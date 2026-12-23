using System.Text.Json.Nodes;
using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>描边的四边（上、右、下、左）和四角（左上、右上、右下、左下）各画多粗，每条边占多长。单位 dp。</summary>
public sealed record StrokeParts(bool Segmented, IReadOnlyList<double> Sides, IReadOnlyList<double> Corners, IReadOnlyList<double> Spans, bool Round);

/// <summary>场景里的底板、选中框等形状：材质、形状、投影和描边。slot 是 slots 里的键。</summary>
public sealed partial class SceneDocument
{
    public const string Panel = "panel", Item = "item", Header = "header", Selected = "selected";

    /// <summary>空白场景的编号。它没有文件，草稿从普通样式（“无”）起。</summary>
    public const string BlankId = "blank";

    /// <summary>
    /// 一份看上去和当前普通样式一样的场景：颜色跟随用户的配色和深浅色，描边和阴影照搬，没有灯光，没有装饰。
    /// </summary>
    public static SceneDocument Blank(AppearanceSettings look, string name)
    {
        JsonObject reply = AppearanceCore.Call("scene.blank", new() { ["name"] = name, ["style"] = AppearanceCore.ToObject(AppearanceFormat.ToFlat(look)!) });
        return new(BlankId, reply["scene"]!.GetValue<string>(), (JsonObject)reply["view"]!);
    }

    /// <summary>颜色跟随用户的配色，而不是场景自己的。</summary>
    public bool FollowsUserColors => _view["follows_user"]!.GetValue<bool>();

    public bool HasSlot(string slot) => Slot(slot) != null;

    /// <summary>加上或去掉一块底板。</summary>
    public void SetSlot(string slot, bool on) => Apply("slot.enable", ("slot", slot), ("on", on));

    // ---------------------------------------------------------------- 形状

    public double SlotNumber(string slot, string key) => Real(Slot(slot)?[key], -1) ?? 0;
    public void SetSlotNumber(string slot, string key, double value) => Apply("slot.number", ("slot", slot), ("key", key), ("value", value));

    public bool IsChamfer(string slot) => Slot(slot)?["chamfer"]?.GetValue<bool>() == true;
    public void SetChamfer(string slot, bool on) => Apply("slot.chamfer", ("slot", slot), ("on", on));

    // ---------------------------------------------------------------- 描边

    public double OutlineNumber(string slot, string key, double fallback) => Real(Outline(slot)?[key], -1) ?? fallback;

    /// <summary>描边渐变的起点和终点；只有一种颜色时相同，没有描边时为 null。</summary>
    public (string From, string To)? OutlineColors(string slot) => Colors(slot) is { Count: > 0 } c ? (c[0], c[^1]) : null;

    /// <summary>粗细为 0 即去掉描边；原来没有时补一条浅色的。</summary>
    public void SetOutlineWidth(string slot, double width) => Apply("outline.width", ("slot", slot), ("value", width));

    public void SetOutlineNumber(string slot, string key, double value) => Apply("outline.number", ("slot", slot), ("key", key), ("value", value));

    /// <summary>改渐变的一端，中间的颜色不动；两端相同且中间没有别的颜色时并成一种。</summary>
    public void SetOutlineColor(string slot, bool end, string hex) => Apply("outline.color", ("slot", slot), ("end", end), ("color", hex));

    /// <summary>描边是渐变：几个颜色里有不同的。</summary>
    public bool OutlineIsGradient(string slot) => Outline(slot)?["gradient"]?.GetValue<bool>() == true;

    /// <summary>描边两端之间的颜色，最多两个。</summary>
    public IReadOnlyList<string> OutlineMiddle(string slot) => Colors(slot) is { Count: > 2 } c ? c.Skip(1).SkipLast(1).ToList() : Array.Empty<string>();

    public void SetOutlineMiddle(string slot, IReadOnlyList<string> middle) =>
        Apply("outline.middle", ("slot", slot), ("colors", new JsonArray(middle.Select(c => (JsonNode)c).ToArray())));

    private List<string>? Colors(string slot) => (Outline(slot)?["colors"] as JsonArray)?.Select(c => c!.GetValue<string>()).ToList();

    /// <summary>描边的边和角；没有描边时都是 0。</summary>
    public StrokeParts OutlineParts(string slot)
    {
        JsonObject? line = Outline(slot);
        IReadOnlyList<double> Four(string key, double none) => Enumerable.Range(0, 4).Select(i => Real(line?[key], i) ?? none).ToList();
        return new(line?["segmented"]?.GetValue<bool>() == true, Four("sides", 0), Four("corners", 0), Four("spans", 0.8), line?["round"]?.GetValue<bool>() == true);
    }

    public void SetOutlineSegmented(string slot, bool on) => Apply("outline.segmented", ("slot", slot), ("on", on));
    public void SetOutlineSegment(string slot, string group, int index, double value) =>
        Apply("outline.segment", ("slot", slot), ("group", group), ("index", index), ("value", value));
    public void SetOutlineRound(string slot, bool on) => Apply("outline.round", ("slot", slot), ("on", on));
    public void SetOutlineLeftBar(string slot) => Apply("outline.left_bar", ("slot", slot));

    // ---------------------------------------------------------------- 材质

    public double MaterialNumber(string slot, string key) => Real(Material(slot)?[key], -1) ?? (key == "opacity" ? 1 : 0);
    public void SetMaterialNumber(string slot, string key, double value) => Apply("material.number", ("slot", slot), ("key", key), ("value", value));

    /// <summary>自发光的强度，0 为不发光。</summary>
    public double Glow(string slot) => Real(Material(slot)?["glow"], -1) ?? 0;

    /// <summary>开始发光时把底色变成光的颜色、底色压暗；关掉时换回来。看上去的主色不变。</summary>
    public void SetGlow(string slot, double intensity) => Apply("material.glow", ("slot", slot), ("value", intensity));

    /// <summary>看上去的主色：发光的材质取光的颜色。</summary>
    public string MainColor(string slot) => Material(slot)?["color"]?.GetValue<string>() ?? "#FFFFFF";
    public void SetMainColor(string slot, string hex) => Apply("material.color", ("slot", slot), ("color", hex));

    /// <summary>自发光的颜色，不发光时为 null。</summary>
    public string? GlowColor(string slot) => Material(slot)?["glow_color"]?.GetValue<string>();
    public void SetGlowColor(string slot, string hex) => Apply("material.glow_color", ("slot", slot), ("color", hex));

    /// <summary>点阵：spacing、radius、strength。</summary>
    public bool HasDots(string slot) => Material(slot)?["dots"] is JsonObject;
    public double DotsNumber(string slot, string key) => Real((Material(slot)?["dots"] as JsonObject)?[key], -1) ?? key switch { "spacing" => 12, "radius" => 0.75, _ => 0.05 };
    public void SetDots(string slot, bool on) => Apply("material.dots", ("slot", slot), ("on", on));
    public void SetDotsNumber(string slot, string key, double value) => Apply("material.dots_number", ("slot", slot), ("key", key), ("value", value));

    /// <summary>渐变的另一端看上去的颜色和方向；没有渐变时为 null。</summary>
    public (string Color, double Angle)? Gradient(string slot) =>
        Material(slot)?["gradient"] is JsonObject g ? (g["color"]!.GetValue<string>(), g["angle"]!.GetValue<double>()) : null;

    /// <summary>打开渐变：另一端先用 color 压暗的颜色。</summary>
    public void SetGradient(string slot, bool on, string color) => Apply("material.gradient", ("slot", slot), ("on", on), ("color", color));
    public void SetGradientColor(string slot, string hex) => Apply("material.gradient_color", ("slot", slot), ("color", hex));
    public void SetGradientAngle(string slot, double angle) => Apply("material.gradient_angle", ("slot", slot), ("value", angle));

    // ---------------------------------------------------------------- 整个场景

    /// <summary>场景要求的排版模板，空为用户的设置。</summary>
    public string Template
    {
        get => _view["template"]!.GetValue<string>();
        set => Apply("template", ("template", value));
    }

    /// <summary>环境光。没写时引擎按没有环境光处理。</summary>
    public string AmbientColor
    {
        get => _view["ambient_color"]!.GetValue<string>();
        set => Apply("ambient_color", ("color", value));
    }

    public double AmbientIntensity
    {
        get => _view["ambient"]!.GetValue<double>();
        set => Apply("ambient", ("value", value));
    }

    /// <summary>泛光，0～1。</summary>
    public double Glare
    {
        get => _view["glare"]!.GetValue<double>();
        set => Apply("glare", ("value", value));
    }

    /// <summary>场景指定的文字颜色，没有指定时为 null。key 是 text 里的键。</summary>
    public string? TextColor(string key) =>
        (_root["text"] as JsonObject)?[key] is JsonValue v && v.TryGetValue(out string? s) && s.Length >= 7 ? s[..7] : null;
    public void SetTextColor(string key, string? hex) => Apply("text_color", ("key", key), ("color", hex ?? ""));

    // ----------------------------------------------------------------

    private JsonObject? Slot(string slot) => _view["slots"]![slot] as JsonObject;
    private JsonObject? Outline(string slot) => Slot(slot)?["outline"] as JsonObject;
    private JsonObject? Material(string slot) => Slot(slot)?["material"] as JsonObject;
}
