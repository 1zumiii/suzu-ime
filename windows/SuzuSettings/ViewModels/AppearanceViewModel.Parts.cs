using System.Text.Json.Nodes;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>
/// 部件的通用属性：挂在哪、选中时的样子、动作、路线、伸缩，以及贴图、底板花样和像素化。范围、默认值和文字与 Mac 的 StudioInspector+Parts.swift 相同。
/// </summary>
public sealed partial class AppearanceViewModel
{
    private JsonNode? Prop(params string[] path) => PartKind == ScenePartKind.None ? null : _scene?.Prop(SelectedPart, path);

    private double PropNumber(string[] path, double fallback) => SceneDocument.NumberOf(Prop(path)) ?? fallback;
    private string PropText(string[] path, string fallback) => SceneDocument.TextOf(Prop(path)) ?? fallback;
    private bool PropFlag(string[] path, bool fallback) => SceneDocument.FlagOf(Prop(path)) ?? fallback;

    /// <summary>数组里的一个数；个数不对时按默认的算，和引擎一样。</summary>
    private double PropItem(string[] path, int index, double[] defaults) =>
        Prop(path) is JsonArray a && a.Count == defaults.Length ? SceneDocument.NumberOf(a[index]) ?? defaults[index] : defaults[index];

    private void SetProp(string[] path, JsonNode? value)
    {
        if (!SceneEditable) return;
        if (InState(path)) SetInState(path, value);
        else SetPart(false, (s, p) => s.SetProp(p, path, value));
    }

    private void SetPropItem(string[] path, int index, double value, double[] defaults)
    {
        if (!SceneEditable) return;
        if (!InState(path))
        {
            SetPart(false, (s, p) => s.SetProp(p, path, index, value, defaults));
            return;
        }
        double[] list = defaults.Select((_, i) => i == index ? value : PropItem(path, i, defaults)).ToArray();
        SetInState(path, new JsonArray(list.Select(v => (JsonNode)v).ToArray()));
    }

    /// <summary>挂在哪：panel、selected、item、pager、header。</summary>
    public string PartAnchor
    {
        get => _scene?.String(SelectedPart, "anchor", "panel") ?? "panel";
        set => SetPart(string.IsNullOrEmpty(value) || value == PartAnchor, (s, p) => s.SetString(p, "anchor", value), shared: true);
    }

    // ---------------------------------------------------------------- 试看

    /// <summary>画布下一帧当作发生了这件事：0 出现，1 换选，2 翻页，3 打字。</summary>
    public event Action<int>? ActionPlayed;
    public void PlayAction(int action) => ActionPlayed?.Invoke(action);

    // ---------------------------------------------------------------- 贴图

    public int SpriteFrames => Math.Max(1, (Prop("frames") as JsonArray)?.Count ?? 1);

    /// <summary>导入图片或动图，放进场景成为一个新的贴图。</summary>
    public async Task ImportSpriteAsync(string path)
    {
        if (!CanAdd(ScenePartKind.Sprite) || await ReadSpriteAsync(path) is not { } art) return;
        string name = Path.GetFileNameWithoutExtension(path).Trim();
        AddPart(ScenePartKind.Sprite, s =>
        {
            ScenePartId added = s.Add(ScenePartKind.Sprite);
            if (added.Kind != ScenePartKind.Sprite) return added;
            art.Replace(s, added);
            if (name.Length > 0) s.SetString(added, "name", name.Length > 40 ? name[..40] : name);
            return added;
        });
    }

    /// <summary>选中的贴图换一张画面。</summary>
    public async Task ReplaceSpriteAsync(string path)
    {
        if (PartKind != ScenePartKind.Sprite || !SceneEditable) return;
        ScenePartId part = SelectedPart;
        if (await ReadSpriteAsync(path) is not { } art || PartKind != ScenePartKind.Sprite || SelectedPart != part) return;
        SetPart(false, (s, p) => art.Replace(s, p));
    }

    private async Task<SpriteArt?> ReadSpriteAsync(string path)
    {
        try
        {
            return await Task.Run(() => SpriteArt.Read(path));
        }
        catch (SpriteFailure ex)
        {
            SpriteNotImported(ex.Message);
            return null;
        }
    }

    private void SpriteNotImported(string why) => Feedback.Show(FeedbackSeverity.Error, "贴图没有导入", why);

    private async void PickInto(Func<string, Task> use)
    {
        try
        {
            if (PickImage != null && await PickImage() is string path) await use(path);
        }
        catch (Exception ex)
        {
            System.Diagnostics.Trace.TraceError($"导入贴图失败：{ex}");
            SpriteNotImported(ex.Message);
        }
    }

    // ---------------------------------------------------------------- 一行

    /// <summary>单位是 % 时，文件里存的是比例，min、max 也按比例给。path 每次现取：状态机里要看正在编辑哪个状态。</summary>
    private static ElementField Ratio(string title, double min, double max, double step, string unit, Func<double> get, Action<double> set)
    {
        double k = unit == "%" ? 100 : 1;
        double Now() => Math.Round(get() * k, 2);
        return Always(title, min * k, max * k, step, unit, Now, v =>
        {
            if (double.IsFinite(v) && v != Now()) set(Math.Round(Math.Round(v, 2) / k, 6));
        });
    }

    private ElementField PropRow(string title, Func<string[]> path, Func<double> fallback, double min, double max, double step, string unit) =>
        Ratio(title, min, max, step, unit, () => PropNumber(path(), fallback()), v => SetProp(path(), v));

    private ElementField PropRow(string title, string[] path, double fallback, double min, double max, double step, string unit) =>
        PropRow(title, () => path, () => fallback, min, max, step, unit);

    private ElementField ItemRow(string title, Func<string[]> path, int index, double[] defaults, double min, double max, double step, string unit) =>
        Ratio(title, min, max, step, unit, () => PropItem(path(), index, defaults), v => SetPropItem(path(), index, v, defaults));

    private ElementField PropColor(string title, Func<string[]> path) => Tint(title, () => AppearanceHex.Normalize(PropText(path(), "")) is { Length: >= 7 } c ? c[..7] : "#FFFFFF", hex =>
    {
        if (AppearanceHex.Normalize(hex) is { Length: >= 7 } c && !c[..7].Equals(PropText(path(), "#FFFFFF"), StringComparison.OrdinalIgnoreCase)) SetProp(path(), c[..7]);
    });

    private ElementField PropSwitch(string title, Func<string[]> path, bool fallback) => Switch(title, () => PropFlag(path(), fallback), v =>
    {
        if (v != PropFlag(path(), fallback)) SetProp(path(), v);
    });

    private ElementField PropPick(string title, Func<string[]> path, string fallback, params (string, string)[] choices) => Pick(title, () => PropText(path(), fallback), v =>
    {
        if (v != PropText(path(), fallback)) SetProp(path(), v);
    }, choices);

    private ElementField Feel(Func<string[]> path) => PropPick("缓动", path, "smooth", ("平滑", "smooth"), ("回弹", "bounce"), ("快速", "snappy"));

    private static Func<string[]> Under(Func<string[]> path, params string[] more) => () => path().Concat(more).ToArray();
    private static Func<string[]> At(params string[] path) => () => path;

    // ---------------------------------------------------------------- 基础和高级

    private IEnumerable<ElementField> AnchorFields(ScenePartKind kind)
    {
        var where = new List<(string, string)> { ("候选框", "panel"), ("选中项", "selected"), ("拼音行", "header"), ("翻页箭头", "pager") };
        if (kind.PerCandidate()) where.Insert(2, ("每个候选", "item"));
        yield return new()
        {
            Title = "锚点", Kind = ElementFieldKind.Choice, Choices = where, Get = () => PartAnchor, Set = v => PartAnchor = (string)v,
            Buttons = new ElementButton[] { new("水平居中", () => CenterPart(0), CenterAxis: 0), new("垂直居中", () => CenterPart(1), CenterAxis: 1) },
        };
        if (kind.Reacts()) yield return When(PropRow("跟随时长", new[] { "follow" }, 0, 0, 2, 0.01, "s"), () => PartAnchor == "selected");
    }

    // 位置有两种记法：落在锚点范围里的按比例，贴着边、按固定距离离开的按距离。光环只有比例
    private bool PlacedByRatio(int axis) =>
        PartKind == ScenePartKind.Ring || (PartNumber("offset", 0, axis) == 0 && PartNumber("position", 0.5, axis) is > 0 and < 1);

    private double PartPlace(int axis, bool ratio) => ratio ? Math.Round(PartNumber("position", 0.5, axis) * 1000) / 10 : PartNumber("offset", 0, axis);

    /// <summary>联动的部件移动同样多。</summary>
    private void SetPartPlace(int axis, bool ratio, double value)
    {
        string key = ratio ? "position" : "offset";
        double fallback = ratio ? 0.5 : 0, by = (ratio ? value / 100 : value) - PartNumber(key, fallback, axis);
        SetPart(!double.IsFinite(value) || value == PartPlace(axis, ratio),
            (s, p) => s.SetNumber(p, key, axis, Math.Round(s.Number(p, key, fallback, axis) + by, 3), fallback, fallback), shared: true);
    }

    private IEnumerable<ElementField> PlaceFields(ScenePartKind kind)
    {
        bool ring = kind == ScenePartKind.Ring;
        // 粒子沿整条边发射时，横竖的位置由边决定
        bool Free() => kind != ScenePartKind.Particles || PropText(new[] { "from" }, "point") != "edge";
        foreach (int axis in new[] { 0, 1 })
        {
            string name = axis == 0 ? "X" : "Y";
            AxisTone tone = axis == 0 ? AxisTone.X : AxisTone.Y;
            yield return OnAxis("位置", name, tone, When(Always($"{name} 轴位置", ring ? -100 : 1, ring ? 200 : 99, 0.5, "%",
                () => PartPlace(axis, true), v => SetPartPlace(axis, true, v)), () => Free() && PlacedByRatio(axis)));
            if (!ring)
                yield return OnAxis("位置", name, tone, When(Always($"{name} 轴距离", -200, 200, 1, "px",
                    () => PartPlace(axis, false), v => SetPartPlace(axis, false, v)), () => Free() && !PlacedByRatio(axis)));
        }
        yield return OnAxis("位置", "Z", AxisTone.Z, Always("Z 轴位置", -200, 200, 1, "px", () => PartDepth, v => PartDepth = v));
    }

    private ElementField WhenField() => PropPick("显示时机", At("when"), "always", ("始终", "always"), ("横排", "horizontal"), ("竖排", "vertical"));

    private IEnumerable<ElementField> SpriteFields()
    {
        yield return PropRow("像素大小", new[] { "unit" }, 2, 0.25, 20, 0.25, "px");
        yield return Always("不透明度", 0, 100, 1, "%", () => PartOpacity, v => PartOpacity = v);
        yield return When(PropRow("播放速度", new[] { "fps" }, 0, 0, 30, 0.5, "帧/秒"), () => SpriteFrames > 1);
        yield return Act("", new ElementButton("更换图片…", () => PickInto(ReplaceSpriteAsync)));
    }

    private IEnumerable<ElementField> ModelShapeFields() =>
        ShapeFields(At(), ScenePartKind.Model).Prepend(PropRow("透视", new[] { "perspective" }, 0, 0, 1, 1, "%"));

    /// <summary>压扁拉长与弯曲，平时的形状和动作共用。贴图只有横竖两个方向。</summary>
    private IEnumerable<ElementField> ShapeFields(Func<string[]> path, ScenePartKind kind)
    {
        double[] whole = { 1, 1, 1 }, none = { 0, 0 };
        if (kind.Shaped())
        {
            yield return OnAxis("各方向缩放", "宽", AxisTone.X, ItemRow("宽度缩放", Under(path, "squash"), 0, whole, 0.05, 3, 5, "%"));
            yield return OnAxis("各方向缩放", "高", AxisTone.Y, ItemRow("高度缩放", Under(path, "squash"), 1, whole, 0.05, 3, 5, "%"));
        }
        if (kind != ScenePartKind.Model) yield break;
        yield return OnAxis("各方向缩放", "厚", AxisTone.Z, ItemRow("厚度缩放", Under(path, "squash"), 2, whole, 0.05, 3, 5, "%"));
        yield return OnAxis("弯曲", "前", AxisTone.X, ItemRow("前后弯曲", Under(path, "bend"), 0, none, -180, 180, 1, "°"));
        yield return OnAxis("弯曲", "侧", AxisTone.Y, ItemRow("左右弯曲", Under(path, "bend"), 1, none, -180, 180, 1, "°"));
    }

    // ---------------------------------------------------------------- 效果

    private IEnumerable<AddOn> PartPropAddOns(ScenePartKind kind)
    {
        if (!kind.Reacts()) yield break;
        bool light = kind == ScenePartKind.Light;   // 灯光挪一点看不出来，改为闪亮
        AddOn Group(string id, string[] path, Func<JsonObject> start) => new(id, () => Prop(path) != null, on => SetProp(path, on ? start() : null));
        yield return Group("selected_look", new[] { "selected" }, () => new() { ["scale"] = 1.15, ["bright"] = 1.4 })
            with { On = () => PartAnchor == "item" && Prop("selected") != null, Can = () => PartAnchor == "item" };
        yield return Group("on_appear", new[] { "on", "appear" }, () => new() { ["move"] = new JsonArray(0.0, 8.0), ["opacity"] = 0.0, ["fall"] = 0.25 });
        yield return Group("on_select", new[] { "on", "select" }, () => light ? new() { ["bright"] = 2.0 } : new() { ["move"] = new JsonArray(0.0, -4.0) });
        yield return Group("on_page", new[] { "on", "page" }, () => light ? new() { ["bright"] = 1.5 } : new() { ["scale"] = 1.2 });
        yield return new("states", () => Prop("states") != null, SetStates);
        if (kind is not (ScenePartKind.Model or ScenePartKind.Sprite)) yield break;
        yield return Group("route", new[] { "route" }, () => new() { ["along"] = "top" });
        yield return Group("stretch", new[] { "stretch" }, () => new() { ["axis"] = "x" });
    }

    private IEnumerable<ElementField> PartPropEffects(ScenePartKind kind)
    {
        if (!kind.Reacts()) return Array.Empty<ElementField>();
        IEnumerable<ElementField> all = EffectGroup("selected_look", PoseFields(At("selected"), kind)
            .Append(PropRow("过渡时长", new[] { "ease" }, 0.12, 0, 2, 0.01, "s"))
            .Concat(PoseDetails(At("selected"), kind)).ToArray());
        foreach (string id in new[] { "appear", "select", "page" }) all = all.Concat(EffectGroup("on_" + id, ActionFields(id, kind).ToArray()));
        all = all.Concat(EffectGroup("states", StateFields(kind).ToArray()));
        return kind is not (ScenePartKind.Model or ScenePartKind.Sprite) ? all : all.Concat(EffectGroup("route", RouteFields().ToArray())).Concat(EffectGroup("stretch", StretchFields().ToArray()));
    }

    private IEnumerable<ElementField> ActionFields(string id, ScenePartKind kind)
    {
        Func<string[]> path = At("on", id);
        bool appear = id == "appear";
        foreach (ElementField f in PoseFields(path, kind)) yield return f;
        if (!appear) yield return PropRow("进入时长", Under(path, "rise"), () => 0.1, 0, 2, 0.01, "s");
        yield return PropRow(appear ? "时长" : "恢复时长", Under(path, "fall"), () => 0.25, 0.01, 3, 0.01, "s");
        yield return Feel(Under(path, "feel"));
        if (!appear) yield return PropSwitch("反向切换时镜像", Under(path, "directional"), false);
        yield return Fine(PropRow("延迟", Under(path, "delay"), () => 0, 0, 2, 0.01, "s"));
        yield return Fine(When(PropRow("依次延迟", Under(path, "stagger"), () => 0, 0, 0.5, 0.01, "s"), () => PartAnchor == "item"));
        foreach (ElementField f in PoseDetails(path, kind)) yield return f;
    }

    /// <summary>样子里常用的几项，动作、选中和状态共用。</summary>
    private IEnumerable<ElementField> PoseFields(Func<string[]> path, ScenePartKind kind)
    {
        double[] move = { 0, 0 }, turn = { 0, 0, 0 };
        yield return OnAxis("位移", "X", AxisTone.X, ItemRow("X 轴位移", Under(path, "move"), 0, move, -100, 100, 0.5, "px"));
        yield return OnAxis("位移", "Y", AxisTone.Y, ItemRow("Y 轴位移", Under(path, "move"), 1, move, -100, 100, 0.5, "px"));
        yield return PropRow("缩放", Under(path, "scale"), () => 1, 0, 3, 5, "%");
        ElementField roll = ItemRow("Z 轴旋转", Under(path, "turn"), 2, turn, -360, 360, 1, "°");
        if (kind == ScenePartKind.Model)
        {
            yield return OnAxis("旋转", "X", AxisTone.X, ItemRow("X 轴旋转", Under(path, "turn"), 0, turn, -360, 360, 1, "°"));
            yield return OnAxis("旋转", "Y", AxisTone.Y, ItemRow("Y 轴旋转", Under(path, "turn"), 1, turn, -360, 360, 1, "°"));
            OnAxis("旋转", "Z", AxisTone.Z, roll);
        }
        if (kind.Shaped()) yield return roll;
        yield return PropRow("亮度", Under(path, "bright"), () => 1, 0, 4, 5, "%");
    }

    private IEnumerable<ElementField> PoseDetails(Func<string[]> path, ScenePartKind kind) => ShapeFields(path, kind).Concat(new[]
    {
        PropRow("不透明度", Under(path, "opacity"), () => 1, 0, 1, 1, "%"),
        PropColor("染色", Under(path, "tint")),
        PropRow("发光强度", Under(path, "glow", "intensity"), () => 0, 0, 5, 5, "%"),
        When(PropColor("发光颜色", Under(path, "glow", "color")), () => PropNumber(Under(path, "glow", "intensity")(), 0) > 0),
    }).Select(f => Fine(f));

    private IEnumerable<ElementField> RouteFields()
    {
        string[] period = { "route", "period" };
        yield return PropPick("路线", At("route", "along"), "top", ("上边", "top"), ("下边", "bottom"), ("左边", "left"), ("右边", "right"), ("环绕", "around"));
        yield return Ratio("周期（0 为静止）", 0, 60, 0.5, "s", () => PropNumber(period, 6), v => SetProp(period, v > 0 ? Math.Max(v, 0.5) : 0));
        yield return PropSwitch("往返", At("route", "back"), true);
        yield return PropSwitch("返回时翻转", At("route", "flip"), false);
        yield return Fine(PropRow("端点边距", new[] { "route", "inset" }, 0, -100, 200, 1, "px"));
        yield return Fine(PropRow("起始位置", new[] { "route", "start" }, 0, 0, 1, 1, "%"));
    }

    private IEnumerable<ElementField> StretchFields()
    {
        string Axis() => PropText(new[] { "stretch", "axis" }, "x");
        bool Wide() => Axis() != "y";
        bool Tall() => Axis() != "x";
        Func<string[]> pad = At("stretch", "pad"), fit = At("stretch", "fit");
        double[] none = { 0, 0 }, full = { 1, 1 };
        yield return PropPick("方向", At("stretch", "axis"), "x", ("水平", "x"), ("垂直", "y"), ("双向", "both"));
        yield return PropPick("中段", At("stretch", "middle"), "stretch", ("拉伸", "stretch"), ("重复", "repeat"));
        yield return When(ItemRow("宽度增减", pad, 0, none, -100, 200, 1, "px"), Wide);
        yield return When(ItemRow("高度增减", pad, 1, none, -100, 200, 1, "px"), Tall);
        yield return Fine(When(ItemRow("宽度比例", fit, 0, full, 0, 4, 5, "%"), Wide));
        yield return Fine(When(CutRow("中段左边界", "cut_x", 0), Wide));
        yield return Fine(When(CutRow("中段右边界", "cut_x", 1), Wide));
        yield return Fine(When(ItemRow("高度比例", fit, 1, full, 0, 4, 5, "%"), Tall));
        yield return Fine(When(CutRow("中段上边界", "cut_y", 0), Tall));
        yield return Fine(When(CutRow("中段下边界", "cut_y", 1), Tall));
    }

    /// <summary>中段的一头，拖过另一头时推着它一起走。</summary>
    private ElementField CutRow(string title, string key, int index)
    {
        string[] path = { "stretch", key };
        double[] middle = { 0.4, 0.6 };
        return Ratio(title, 0, 1, 1, "%", () => PropItem(path, index, middle), v =>
        {
            double other = PropItem(path, 1 - index, middle);
            if (index == 0 ? v <= other : v >= other) SetPropItem(path, index, v, middle);
            else SetProp(path, new JsonArray(v, v));
            OnPropertyChanged(nameof(ElementFields));   // 另一头的滑块也要跟着动
        });
    }

    // ---------------------------------------------------------------- 底板花样与像素化

    private double SurfaceNumber(string group, string key, double fallback) =>
        SceneDocument.NumberOf(HasMaterial ? _scene!.SlotProp(MaterialSlot, "surface", group, key) : null) ?? fallback;

    private void SetSurface(string group, string key, JsonNode value) => SetShape(false, (s, slot) => s.SetSlotProp(slot, new[] { "surface", group, key }, value));

    private ElementField SurfaceRow(string title, string group, string key, double fallback, double min, double max, double step, string unit) =>
        Ratio(title, min, max, step, unit, () => SurfaceNumber(group, key, fallback), v => SetSurface(group, key, v));

    private ElementField SurfaceTint(string group, string fallback)
    {
        string Now() => AppearanceHex.Normalize(SceneDocument.TextOf(HasMaterial ? _scene!.SlotProp(MaterialSlot, "surface", group, "color") : null) ?? "") is { Length: >= 7 } c ? c[..7] : fallback;
        return Tint("颜色", Now, hex =>
        {
            if (AppearanceHex.Normalize(hex) is { Length: >= 7 } c && !c[..7].Equals(Now(), StringComparison.OrdinalIgnoreCase)) SetSurface(group, "color", c[..7]);
        });
    }

    private IEnumerable<ElementField> PatternFields() =>
        EffectGroup("scanlines",
            SurfaceRow("强度", "lines", "strength", 0.2, 0, 1, 1, "%"),
            SurfaceRow("间距", "lines", "spacing", 3, 1, 40, 0.5, "px"),
            SurfaceRow("线宽", "lines", "width", 1, 0.25, 20, 0.25, "px"),
            SurfaceRow("移动速度", "lines", "speed", 0, -200, 200, 1, "px/s"),
            SurfaceTint("lines", "#000000"))
        .Concat(EffectGroup("noise",
            SurfaceRow("强度", "noise", "strength", 0.1, 0, 1, 1, "%"),
            SurfaceRow("颗粒大小", "noise", "size", 1, 0.5, 10, 0.5, "px"),
            SurfaceRow("刷新频率", "noise", "rate", 0, 0, 30, 1, "Hz")))
        .Concat(EffectGroup("sweep",
            SurfaceRow("强度", "sweep", "strength", 0.25, 0, 1, 1, "%"),
            SurfaceRow("宽度", "sweep", "width", 0.2, 0.02, 2, 1, "%"),
            SurfaceRow("角度", "sweep", "angle", 0, -180, 180, 5, "°"),
            Ratio("周期（0 为静止）", 0, 60, 0.5, "s", () => SurfaceNumber("sweep", "period", 0), v => SetSurface("sweep", "period", v > 0 ? Math.Max(v, 0.5) : 0)),
            When(SurfaceRow("位置", "sweep", "at", 0.5, 0, 1, 1, "%"), () => SurfaceNumber("sweep", "period", 0) == 0),
            SurfaceTint("sweep", "#FFFFFF")));

    /// <summary>整个画面按大格子画，像老游戏。</summary>
    public bool ScenePixelated
    {
        get => _scene?.SceneProp("pixelate") != null;
        set => SetSurroundings(value == ScenePixelated, s => s.SetSceneProp(new[] { "pixelate" }, value ? new JsonObject { ["cell"] = 2.0, ["levels"] = 8.0 } : null));
    }

    private double PixelNumber(string key, double fallback) => SceneDocument.NumberOf(_scene?.SceneProp("pixelate", key)) ?? fallback;
    private void SetPixel(string key, double value) => SetSurroundings(!ScenePixelated, s => s.SetSceneProp(new[] { "pixelate", key }, value));

    private IEnumerable<ElementField> PixelFields() => EffectGroup("pixelate",
        Ratio("像素大小", 0.5, 12, 0.25, "px", () => PixelNumber("cell", 2), v => SetPixel("cell", v)),
        Switch("文字像素", () => PixelNumber("text", 0) > 0, v =>
        {
            if (v != PixelNumber("text", 0) > 0) SetPixel("text", v ? 16 : 0);
        }),
        // 小于 8 的是旧写法，引擎按 12 格画
        When(Ratio("每字格数", 8, 32, 1, "", () => PixelNumber("text", 16) is >= 8 and double n ? n : 12, v => SetPixel("text", Math.Round(v))), () => PixelNumber("text", 0) > 0),
        Ratio("明暗级数", 2, 64, 1, "", () => PixelNumber("levels", 8), v => SetPixel("levels", Math.Round(v))));
}
