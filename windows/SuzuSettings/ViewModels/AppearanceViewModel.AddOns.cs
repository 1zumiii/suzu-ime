using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>场景、场景部件、候选词和背景图片在“＋”里的效果。值本来就在各自的属性里，这里只管加上和移除。</summary>
public sealed partial class AppearanceViewModel
{
    /// <summary>Set 加上时给一个看得出来的值，移除时关掉。Keeps 的调到 0 也留着，移除才消失；Can 为 false 时不能加。</summary>
    private sealed record AddOn(string Id, Func<bool> On, Action<bool> Set, bool Keeps = false, Func<bool>? Can = null);

    private readonly Dictionary<(CanvasElement, ScenePartKind), IReadOnlyList<AddOn>> _addOns = new();

    private IReadOnlyList<AddOn> AddOns
    {
        get
        {
            var key = (SelectedElement, PartKind);
            if (!_addOns.TryGetValue(key, out var all)) _addOns[key] = all = BuildAddOns(SelectedElement, PartKind).ToList();
            return all;
        }
    }

    private AddOn? AddOnOf(string effect) => AddOns.FirstOrDefault(e => e.Id == effect);

    private bool AddOnsEditable => SelectedElement switch
    {
        CanvasElement.Background => DecorationEditable,
        CanvasElement.Item => SceneEditable && SceneActive && !ScenePours,
        _ => SceneEditable && SceneActive,
    };

    private static AddOn Amount(string id, Func<double> get, Action<double> set, double start) => new(id, () => get() != 0, on => set(on ? start : 0), Keeps: true);

    private IEnumerable<AddOn> BuildAddOns(CanvasElement element, ScenePartKind kind)
    {
        switch (element)
        {
            case CanvasElement.Panel:
                yield return new("sheen", () => SceneInactive && F("glass_sheen"), on => SetX("glass_sheen", on));
                break;
            case CanvasElement.Background:
                yield return new("scroll", () => HasBackground && BackgroundScroll, on => BackgroundScroll = on, Can: () => HasBackground);
                yield return Amount("overlay", () => HasBackground ? BackgroundMaskPercent : 0, v => BackgroundMaskPercent = v, 30) with { Can = () => HasBackground };
                break;
            case CanvasElement.Item:
                yield return new("emphasis", () => SelectPulses, on => SelectPulses = on, Keeps: true);
                yield return new("tremble", () => SelectTrembles, on => SelectTrembles = on, Keeps: true);
                break;
            case CanvasElement.Scene:
                yield return Amount("bloom", () => SceneGlarePercent, v => SceneGlarePercent = v, 30);
                yield return Amount("contact", () => SceneContact, v => SceneContact = v, 50);
                yield return Amount("environment", () => EnvironmentStrength, v => EnvironmentStrength = v, 100);
                yield return new("pixelate", () => ScenePixelated, on => ScenePixelated = on);
                yield return new("hdr", () => SceneHdr, on => SceneHdr = on);
                break;
            case CanvasElement.ScenePart:
                if (kind is ScenePartKind.Model or ScenePartKind.Ring)
                {
                    yield return Amount("turn", () => PartTurn, v => PartTurn = v, 30);
                    if (kind == ScenePartKind.Model) yield return new("refract", () => PartClear, on => PartClear = on);
                    if (kind == ScenePartKind.Model) yield return Amount("react", () => PartReact, v => PartReact = v, 90);
                    yield return Amount("soft_shadow", () => PartShadow, v => PartShadow = v, 50);
                    yield return Amount("bloom", () => PartBloom, v => PartBloom = v, 100);
                }
                if (kind == ScenePartKind.Ring)
                {
                    yield return Amount("ring_glow", () => PartRingGlow, v => PartRingGlow = v, 6);
                    yield return new("trail", () => PartTrail, on => PartTrail = on, Can: () => PartHasArc);
                }
                if (kind is ScenePartKind.Sprite or ScenePartKind.Particles) yield return Amount("bloom", () => PartBloom, v => PartBloom = v, 100);
                if (kind is ScenePartKind.Light or ScenePartKind.Halo) yield return new("breathe", () => PartPulses, on => PartPulses = on);
                if (kind is not (ScenePartKind.Ring or ScenePartKind.Particles)) yield return new("sway", () => PartSways, on => PartSways = on);
                if (kind is ScenePartKind.Model or ScenePartKind.Ring) yield return new("light", () => PartGlowsItself, on => PartGlowsItself = on);
                foreach (AddOn e in PartPropAddOns(kind)) yield return e;
                break;
        }
    }

    // ---------------------------------------------------------------- 背景图片

    private IEnumerable<ElementField> BackgroundFields()
    {
        yield return Switch("启用装饰", () => DecorationsEnabled, v => DecorationsEnabled = v, () => CanChangeTheme, "关闭后图片和参数都会保留。");
        yield return new()
        {
            Title = "图片", Kind = ElementFieldKind.Buttons, Note = () => HasBackground ? BackgroundInfo : "未设置",
            Buttons = new[]
            {
                new ElementButton("选择图片", () => _ = PickBackgroundAsync(), () => DecorationEditable),
                new ElementButton("移除", () => _ = ClearBackgroundAsync(), () => DecorationEditable && HasBackground),
            },
        };
        ElementField[] own = new[]
        {
            Numbered("填充模式", () => BackgroundFitIndex, v => BackgroundFitIndex = v, "按高度适应", "填充", "适应", "平铺"),
            When(Numbered("对齐", () => BackgroundAlignIndex, v => BackgroundAlignIndex = v, "左对齐", "居中", "右对齐"), () => ShowBackgroundAlign),
            When(Numbered("宽度不足时", () => BackgroundRepeatIndex, v => BackgroundRepeatIndex = v, "显示背景色", "重复平铺"), () => ShowBackgroundAlign),
            Fine(When(Switch("还原像素画", () => BackgroundRestorePixels, v => BackgroundRestorePixels = v), () => HasBackgroundSource)),
        }.Concat(In(EffectSection, EffectGroup("scroll", Always("滚动速度", 2, 80, 1, "px/s", () => BackgroundScrollSpeed, v => BackgroundScrollSpeed = v))
            .Concat(EffectGroup("overlay",
                new ElementField { Title = "叠加颜色", Kind = ElementFieldKind.Color, Get = () => BackgroundMaskColor, Set = v => SetColor("background_mask_color", (string)v) },
                Always("叠加不透明度", 0, 95, 5, "%", () => BackgroundMaskPercent, v => BackgroundMaskPercent = v))))).ToArray();
        foreach (ElementField f in own)
        {
            f.Enabled = () => DecorationEditable && HasBackground;
            yield return When(f, () => HasBackground);
        }

        static ElementField Numbered(string title, Func<int> get, Action<int> set, params string[] names) =>
            Pick(title, () => get().ToString(), v => set(int.Parse(v)), names.Select((n, i) => (n, i.ToString())).ToArray());
    }

    private async Task PickBackgroundAsync()
    {
        try
        {
            if (PickImage != null && await PickImage() is string path) await ImportBackgroundAsync(path);
        }
        catch (Exception ex)
        {
            System.Diagnostics.Trace.TraceError($"导入背景图片失败：{ex}");
            ReportError("图片没有导入", ex.Message);
        }
    }
}
