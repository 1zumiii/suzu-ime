using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>文字的填充、描边和按组跟随的几种效果。</summary>
public sealed partial class AppearanceViewModel
{
    /// <summary>让用户挑一张图片，由页面给出。</summary>
    public Func<Task<string?>>? PickImage { get; set; }

    // ---------------------------------------------------------------- 填充

    private string TextKey(string id) => NodeTable.Find(Node.Id, Node.State, id)!.Key;

    /// <summary>文字现在的颜色，不带透明度。</summary>
    private string TextColorNow => (ElementFields.FirstOrDefault(f => f.Param == "color")?.Get() as string ?? SceneMarkerColor)[..7];

    private void SetTextFill(string kind)
    {
        string ramp = TextKey("fill_ramp");
        if (kind is "linear" or "radial" && T(ramp).Length == 0) SetX(ramp, ColorRamp.Write(new ColorStop[] { new(0, TextColorNow), new(1, Contrast(TextColorNow)) }), save: false);
        SetX(TextKey("fill"), kind);
    }

    /// <summary>与这个颜色分得出来的另一端：深色往亮走，浅色往暗走。</summary>
    private static string Contrast(string hex)
    {
        AppearanceHex.TryParse(hex, out uint c);
        double to = IsDark(hex) ? 255 : 0;
        uint Mix(int shift) => (uint)Math.Round(((c >> shift) & 255) * 0.5 + to * 0.5) << shift;
        return $"#{Mix(16) | Mix(8) | Mix(0):X6}";
    }

    /// <summary>color 是这种文字原来的颜色字段，follows 是它的“跟随”开关。</summary>
    private IEnumerable<ElementField> TextFillFields(ElementField? color, ElementField? follows)
    {
        string fill = TextKey("fill"), ramp = TextKey("fill_ramp"), angle = TextKey("fill_angle"), image = TextKey("fill_image");
        bool Ramp() => T(fill) is "linear" or "radial";
        yield return new()
        {
            Title = "填充", Kind = ElementFieldKind.Choice, Choices = new[] { ("纯色", "solid"), ("线性渐变", "linear"), ("径向渐变", "radial"), ("图片", "image") },
            Get = () => T(fill), Set = v => SetTextFill((string)v), IsSet = () => IsSet(fill), Reset = () => ResetKey(fill),
        };
        if (color != null)
        {
            (ElementField plain, ElementField? opacity) = SplitOpacity(color);
            plain.Param = "color";
            yield return When(plain, () => !Ramp());
            if (follows != null) yield return When(follows, () => !Ramp());
            if (opacity != null) yield return opacity;
        }
        yield return RampField("色标颜色", Ramp, () => ColorRamp.Read(T(ramp)), v => SetX(ramp, ColorRamp.Write(v)));
        yield return When(Always("渐变角度", 0, 360, 5, "°", () => N(angle), v => SetNumber(angle, v)), () => T(fill) == "linear");
        yield return new()
        {
            Title = "图片", Kind = ElementFieldKind.Buttons, Note = () => T(image).Length > 0 ? ImageInfoText(T(image), false) : "还没有选图片。", Available = () => T(fill) == "image",
            Buttons = new[]
            {
                new ElementButton("选择图片", () => _ = ImportFillAsync(image), () => _loaded && !SkinBusy),
            },
        };
    }

    private static ElementField RampField(string title, Func<bool> shown, Func<IReadOnlyList<ColorStop>> get, Action<IReadOnlyList<ColorStop>> set) => new()
    {
        Title = title, Kind = ElementFieldKind.Ramp, Available = shown, Get = () => get(),
        Set = v =>
        {
            if (ColorRamp.Clean((IReadOnlyList<ColorStop>)v) is { Count: > 1 } next && !next.SequenceEqual(get())) set(next);
        },
    };

    /// <summary>带透明度的颜色拆成颜色和不透明度两项；本来就没有透明度的只有颜色。</summary>
    private static (ElementField Color, ElementField? Opacity) SplitOpacity(ElementField f)
    {
        if (f.Opaque) return (f, null);
        string Now() => (string)f.Get();
        var color = new ElementField
        {
            Title = f.Title, Kind = ElementFieldKind.Color, Opaque = true, Follows = f.Follows, IsSet = f.IsSet, Reset = f.Reset,
            Get = () => Now()[..7], Set = v => f.Set(((string)v)[..7] + Now()[7..]),
        };
        return (color, Always("不透明度", 0, 100, 1, "%", () => Opacity(Now()), v => f.Set(WithOpacity(Now(), v))));
    }

    private static double Opacity(string hex) => AppearanceHex.TryParse(hex, out _, out byte a) ? Math.Round(a * 100 / 255.0) : 100;
    private static string WithOpacity(string hex, double percent) => AppearanceHex.Normalize($"{hex[..7]}{(int)Math.Round(percent * 255 / 100):X2}")!;

    public async Task ImportFillAsync(string key)
    {
        try
        {
            if (!_loaded || SkinBusy || PickImage == null || await PickImage() is not string path) return;
            SkinImportResult r = await RunSkinJobAsync(() => _service.ImportSkinAsync(new SkinImportRequest("widget", path, null, false, false)));
            if (!r.Ok)
            {
                ShowSkinError(r.Error);
                return;
            }
            Remember(r);
            string svg = Path.ChangeExtension(r.Image, ".svg");
            // 填充不再处理图片，原图不用留
            await RunSkinJobAsync(async () => await CommitSkinChangeAsync(
                new Dictionary<string, object> { [key] = r.Image }, obsolete: new[] { T(key), r.Source, svg }, created: new[] { r.Image, r.Source, svg }));
            OnPropertyChanged(nameof(ElementChanged));
        }
        catch (Exception ex)
        {
            System.Diagnostics.Trace.TraceError($"导入填充图片失败：{ex}");
            ReportError("图片没有导入", ex.Message);
        }
    }

    // ---------------------------------------------------------------- 整组跟随：描边、投影、内发光、内阴影

    /// <summary>这一组现在用的是谁的值：自己写了颜色就用自己的，否则顺着跟随关系找到写了的那一组。</summary>
    private IReadOnlyList<NodeParam> GroupSource(string group)
    {
        IReadOnlyList<NodeParam> all = EffectParams(group);
        while (!IsSet(ColorOf(all).Key) && NodeTable.Find(ColorOf(all).Follow) != null) all = all.Select(p => NodeTable.Find(p.Follow)!).ToList();
        return all;
    }

    private static NodeParam ColorOf(IReadOnlyList<NodeParam> group) => group.First(p => p.IsColor);

    private static bool GroupFollows(IReadOnlyList<NodeParam> group) => NodeTable.Find(ColorOf(group).Follow) != null;

    private string GroupKey(string group, string id) => GroupSource(group).First(p => p.Id == $"{group}_{id}").Key;

    private bool GroupOn(string group) => T(ColorOf(GroupSource(group)).Key) is not ("" or "none");

    private string GroupColor(string group) => GroupOn(group) ? T(GroupKey(group, "color")) : group switch
    {
        "outline" => IsDark(TextColorNow) ? "#FFFFFF" : "#000000",
        "inner_glow" => Contrast(TextColorNow),
        _ => "#00000099",
    };

    /// <summary>改这一组的几项。还在跟随时先把跟随来的整组抄过来，没改的看上去不变。</summary>
    private void SetGroup(string group, params (string Id, object Value)[] values)
    {
        IReadOnlyList<NodeParam> own = EffectParams(group), from = GroupSource(group);
        string color = GroupColor(group);
        bool changed = false;
        if (T(ColorOf(own).Key) is "" or "none")
        {
            for (int i = 0; i < own.Count; i++) changed |= SetX(own[i].Key, own[i].IsColor ? color : X(from[i].Key), save: false);
        }
        foreach (var (id, value) in values) changed |= SetX(own.First(p => p.Id == $"{group}_{id}").Key, value, save: false);
        if (!changed) return;
        ScheduleSave();
        OnPropertyChanged(nameof(ElementChanged));
    }

    private ElementField GroupSlider(string group, string id, string title, Func<double>? now = null, Action<double>? set = null)
    {
        NodeParam p = EffectParams(group).First(x => x.Id == $"{group}_{id}");
        double k = p.Unit == "%" ? 100 : 1;
        return Always(title, p.Minimum * k, p.Maximum * k, p.Step * k, p.Unit == "pt" ? "px" : p.Unit, now ?? (() => Math.Round(N(GroupKey(group, id)) * k, 2)), v =>
        {
            if (double.IsNaN(v)) return;
            if (set != null) set(v);
            else SetGroup(group, (id, Math.Round(v / k, 4)));
        });
    }

    /// <summary>打开取色器时会回填当前值，没变的不算改。</summary>
    private void SetGroupColor(string group, string hex, Action<string> set)
    {
        if (AppearanceHex.Normalize(hex) is not { } c) return;
        c = AppearanceHex.Normalize(c[..7] + GroupColor(group)[7..])!;
        if (c != GroupColor(group)) set(c);
    }

    // ---------------------------------------------------------------- 描边

    private double StrokeWidth => GroupOn("outline") ? N(GroupKey("outline", "width")) : 0;
    private IReadOnlyList<ColorStop> StrokeRamp => GroupOn("outline") ? ColorRamp.Read(T(GroupKey("outline", "ramp"))) : Array.Empty<ColorStop>();

    /// <summary>没有描边时改颜色，顺带给它一个宽度，不然看不出变化。</summary>
    private void SetStroke(string id, object value)
    {
        if (StrokeWidth > 0) SetGroup("outline", (id, value));
        else SetGroup("outline", ("width", 1.0), (id, value));
    }

    private IEnumerable<ElementField> TextStrokeFields()
    {
        bool Ramp() => StrokeRamp.Count > 1;
        IReadOnlyList<NodeParam> own = EffectParams("outline");
        yield return new()
        {
            Title = "描边宽度", Minimum = 0, Maximum = own.First(p => p.Id == "outline_width").Maximum, Step = 0.25, Follows = GroupFollows(own),
            Get = () => StrokeWidth, Set = v => { if ((double)v != StrokeWidth) SetGroup("outline", ("width", v)); },
            IsSet = () => own.Any(p => IsSet(p.Key)), Reset = () => ClearEffect("outline", off: false),
        };
        yield return FirstColor("颜色", Ramp, () => GroupColor("outline")[..7], v => SetGroupColor("outline", v, c => SetStroke("color", c)),
            () => StrokeRamp, v => SetStroke("ramp", ColorRamp.Write(v)));
        yield return Always("不透明度", 0, 100, 1, "%", () => Opacity(GroupColor("outline")), v => SetStroke("color", WithOpacity(GroupColor("outline"), v)));
        yield return Fine(Segments(Pick("描边位置", () => T(GroupKey("outline", "position")), v => SetStroke("position", v), ("外部", "outside"), ("居中", "center"), ("内部", "inside"))));
        yield return Fine(Segments(Pick("填充", () => Ramp() ? "ramp" : "solid", v =>
        {
            string from = GroupColor("outline")[..7];
            SetStroke("ramp", v == "ramp" ? ColorRamp.Write(new ColorStop[] { new(0, from), new(1, Contrast(from)) }) : "");
        }, ("纯色", "solid"), ("渐变", "ramp"))));
        yield return Fine(RampField("色标颜色", Ramp, () => StrokeRamp, v => SetStroke("ramp", ColorRamp.Write(v))));
        yield return Fine(When(GroupSlider("outline", "angle", "渐变角度"), Ramp));
    }

    /// <summary>描边的颜色一直能改：纯色时就是它，渐变时改的是第一个色标。</summary>
    private static ElementField FirstColor(string title, Func<bool> ramp, Func<string> get, Action<string> set, Func<IReadOnlyList<ColorStop>> stops, Action<IReadOnlyList<ColorStop>> setStops) => new()
    {
        Title = title, TitleNow = () => ramp() ? "起始颜色" : title, Kind = ElementFieldKind.Color, Opaque = true,
        Get = () => ramp() ? stops()[0].Hex[..7] : get(),
        Set = v =>
        {
            if (!ramp()) set((string)v);
            else if (AppearanceHex.Normalize((string)v) is { Length: >= 7 } c && !c[..7].Equals(stops()[0].Hex[..7], StringComparison.OrdinalIgnoreCase))
                setStops(stops().Select((s, i) => i == 0 ? s with { Hex = c[..7] } : s).ToList());
        },
    };

    // ---------------------------------------------------------------- “＋”里的几种

    private IEnumerable<ElementField> GroupEffectFields(string group)
    {
        yield return Tint("颜色", () => GroupColor(group)[..7], v => SetGroupColor(group, v, c => SetGroup(group, ("color", c))));
        if (group == "inner_glow")
        {
            yield return GroupSlider(group, "size", "大小");
            yield return GroupSlider(group, "strength", "强度");
            yield break;
        }
        yield return Always("不透明度", 0, 100, 1, "%", () => Opacity(GroupColor(group)), v => SetGroup(group, ("color", WithOpacity(GroupColor(group), v))));
        yield return Shift("X", GroupSlider(group, "x", "X 轴偏移"));
        yield return Shift("Y", GroupSlider(group, "y", "Y 轴偏移"));
        yield return GroupSlider(group, "blur", "模糊");
    }
}
