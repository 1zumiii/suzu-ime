using System.Text.Json.Nodes;

namespace SuzuSettings.Services;

/// <summary>空白场景从普通样式接过来的描边和阴影，让它和原来的候选框看上去一样。</summary>
public sealed record BlankLook(double Border = 0, string BorderColor = "", bool Shadow = true, bool HighlightShadow = false);

/// <summary>场景里的底板、选中框等形状：材质、形状、投影和描边。slot 是 slots 里的键。</summary>
public sealed partial class SceneDocument
{
    public const string Panel = "panel", Item = "item", Header = "header", Selected = "selected";
    private const string BlankId = "blank";

    /// <summary>
    /// 一份只有原版候选框的场景：颜色跟随用户的配色和深浅色，没有灯光，没有装饰。
    /// </summary>
    public static SceneDocument Blank(BlankLook look, IReadOnlyCollection<string> takenNames)
    {
        var root = (JsonObject)JsonNode.Parse("""
            {
              "version": 1, "name": "我的场景", "colors": "user",
              "materials": {
                "panel": { "base": "#FCFCFD", "roughness": 1 },
                "selected": { "base": "#E0EEFF", "roughness": 1 }
              },
              "slots": { "panel": { "material": "panel" }, "selected": { "material": "selected" } },
              "ambient": { "color": "#FFFFFF", "intensity": 1 }
            }
            """)!;
        var blank = new SceneDocument(BlankId, root);
        if (look.Shadow) blank.SetSlotNumber(Panel, "elevation", 5);
        if (look.HighlightShadow) blank.SetSlotNumber(Selected, "elevation", 2);
        if (look.Border > 0) blank.SetOutline(Panel, look.Border, look.BorderColor.Length >= 7 ? look.BorderColor[..7] : "#808894", 1);
        else if (look.Shadow) blank.SetOutline(Panel, 1, "#808894", 0.33);   // 普通样式边上的那条细线
        return blank.CopyAs(blank.Name, " ", takenNames);
    }

    /// <summary>颜色跟随用户的配色，而不是场景自己的。</summary>
    public bool FollowsUserColors => _root["colors"] is JsonValue v && v.TryGetValue(out string? s) && s == "user";

    public bool HasSlot(string slot) => Slot(slot) != null;

    /// <summary>
    /// 加上或去掉一块底板。候选卡片和输入码底板先用半透明的中性灰，深浅配色下都看得出来；
    /// 没有整块底板时它们就是底板，改成不透明。
    /// </summary>
    public void SetSlot(string slot, bool on)
    {
        if (on == HasSlot(slot) || _root["slots"] is not JsonObject slots) return;
        if (!on)
        {
            slots.Remove(slot);
            _text = null;
        }
        else
        {
            if (_root["materials"] is not JsonObject materials) _root["materials"] = materials = new JsonObject();
            string name = slot;
            for (int n = 2; materials.ContainsKey(name); n++) name = slot + n;
            Set(materials, name, slot == Panel
                ? new JsonObject { ["base"] = "#FCFCFD", ["roughness"] = 1 }
                : new JsonObject { ["base"] = "#808894", ["opacity"] = 0.16, ["roughness"] = 1 });
            Set(slots, slot, new JsonObject { ["material"] = name });
            if (slot != Panel) SetOutline(slot, 0.75, "#808894", 0.35);
        }
        if (HasSlot(Panel)) return;
        foreach (string s in new[] { Item, Header })
        {
            if (HasSlot(s) && MaterialNumber(s, "opacity") < 0.5) SetMaterialNumber(s, "opacity", 1);
        }
    }

    // ---------------------------------------------------------------- 形状

    public double SlotNumber(string slot, string key) => Read(Slot(slot), key, 0);

    public void SetSlotNumber(string slot, string key, double value)
    {
        if (Slot(slot) is { } o) Set(o, key, value == 0 ? null : value);
    }

    public bool IsChamfer(string slot) => Slot(slot)?["shape"] is JsonValue v && v.TryGetValue(out string? s) && s == "chamfer";

    public void SetChamfer(string slot, bool on)
    {
        if (Slot(slot) is { } o) Set(o, "shape", on ? "chamfer" : null);
    }

    // ---------------------------------------------------------------- 描边

    public double OutlineNumber(string slot, string key, double fallback) => Read(Slot(slot)?["outline"] as JsonObject, key, fallback);

    /// <summary>描边渐变的起点和终点；只有一种颜色时相同，没有描边时为 null。</summary>
    public (string From, string To)? OutlineColors(string slot) =>
        Colors(slot) is { Count: > 0 } c && c[0] is JsonValue a && c[^1] is JsonValue b && a.TryGetValue(out string? from) && b.TryGetValue(out string? to)
            ? (from, to) : null;

    public void SetOutline(string slot, double width, string color, double opacity)
    {
        if (Slot(slot) is not { } o) return;
        Set(o, "outline", new JsonObject { ["width"] = width, ["opacity"] = opacity, ["colors"] = new JsonArray(color) });
    }

    /// <summary>粗细为 0 即去掉描边；原来没有时补一条浅色的。</summary>
    public void SetOutlineWidth(string slot, double width)
    {
        if (Slot(slot) is not { } o) return;
        if (width <= 0) Set(o, "outline", null);
        else if (o["outline"] is JsonObject line) Set(line, "width", width);
        else SetOutline(slot, width, "#A9B4C8", 0.8);
    }

    public void SetOutlineNumber(string slot, string key, double value)
    {
        if (Slot(slot)?["outline"] is JsonObject o) Set(o, key, value);
    }

    /// <summary>改渐变的一端，中间的颜色不动；两端相同且中间没有别的颜色时并成一种。</summary>
    public void SetOutlineColor(string slot, bool end, string hex)
    {
        if (Colors(slot) is not { Count: > 0 } old || Slot(slot)?["outline"] is not JsonObject o) return;
        List<string> all = old.Select(c => c?.GetValue<string>() ?? hex).ToList();
        if (all.Count == 1) all.Add(all[0]);
        all[end ? all.Count - 1 : 0] = hex;
        if (all.Count == 2 && all[0].Equals(all[1], StringComparison.OrdinalIgnoreCase)) all.RemoveAt(1);
        Set(o, "colors", new JsonArray(all.Select(c => (JsonNode)c).ToArray()));
    }

    /// <summary>描边是渐变：几个颜色里有不同的。</summary>
    public bool OutlineIsGradient(string slot) =>
        Colors(slot) is { Count: > 1 } c && c.Select(x => x?.ToString().ToUpperInvariant()).Distinct().Count() > 1;

    /// <summary>描边两端之间的颜色，最多两个。</summary>
    public IReadOnlyList<string> OutlineMiddle(string slot) =>
        Colors(slot) is { Count: > 2 } c ? c.Skip(1).Take(c.Count - 2).Select(x => x?.ToString() ?? "#FFFFFF").ToList() : Array.Empty<string>();

    public void SetOutlineMiddle(string slot, IReadOnlyList<string> middle)
    {
        if (OutlineColors(slot) is not { } ends || Slot(slot)?["outline"] is not JsonObject o) return;
        Set(o, "colors", new JsonArray(middle.Take(2).Prepend(ends.From).Append(ends.To).Select(c => (JsonNode)c).ToArray()));
    }

    private JsonArray? Colors(string slot) => (Slot(slot)?["outline"] as JsonObject)?["colors"] as JsonArray;

    // ---------------------------------------------------------------- 材质

    /// <summary>没写时的取值与引擎相同。</summary>
    public double MaterialNumber(string slot, string key) =>
        Read(Material(slot), key, key switch { "opacity" => 1, "roughness" => 0.5, _ => 0 });

    public void SetMaterialNumber(string slot, string key, double value)
    {
        if (OwnMaterial(slot) is { } m) Set(m, key, value);
    }

    /// <summary>自发光的强度，0 为不发光。</summary>
    public double Glow(string slot) =>
        Material(slot)?["emission"] is JsonObject e ? Read(e, "intensity", 1) : 0;

    /// <summary>
    /// 开始发光时把底色变成光的颜色、底色压暗；关掉时换回来。看上去的主色不变。
    /// </summary>
    public void SetGlow(string slot, double intensity)
    {
        if (OwnMaterial(slot) is not { } m) return;
        var all = m["gradient"] is JsonObject g ? new[] { m, g } : new[] { m };
        foreach (JsonObject o in all)
        {
            if (o["emission"] is JsonObject e)
            {
                if (intensity > 0) Set(e, "intensity", intensity);
                else
                {
                    if (e["color"] is { } color) Set(o, "base", color.DeepClone());
                    Set(o, "emission", null);
                }
            }
            else if (intensity > 0 && o["base"] is JsonValue v && v.TryGetValue(out string? hex) && hex.Length == 7)
            {
                Set(o, "emission", new JsonObject { ["color"] = hex, ["intensity"] = intensity });
                Set(o, "base", Darker(hex));
            }
        }
    }

    /// <summary>改看上去的主色：发光的材质改光的颜色，底色压暗跟着。</summary>
    public void SetMainColor(string slot, string hex)
    {
        if (OwnMaterial(slot) is not { } m) return;
        if (m["emission"] is JsonObject e) Set(e, "color", hex);
        Set(m, "base", m["emission"] is JsonObject ? Darker(hex) : hex);
    }

    /// <summary>点阵：spacing、radius、strength。</summary>
    public bool HasDots(string slot) => Material(slot)?["dots"] is JsonObject;
    public double DotsNumber(string slot, string key) =>
        Read(Material(slot)?["dots"] as JsonObject, key, key switch { "spacing" => 12, "radius" => 0.75, _ => 0.05 });

    public void SetDots(string slot, bool on)
    {
        if (on != HasDots(slot) && OwnMaterial(slot) is { } m)
            Set(m, "dots", on ? new JsonObject { ["spacing"] = 12, ["radius"] = 1.0, ["strength"] = 0.15 } : null);
    }

    public void SetDotsNumber(string slot, string key, double value)
    {
        if (HasDots(slot) && OwnMaterial(slot)?["dots"] is JsonObject d) Set(d, key, value);
    }

    /// <summary>看上去的主色：发光的材质取光的颜色。</summary>
    public string MainColor(string slot) => GlowColor(slot) ?? Hex(Material(slot), "base") ?? "#FFFFFF";

    /// <summary>自发光的颜色，不发光时为 null。</summary>
    public string? GlowColor(string slot) => Hex(Material(slot)?["emission"] as JsonObject, "color");

    public void SetGlowColor(string slot, string hex)
    {
        if (GlowColor(slot) != null && OwnMaterial(slot)?["emission"] is JsonObject e) Set(e, "color", hex);
    }

    /// <summary>渐变的另一端看上去的颜色和方向；没有渐变时为 null。发光的材质看到的是光的颜色。</summary>
    public (string Color, double Angle)? Gradient(string slot) =>
        Material(slot)?["gradient"] is JsonObject g
            ? (Hex(g["emission"] as JsonObject, "color") ?? Hex(g, "base") ?? GlowColor(slot) ?? Hex(Material(slot), "base") ?? "#FFFFFF", Read(g, "angle", 0))
            : null;

    /// <summary>打开渐变：另一端先用 color 压暗的颜色。</summary>
    public void SetGradient(string slot, bool on, string color)
    {
        if (on == (Gradient(slot) != null) || OwnMaterial(slot) is not { } m) return;
        Set(m, "gradient", on ? new JsonObject { ["base"] = Darker(color), ["angle"] = 90 } : null);
        if (on) SetGradientColor(slot, Darker(color));
    }

    public void SetGradientColor(string slot, string hex)
    {
        if (Gradient(slot) == null || OwnMaterial(slot) is not { } m || m["gradient"] is not JsonObject g) return;
        if (m["emission"] is JsonObject glow)
        {
            Set(g, "emission", new JsonObject { ["color"] = hex, ["intensity"] = Read(g["emission"] as JsonObject ?? glow, "intensity", 1) });
            Set(g, "base", Darker(hex));
        }
        else
        {
            Set(g, "base", hex);
        }
    }

    public void SetGradientAngle(string slot, double angle)
    {
        if (Gradient(slot) != null && OwnMaterial(slot)?["gradient"] is JsonObject g) Set(g, "angle", angle);
    }

    // ---------------------------------------------------------------- 整个场景

    /// <summary>场景要求的排版模板，空为用户的设置。</summary>
    public string Template
    {
        get => _root["template"] is JsonValue v && v.TryGetValue(out string? s) ? s : "";
        set => Set(_root, "template", value.Length == 0 ? null : value);
    }

    /// <summary>环境光。没写时引擎按没有环境光处理。</summary>
    public string AmbientColor
    {
        get => Hex(_root["ambient"] as JsonObject, "color") ?? "#FFFFFF";
        set => SetAmbient("color", value);
    }

    public double AmbientIntensity
    {
        get => _root["ambient"] is JsonObject a ? Read(a, "intensity", 1) : 0;
        set => SetAmbient("intensity", value);
    }

    private void SetAmbient(string key, JsonNode value)
    {
        if (_root["ambient"] is not JsonObject a) _root["ambient"] = a = new JsonObject { ["color"] = "#FFFFFF", ["intensity"] = 0 };
        Set(a, key, value);
    }

    /// <summary>场景指定的文字颜色，没有指定时为 null。key 是 text 里的键。</summary>
    public string? TextColor(string key) => Hex(_root["text"] as JsonObject, key);

    public void SetTextColor(string key, string? hex)
    {
        if (_root["text"] is not JsonObject t)
        {
            if (hex == null) return;
            _root["text"] = t = new JsonObject();
        }
        Set(t, key, hex);
        if (t.Count == 0) Set(_root, "text", null);
    }

    /// <summary>泛光，0～1。</summary>
    public double Glare
    {
        get => Read(_root, "glare", 0);
        set => Set(_root, "glare", value > 0 ? value : null);
    }

    // ---------------------------------------------------------------- 灯光

    /// <summary>
    /// 没有灯时材质看不出质感、模型没有明暗：在斜上方补一盏主灯，高光落在边缘，不盖住文字；
    /// 环境光相应调低，总的亮度差不多。已经有灯（隐藏的也算）时不动，返回空。
    /// </summary>
    public ScenePartId EnsureLight()
    {
        if (Parts.Any(p => p.Kind == ScenePartKind.Light)) return default;
        if (_root["ambient"] is JsonObject a && Read(a, "intensity", 1) > 0.85) Set(a, "intensity", 0.85);
        return Append(ScenePartKind.Light, new JsonObject
        {
            ["name"] = "主灯", ["position"] = Numbers(0.35, -2.5, 90), ["size"] = Numbers(320, 0), ["color"] = "#FFFFFF", ["intensity"] = 1,
        });
    }

    // ----------------------------------------------------------------

    private JsonObject? Slot(string slot) => (_root["slots"] as JsonObject)?[slot] as JsonObject;

    private string? MaterialName(string slot) => Slot(slot)?["material"] is JsonValue v && v.TryGetValue(out string? s) ? s : null;

    private JsonObject? Material(string slot) =>
        MaterialName(slot) is { } name ? (_root["materials"] as JsonObject)?[name] as JsonObject : null;

    /// <summary>要改的材质；和别的部位共用时先分出一份，只影响这一处。</summary>
    private JsonObject? OwnMaterial(string slot)
    {
        if (Material(slot) is not { } shared || _root["slots"] is not JsonObject slots) return null;
        string name = MaterialName(slot)!;
        if (!slots.Any(s => s.Key != slot && MaterialName(s.Key) == name)) return shared;
        var materials = (JsonObject)_root["materials"]!;
        string own = slot;
        for (int n = 2; materials.ContainsKey(own); n++) own = slot + n;
        var copy = (JsonObject)shared.DeepClone();
        materials[own] = copy;
        Set(Slot(slot)!, "material", own);
        return copy;
    }

    private static double Read(JsonObject? o, string key, double fallback) =>
        Real(o?[key]) ?? fallback;

    private static string? Hex(JsonObject? o, string key) =>
        o?[key] is JsonValue v && v.TryGetValue(out string? s) && s.Length >= 7 ? s[..7] : null;

    private static string Darker(string hex) =>
        "#" + string.Concat(Enumerable.Range(0, 3).Select(i => ((int)(Convert.ToInt32(hex.Substring(1 + i * 2, 2), 16) * 0.35)).ToString("X2")));
}
