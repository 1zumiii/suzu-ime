using System.Text.Json.Nodes;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>粒子：一直冒，或者在弹出、打字、换选、翻页时喷一批。范围和默认值与 Mac 的 StudioInspector+Particles.swift 相同。</summary>
public sealed partial class AppearanceViewModel
{
    private const string LookSection = "外观", EmitSection = "发射", FlySection = "运动";

    /// <summary>引擎里的几组现成参数，见 particle_presets.cpp。</summary>
    private static readonly (string Id, string Name)[] ParticlePresets = { ("sparks", "火花"), ("stardust", "星屑"), ("bubbles", "气泡"), ("snow", "飘雪"), ("petals", "花瓣") };

    private static string PresetName(string id) => ParticlePresets.First(p => p.Id == id).Name;

    public void AddParticles(string preset) => AddPart(ScenePartKind.Particles, s => s.AddParticles(preset, PresetName(preset)));

    /// <summary>换成一组现成的参数。自己起的名字不动。</summary>
    public void UseParticlePreset(string preset)
    {
        if (PartKind != ScenePartKind.Particles || !SceneEditable) return;
        SetPart(false, (s, p) =>
        {
            bool renames = ParticlePresets.Any(x => x.Name == s.String(p, "name", ""));
            s.UsePreset(p, preset);
            if (renames) s.SetString(p, "name", PresetName(preset));
        });
        RebuildStructure();
        OnPropertyChanged(nameof(PartName));
    }

    /// <summary>同样的参数，换一种随机的样子。</summary>
    public void ReseedParticles()
    {
        if (PartKind != ScenePartKind.Particles) return;
        double old = PartNumber("seed", 1), next = Random.Shared.Next(1, 10000);
        SetPart(false, (s, p) => s.SetNumber(p, "seed", next == old ? old + 1 : next));
    }

    /// <summary>颜色随寿命变化时带位置；随机取色时位置不起作用。</summary>
    public IReadOnlyList<ColorStop> ParticleStops
    {
        get
        {
            List<string> colors = (Prop("colors") as JsonArray)?.Select(c => AppearanceHex.Normalize(SceneDocument.TextOf(c) ?? "") is { Length: >= 7 } h ? h[..7] : "#FFFFFF").ToList() ?? new();
            if (colors.Count == 0) colors.Add("#FFFFFF");
            double?[] at = (Prop("stops") as JsonArray)?.Select(SceneDocument.NumberOf).ToArray() ?? Array.Empty<double?>();
            return colors.Select((c, i) => new ColorStop(at.Length == colors.Count ? at[i] ?? 0 : colors.Count < 2 ? 0 : (double)i / (colors.Count - 1), c)).ToList();
        }
        set
        {
            if (PartKind != ScenePartKind.Particles || ColorRamp.Clean(value) is not { } next || next.SequenceEqual(ParticleStops)) return;
            SetPart(false, (s, p) =>
            {
                s.SetProp(p, new[] { "stops" }, null);
                s.SetProp(p, new[] { "colors" }, new JsonArray(next.Select(c => (JsonNode)c.Hex).ToArray()));
                if (next.Count > 1) s.SetProp(p, new[] { "stops" }, new JsonArray(next.Select(c => (JsonNode)Math.Round(c.At, 3)).ToArray()));
            });
        }
    }

    public bool ParticleRamp
    {
        get => ParticleStops.Count > 1;
        set
        {
            if (value == ParticleRamp) return;
            string first = ParticleStops[0].Hex;
            ParticleStops = value ? new ColorStop[] { new(0, first), new(1, Contrast(first)) } : new ColorStop[] { new(0, first) };
        }
    }

    /// <summary>用贴图时要先有图，选中后放一颗小星星，再换成自己的。</summary>
    public string ParticleShape
    {
        get => PropText(new[] { "shape" }, "dot");
        set => SetPart(PartKind != ScenePartKind.Particles || value == ParticleShape, (s, p) =>
        {
            if (value == "picture" && s.Prop(p, "rows") == null && s.Prop(p, "frames") == null)
            {
                s.SetProp(p, new[] { "palette" }, new JsonObject { ["a"] = "#FFFFFF" });
                s.SetProp(p, new[] { "rows" }, new JsonArray("..a..", ".aaa.", "aaaaa", ".aaa.", "..a.."));
            }
            s.SetString(p, "shape", value);
        });
    }

    public async Task ImportParticlePictureAsync(string path)
    {
        if (PartKind != ScenePartKind.Particles || !SceneEditable) return;
        ScenePartId part = SelectedPart;
        if (await ReadSpriteAsync(path) is not { } art || PartKind != ScenePartKind.Particles || SelectedPart != part) return;
        SetPart(false, (s, p) =>
        {
            art.Replace(s, p);
            s.SetString(p, "shape", "picture");
            s.SetProp(p, new[] { "colors" }, null);   // 照图片原来的颜色
            s.SetProp(p, new[] { "stops" }, null);
        });
    }

    // ---------------------------------------------------------------- 属性栏

    private string ParticlesFrom => PropText(new[] { "from" }, "point");

    private IEnumerable<ElementField> SourceFields()
    {
        yield return Segments(PropPick("发射形状", At("from"), "point", ("点", "point"), ("线", "span"), ("边缘", "edge")));
        yield return When(PropPick("位于", At("side"), "around", ("四周", "around"), ("上边", "top"), ("下边", "bottom"), ("左边", "left"), ("右边", "right")), () => ParticlesFrom == "edge");
    }

    private IEnumerable<ElementField> ParticleFields()
    {
        double[] span = { 1, 0 };
        bool Wide() => ParticlesFrom == "span";
        yield return OnAxis("范围", "宽", AxisTone.X, When(ItemRow("范围宽度", At("span"), 0, span, 0, 2, 5, "%"), Wide));
        yield return OnAxis("范围", "高", AxisTone.Y, When(ItemRow("范围高度", At("span"), 1, span, 0, 2, 5, "%"), Wide));
        yield return Fine(WhenField());
        foreach (ElementField f in In(LookSection, ParticleLook())) yield return f;
        foreach (ElementField f in In(EmitSection, ParticleEmission())) yield return f;
        foreach (ElementField f in In(FlySection, ParticleFlight())) yield return f;
        foreach (ElementField f in In(EffectSection, PartEffects(ScenePartKind.Particles))) yield return f;
    }

    private IEnumerable<ElementField> ParticleLook()
    {
        bool Picture() => ParticleShape == "picture";
        double[] scale = { 1, 1 }, fade = { 0.1, 0.4 };
        yield return Act("", new("套用预设", () => { }) { Menu = ParticlePresets.Select(p => new ElementButton(p.Name, () => UseParticlePreset(p.Id))).ToArray() },
            new("换一批", ReseedParticles));
        yield return Pick("形状", () => ParticleShape, v => ParticleShape = v,
            ("圆点", "dot"), ("方块", "square"), ("火花条", "spark"), ("星形", "star"), ("花瓣", "petal"), ("贴图", "picture"));
        yield return When(Act("", new ElementButton("更换图片…", () => PickInto(ImportParticlePictureAsync))), Picture);
        foreach (ElementField f in SpanRow("大小", "size", 2, 4, 0.5, 40, 0.5, "px")) yield return f;
        yield return Switch("多种颜色", () => ParticleRamp, v => ParticleRamp = v);
        yield return When(Tint("颜色", () => ParticleStops[0].Hex, v => ParticleStops = new ColorStop[] { new(0, v) }), () => !ParticleRamp);
        yield return RampField("色标颜色", () => ParticleRamp, () => ParticleStops, v => ParticleStops = v);
        yield return When(PropSwitch("每个随机取一种", At("vary"), false), () => ParticleRamp);
        yield return PropRow("不透明度", new[] { "opacity" }, 1, 0, 1, 1, "%");
        yield return Fine(ItemRow("开始大小", At("scale"), 0, scale, 0, 4, 5, "%"));
        yield return Fine(ItemRow("结束大小", At("scale"), 1, scale, 0, 4, 5, "%"));
        yield return Fine(OnAxis("淡入淡出", "入", AxisTone.X, ItemRow("淡入", At("fade"), 0, fade, 0, 1, 5, "%")));
        yield return Fine(OnAxis("淡入淡出", "出", AxisTone.Y, ItemRow("淡出", At("fade"), 1, fade, 0, 1, 5, "%")));
        yield return Fine(PropRow("闪烁", new[] { "twinkle" }, 0, 0, 1, 5, "%"));
        yield return Fine(When(PropRow("拖尾时长", new[] { "trail" }, 0.04, 0, 0.3, 0.01, "s"), () => ParticleShape == "spark"));
        yield return Fine(When(PropRow("边缘虚化", new[] { "soft" }, 0, 0, 1, 5, "%"), () => !Picture()));
        yield return Fine(When(PropRow("镂空", new[] { "hollow" }, 0, 0, 1, 5, "%"), () => !Picture()));
        yield return Fine(When(PropRow("播放速度", new[] { "fps" }, 0, 0, 30, 0.5, "帧/秒"), () => Picture() && SpriteFrames > 1));
        yield return Fine(PropRow("避开文字", new[] { "clear_text" }, 0.8, 0, 1, 5, "%"));
    }

    private IEnumerable<ElementField> ParticleEmission()
    {
        yield return PropRow("每秒数量", new[] { "rate" }, 0, 0, 120, 1, "");
        yield return PropRow("弹出时", new[] { "burst", "appear" }, 0, 0, 120, 1, "");
        yield return PropRow("打字时", new[] { "burst", "type" }, 0, 0, 120, 1, "");
        yield return PropRow("换选时", new[] { "burst", "select" }, 0, 0, 120, 1, "");
        yield return PropRow("翻页时", new[] { "burst", "page" }, 0, 0, 120, 1, "");
        yield return Act("同时最多显示 400 个，超出时先出现的先消失。");
        yield return Fine(PropRow("喷发时长", new[] { "burst", "over" }, 0, 0, 3, 0.05, "s"));
    }

    private IEnumerable<ElementField> ParticleFlight()
    {
        foreach (ElementField f in SpanRow("寿命", "life", 0.6, 1.2, 0.05, 12, 0.05, "s")) yield return f;
        foreach (ElementField f in SpanRow("初速", "speed", 20, 60, 0, 800, 1, "px/s")) yield return f;
        yield return PropRow("方向", new[] { "direction" }, -90, -180, 180, 5, "°");
        yield return When(Switch("朝外发射", () => PropFlag(new[] { "outward" }, false), v =>
        {
            if (v != PropFlag(new[] { "outward" }, false)) SetProp(new[] { "outward" }, v);
        }, note: "方向从每条边的外侧量起，0° 为正对外侧。"), () => ParticlesFrom == "edge");
        yield return PropRow("张角", new[] { "spread" }, 360, 0, 360, 5, "°");
        yield return PropRow("重力", new[] { "gravity" }, 0, -1000, 1000, 5, "");
        yield return PropRow("阻力", new[] { "drag" }, 0, 0, 12, 0.1, "");
        string[] sway = { "sway", "amplitude" };
        yield return Fine(PropRow("左右摆幅", sway, 0, 0, 60, 0.5, "px"));
        yield return Fine(When(PropRow("摆动周期", new[] { "sway", "period" }, 2, 0.2, 20, 0.1, "s"), () => PropNumber(sway, 0) > 0));
        foreach (ElementField f in SpanRow("自转", "spin", 0, 0, -1440, 1440, 5, "°/s")) yield return Fine(f);
        yield return Fine(PropRow("翻转", new[] { "tumble" }, 0, 0, 4, 0.05, "圈/秒"));
    }

    /// <summary>每个粒子在两个数之间随机取。拖过另一头时推着它一起走。</summary>
    private IEnumerable<ElementField> SpanRow(string title, string key, double low, double high, double min, double max, double step, string unit)
    {
        string[] path = { key };
        double[] standard = { low, high };
        ElementField End(string label, AxisTone tone, int i) => OnAxis(title, label, tone, Ratio($"{title}最{label}值", min, max, step, unit, () => PropItem(path, i, standard), v =>
        {
            double other = PropItem(path, 1 - i, standard);
            if (i == 0 ? v <= other : v >= other) SetPropItem(path, i, v, standard);
            else SetProp(path, new JsonArray(v, v));
        }));
        yield return End("小", AxisTone.X, 0);
        yield return End("大", AxisTone.Y, 1);
    }
}
