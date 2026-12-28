using System.Text.Json.Nodes;
using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>描边的四边（上、右、下、左）和四角（左上、右上、右下、左下）各画多粗，每条边占多长。单位 dp。</summary>
public sealed record StrokeParts(bool Segmented, IReadOnlyList<double> Sides, IReadOnlyList<double> Corners, IReadOnlyList<double> Spans, bool Round);

/// <summary>场景里的底板、选中框等形状：材质、形状、投影和描边。slot 是 slots 里的键。</summary>
public sealed partial class SceneDocument
{
    public const string Panel = "panel", Item = "item", Header = "header", Selected = "selected", Base = "base", Pager = "pager";

    /// <summary>全部部位。base 是实体边框，pager 是翻页箭头的底板。</summary>
    public static readonly string[] AllSlots = { Panel, Item, Header, Base, Pager, Selected };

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
    public void SetSlotNumber(string slot, string key, double value) => Apply("slot.number", ("slot", slot), ("key", key), ("value", value), ("keep", true));

    public bool IsChamfer(string slot) => Slot(slot)?["chamfer"]?.GetValue<bool>() == true;
    public void SetChamfer(string slot, bool on) => Apply("slot.chamfer", ("slot", slot), ("on", on));

    /// <summary>已经加上的效果。强度调到 0 也还在，移除才没有。</summary>
    public IReadOnlyList<string> Effects(string slot) =>
        (Slot(slot)?["effects"] as JsonArray)?.Select(e => e!.GetValue<string>()).ToList() ?? (IReadOnlyList<string>)Array.Empty<string>();
    public void SetEffect(string slot, string name, bool on) => Apply("effect", ("slot", slot), ("name", name), ("on", on));

    // ---------------------------------------------------------------- 实体边框

    /// <summary>四边的粗细：上、右、下、左。</summary>
    public double FrameSide(int index) => Real(Slot(Base)?["sides"], index) ?? 0;
    public void SetFrameSide(int index, double value) => Apply("slot.side", ("slot", Base), ("index", index), ("value", value));

    /// <summary>画在边的哪一侧：inside、center、outside。实体边框的和线条的各记各的。</summary>
    public string FrameAlign => Slot(Base)?["align"]?.GetValue<string>() ?? "inside";
    public void SetFrameAlign(string value) => Apply("slot.align", ("slot", Base), ("value", value));
    public string OutlineAlign(string slot) => Outline(slot)?["align"]?.GetValue<string>() ?? "inside";
    public void SetOutlineAlign(string slot, string value) => Apply("outline.align", ("slot", slot), ("value", value));

    /// <summary>边框外沿的圆角或切角，没设时为 null。</summary>
    public double? FrameCorner => Real(Slot(Base)?["corner"], -1) is >= 0 and double own ? own : null;
    public void SetFrameCorner(double value) => Apply("slot.corner", ("slot", Base), ("value", value));

    /// <summary>边框填满候选卡片之间的缝。</summary>
    public bool FrameFills => Slot(Base)?["fill"]?.GetValue<bool>() == true;
    public void SetFrameFills(bool on) => Apply("slot.fill", ("slot", Base), ("on", on));

    /// <summary>右边框加宽，把翻页箭头包进去。</summary>
    public bool FrameHoldsPager => Slot(Base)?["pager"]?.GetValue<bool>() == true;
    public void SetFrameHoldsPager(bool on) => Apply("slot.pager", ("slot", Base), ("on", on));

    // ---------------------------------------------------------------- 描边

    public double OutlineNumber(string slot, string key, double fallback) => Real(Outline(slot)?[key], -1) ?? fallback;

    /// <summary>描边渐变的起点和终点；只有一种颜色时相同，没有描边时为 null。</summary>
    public (string From, string To)? OutlineColors(string slot) => Colors(slot) is { Count: > 0 } c ? (c[0], c[^1]) : null;

    /// <summary>粗细为 0 即去掉描边；原来没有时补一条浅色的。</summary>
    public void SetOutlineWidth(string slot, double width) => Apply("outline.width", ("slot", slot), ("value", width), ("keep", true));

    public void SetOutlineNumber(string slot, string key, double value) => Apply("outline.number", ("slot", slot), ("key", key), ("value", value));

    /// <summary>描边是渐变：几个颜色里有不同的。</summary>
    public bool OutlineIsGradient(string slot) => Outline(slot)?["gradient"]?.GetValue<bool>() == true;

    /// <summary>描边的全部色标，1 到 4 个。</summary>
    public IReadOnlyList<ColorStop> OutlineRamp(string slot) => Colors(slot) is not { } c ? Array.Empty<ColorStop>()
        : c.Select((hex, i) => new ColorStop(Real(Outline(slot)?["stops"], i) ?? 0, hex)).ToList();

    public void SetOutlineRamp(string slot, IReadOnlyList<ColorStop> stops) => ApplyRamp("outline.ramp", slot, stops);

    private void ApplyRamp(string op, string slot, IReadOnlyList<ColorStop> stops) => Apply(op, ("slot", slot),
        ("colors", new JsonArray(stops.Select(s => (JsonNode)s.Hex).ToArray())), ("stops", new JsonArray(stops.Select(s => (JsonNode)s.At).ToArray())));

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
    public void SetMaterialNumber(string slot, string key, double value, bool keep = false) =>
        Apply("material.number", ("slot", slot), ("key", key), ("value", value), ("keep", keep));

    /// <summary>受不受光，默认受。</summary>
    public bool IsLit(string slot) => Material(slot)?["lit"]?.GetValue<bool>() != false;
    public void SetLit(string slot, bool on) => Apply("material.lit", ("slot", slot), ("on", on));

    /// <summary>自发光的强度，0 为不发光。</summary>
    public double Glow(string slot) => Real(Material(slot)?["glow"], -1) ?? 0;

    /// <summary>开始发光时把底色变成光的颜色、底色压暗；关掉时换回来。看上去的主色不变。</summary>
    public void SetGlow(string slot, double intensity, bool keep = false) => Apply("material.glow", ("slot", slot), ("value", intensity), ("keep", keep));

    /// <summary>看上去的主色：发光的材质取光的颜色。</summary>
    public string MainColor(string slot) => Material(slot)?["color"]?.GetValue<string>() ?? "#FFFFFF";
    public void SetMainColor(string slot, string hex) => Apply("material.color", ("slot", slot), ("color", hex));

    /// <summary>自发光的颜色，不发光时为 null。</summary>
    public string? GlowColor(string slot) => Material(slot)?["glow_color"]?.GetValue<string>();
    public void SetGlowColor(string slot, string hex) => Apply("material.glow_color", ("slot", slot), ("color", hex));

    /// <summary>规则纹理：none、dot、square、hex。</summary>
    public string Texture(string slot) => Dots(slot) is { } dots ? dots["shape"]?.GetValue<string>() ?? "dot" : "none";
    public void SetTexture(string slot, string shape) => Apply("material.texture", ("slot", slot), ("shape", shape));

    /// <summary>纹理的颜色，没设时为 null。</summary>
    public string? TextureColor(string slot) => Dots(slot)?["color"]?.GetValue<string>() is { Length: > 0 } color ? color : null;
    public void SetTextureColor(string slot, string hex) => Apply("material.dots_color", ("slot", slot), ("color", hex));

    /// <summary>网格挡在文字前面。</summary>
    public bool TextureInFront(string slot) => Dots(slot)?["layer"]?.GetValue<string>() == "front";
    public void SetTextureInFront(string slot, bool on) => Apply("material.texture_layer", ("slot", slot), ("layer", on ? "front" : "back"));

    /// <summary>spacing、radius、strength。</summary>
    public double DotsNumber(string slot, string key) => Real(Dots(slot)?[key], -1) ?? key switch { "spacing" => 12, "radius" => 0.75, _ => 0.05 };
    public void SetDotsNumber(string slot, string key, double value) => Apply("material.dots_number", ("slot", slot), ("key", key), ("value", value));

    /// <summary>渐变的另一端看上去的颜色和方向；没有渐变时为 null。</summary>
    public (string Color, double Angle)? Gradient(string slot) =>
        Material(slot)?["gradient"] is JsonObject g ? (g["color"]!.GetValue<string>(), g["angle"]!.GetValue<double>()) : null;

    /// <summary>打开渐变：另一端先用 color 压暗的颜色。</summary>
    public void SetGradient(string slot, bool on, string color) => Apply("material.gradient", ("slot", slot), ("on", on), ("color", color));
    public void SetGradientColor(string slot, string hex) => Apply("material.gradient_color", ("slot", slot), ("color", hex));
    public void SetGradientAngle(string slot, double angle) => Apply("material.gradient_angle", ("slot", slot), ("value", angle));

    /// <summary>填充的全部颜色，纯色只有一个。</summary>
    public IReadOnlyList<ColorStop> Fill(string slot) => Material(slot)?["gradient"] is not JsonObject g ? new[] { new ColorStop(0, MainColor(slot)) }
        : (g["colors"] as JsonArray)!.Select((c, i) => new ColorStop(Real(g["stops"], i) ?? 0, c!.GetValue<string>())).ToList();
    public void SetFill(string slot, IReadOnlyList<ColorStop> stops) => ApplyRamp("material.ramp", slot, stops);

    // ---------------------------------------------------------------- 自己指定的投影

    private JsonObject? Shadow(string slot) => Slot(slot)?["shadow"] as JsonObject;

    /// <summary>不按高度和灯光算，颜色、模糊、偏移自己定。</summary>
    public bool HasOwnShadow(string slot) => Shadow(slot) != null;
    public void SetOwnShadow(string slot, bool on) => Apply("slot.shadow", ("slot", slot), ("on", on));
    public double ShadowNumber(string slot, string key) => Real(Shadow(slot)?[key], -1) ?? 0;
    public void SetShadowNumber(string slot, string key, double value) => Apply("slot.shadow_number", ("slot", slot), ("key", key), ("value", value));
    public string ShadowColor(string slot) => Shadow(slot)?["color"]?.GetValue<string>() ?? "#000000";
    public void SetShadowColor(string slot, string hex) => Apply("slot.shadow_color", ("slot", slot), ("color", hex));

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

    // ---------------------------------------------------------------- 间距和换选动效

    /// <summary>场景要求的最小间距，0 为不限制。</summary>
    public double LayoutNumber(string key) => Real((_view["layout"] as JsonObject)?[key], -1) ?? 0;
    public void SetLayout(string key, double value) => Apply("layout", ("key", key), ("value", value));

    private JsonObject? SelectView => (_view["transitions"] as JsonObject)?["select"] as JsonObject;

    /// <summary>换选时选中框怎么走：jump、slide、glow。</summary>
    public string SelectStyle => SelectView?["style"]?.GetValue<string>() ?? "jump";
    public void SetSelectStyle(string style) => Apply("select.style", ("style", style));

    /// <summary>滑动的手感：smooth、bounce、snappy。</summary>
    public string SelectFeel => SelectView?["feel"]?.GetValue<string>() ?? "smooth";
    public void SetSelectFeel(string feel) => Apply("select.feel", ("feel", feel));

    public double SelectNumber(string key, double fallback) => Real(SelectView?[key], -1) ?? fallback;
    public void SetSelectNumber(string key, double value) => Apply("select.number", ("key", key), ("value", value));

    /// <summary>换选时亮一下（pulse）和选中后的震颤（tremor）。</summary>
    public double SelectNumber(string group, string key, double fallback) => Real((SelectView?[group] as JsonObject)?[key], -1) ?? fallback;
    public void SetSelectNumber(string group, string key, double value) => Apply("select." + group, ("key", key), ("value", value));

    /// <summary>像素装置换选时药液的动法，普通场景为 null。</summary>
    public double? PourNumber(string key) => Real((_view["pour"] as JsonObject)?[key], -1);
    public void SetPour(string key, double value) => Apply("pour.number", ("key", key), ("value", value));

    // ---------------------------------------------------------------- 模型和光环自带的灯

    private JsonObject? LightOf(ScenePartId part) => At(part)?["light"] as JsonObject;

    public bool HasLight(ScenePartId part) => LightOf(part) != null;
    public void SetLight(ScenePartId part, bool on) => Apply("part.light", ("part", Id2(part)), ("on", on));

    public string LightColor(ScenePartId part) => LightOf(part)?["color"]?.GetValue<string>() is { Length: >= 7 } color ? color[..7].ToUpperInvariant() : "#FFFFFF";
    public void SetLightColor(ScenePartId part, string hex) => Apply("part.light_color", ("part", Id2(part)), ("color", hex));

    public double LightNumber(ScenePartId part, string key, double fallback) => Real(LightOf(part)?[key], -1) ?? fallback;
    public void SetLightNumber(ScenePartId part, string key, double value) => Apply("part.light_number", ("part", Id2(part)), ("key", key), ("value", value));

    public bool HasLightPulse(ScenePartId part) => LightOf(part)?["pulse"] is JsonObject;
    public void SetLightPulse(ScenePartId part, bool on) => Apply("part.light_pulse", ("part", Id2(part)), ("on", on));

    public double LightPulseNumber(ScenePartId part, string key, double fallback) => Real((LightOf(part)?["pulse"] as JsonObject)?[key], -1) ?? fallback;
    public void SetLightPulseNumber(ScenePartId part, string key, double value) => Apply("part.light_pulse_number", ("part", Id2(part)), ("key", key), ("value", value));

    /// <summary>模型受不受场景的光照，默认受。</summary>
    public bool IsLit(ScenePartId part) => At(part)?["lit"]?.GetValue<bool>() != false;
    public void SetLit(ScenePartId part, bool on) => Apply("part.lit", ("part", Id2(part)), ("on", on));

    /// <summary>场景里有没有模型或光环自带的灯，材质“反光”映的是这种灯。</summary>
    public bool HasPartLight => _view["part_lit"]?.GetValue<bool>() == true;

    /// <summary>场景指定的文字颜色，没有指定时为 null。key 是 text 里的键。</summary>
    public string? TextColor(string key) =>
        (_root["text"] as JsonObject)?[key] is JsonValue v && v.TryGetValue(out string? s) && s.Length >= 7 ? s[..7] : null;
    public void SetTextColor(string key, string? hex) => Apply("text_color", ("key", key), ("color", hex ?? ""));

    // ----------------------------------------------------------------

    private JsonObject? Slot(string slot) => _view["slots"]![slot] as JsonObject;
    private JsonObject? Outline(string slot) => Slot(slot)?["outline"] as JsonObject;
    private JsonObject? Dots(string slot) => Material(slot)?["dots"] as JsonObject;
    private JsonObject? Material(string slot) => Slot(slot)?["material"] as JsonObject;
}
