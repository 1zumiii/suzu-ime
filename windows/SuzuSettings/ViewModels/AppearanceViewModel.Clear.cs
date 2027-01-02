using System.Text.Json.Nodes;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>模型的透光材质：几种现成的，和各项数值。没写的取模型文件自带的值。与 Mac 的 SceneStudio+Refraction.swift 相同。</summary>
public sealed partial class AppearanceViewModel
{
    private static readonly string[] Refract = { "refract" };

    /// <summary>写进场景的各项。宝石留着模型自己的颜色，“自带”什么也不写。</summary>
    private static JsonObject ClearPreset(string id) => id switch
    {
        "gem" => new() { ["ior"] = 1.75, ["dispersion"] = 0.5, ["density"] = 0.8 },
        "glass" => new() { ["ior"] = 1.5, ["dispersion"] = 0.15, ["tint"] = "#E4F2EE", ["density"] = 0.15 },
        "ice" => new() { ["ior"] = 1.31, ["dispersion"] = 0.05, ["tint"] = "#CFE8FB", ["density"] = 0.3 },
        "water" => new() { ["ior"] = 1.33, ["dispersion"] = 0.1, ["tint"] = "#8FD3F2", ["density"] = 0.22 },
        _ => new(),
    };

    private static readonly (string Name, string Id)[] ClearPresets = { ("宝石", "gem"), ("玻璃", "glass"), ("冰", "ice"), ("水", "water"), ("自带", "own") };

    public bool PartClear
    {
        get => PartKind == ScenePartKind.Model && Prop(Refract) != null;
        set
        {
            if (PartKind == ScenePartKind.Model && value != PartClear) SetProp(Refract, value ? ClearPreset(ModelGlass.Transmits ? "own" : "gem") : null);
        }
    }

    private SceneModels.Glass ModelGlass => PartKind == ScenePartKind.Model ? SceneModels.GlassOf(UserDir, _scene?.String(SelectedPart, "file", "") ?? "") : SceneModels.Glass.None;

    /// <summary>与哪一种现成的完全相同，调过之后为空。</summary>
    public string PartClearPreset
    {
        get => Prop(Refract) is { } now ? ClearPresets.FirstOrDefault(p => JsonNode.DeepEquals(ClearPreset(p.Id), now)).Id ?? "" : "";
        set
        {
            if (PartClear && value.Length > 0 && value != PartClearPreset) SetProp(Refract, ClearPreset(value));
        }
    }

    private IEnumerable<ElementField> ClearFields()
    {
        yield return Segments(Pick("", () => PartClearPreset, v => PartClearPreset = v, ClearPresets));
        yield return PropRow("透光度", At("refract", "amount"), () => ModelGlass.Amount, 0, 1, 1, "%");
        yield return PropRow("折射率", At("refract", "ior"), () => ModelGlass.Ior, 1, 2.5, 0.01, "");
        yield return PropRow("色散强度", At("refract", "dispersion"), () => ModelGlass.Dispersion, 0, 1, 1, "%");
        string[] tint = { "refract", "tint" };
        string Now() => AppearanceHex.Normalize(PropText(tint, "")) is { Length: >= 7 } c ? c[..7] : ModelGlass.Tint;
        yield return Tint("颜色", Now, hex =>
        {
            if (AppearanceHex.Normalize(hex) is { Length: >= 7 } c && !c[..7].Equals(Now(), StringComparison.OrdinalIgnoreCase)) SetProp(tint, c[..7]);
        });
        yield return PropRow("颜色浓度", At("refract", "density"), () => Math.Min(ModelGlass.Density, 4), 0, 4, 5, "%");
    }
}
