using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>边框的种类：线条、实体、贴图，或者没有。</summary>
public enum BorderKind { Line, Solid, Image, None }

/// <summary>底板和边框：用哪一种边框、有哪些效果，以及它们在属性栏里的各项。规则与 Mac 的 SceneStudio 相同。</summary>
public sealed partial class AppearanceViewModel
{
    // ---------------------------------------------------------------- 边框

    /// <summary>属性栏里正在看哪一种边框。</summary>
    [ObservableProperty]
    private BorderKind _border;

    partial void OnBorderChanged(BorderKind value)
    {
        OnPropertyChanged(nameof(ElementFields));
        NotifyMaterial();
    }

    /// <summary>现在用的是哪一种边框。</summary>
    public BorderKind BorderInUse => SceneActive && HasBoard(SceneDocument.Base) ? BorderKind.Solid
        : DecorationsEnabled && (IsFramePieces ? PieceCount > 0 : HasFrameImage) ? BorderKind.Image : HasLine ? BorderKind.Line : BorderKind.None;

    /// <summary>候选框的描边看得见。</summary>
    private bool HasLine => !SceneActive ? PanelStroke.Segmented || BorderPerSide ? PanelStroke.WidthOf(StrokeModel.All) > 0 : BorderWidth > 0
        : _scene is { } s && s.OutlineColors(SceneDocument.Panel) != null && s.OutlineNumber(SceneDocument.Panel, "opacity", 1) > 0 &&
          (s.OutlineParts(SceneDocument.Panel) is { Segmented: true } p ? p.Sides.Concat(p.Corners).Max() : s.OutlineNumber(SceneDocument.Panel, "width", 1)) > 0;

    /// <summary>选“无”去掉正在用的边框；没有边框时选“线条”就画一条。实体和贴图还要在下面启用、挑图片。</summary>
    private void PickBorder(BorderKind kind)
    {
        BorderKind now = BorderInUse;
        ShowBorder(kind);
        if (kind == BorderKind.None) RemoveBorder();
        else if (kind == BorderKind.Line && now == BorderKind.None) AddLine();
    }

    private void ShowBorder(BorderKind kind)
    {
        SelectedElement = kind == BorderKind.Image ? CanvasElement.Frame : CanvasElement.Base;
        Border = kind;
    }

    /// <summary>看着“无”时撤销或换了主题，边框又有了：换到那一种。</summary>
    private void SyncBorder()
    {
        if (SelectedElement == CanvasElement.Base && Border == BorderKind.None && BorderInUse is not BorderKind.None and var kind) ShowBorder(kind);
    }

    private void RemoveBorder()
    {
        if (SceneActive)
        {
            if (SceneEditable && (HasLine || HasBoard(SceneDocument.Base)))
            {
                EditScene(s =>
                {
                    if (s.HasSlot(SceneDocument.Base)) s.SetSlot(SceneDocument.Base, false);
                    if (s.OutlineColors(SceneDocument.Panel) != null) s.SetOutlineWidth(SceneDocument.Panel, 0);   // 颜色留着，再选“线条”时还是它
                });
                NotifyMaterial();
            }
        }
        else if (HasLine)
        {
            SetAll(Enumerable.Range(0, 4).SelectMany(i => new[] { StrokeKey("border", "sides", i), StrokeKey("border", "corners", i) })
                .Append("border_width").Select(k => new KeyValuePair<string, object>(k, 0.0)));
        }
        if (BorderInUse == BorderKind.Image) DropFrameImages();
    }

    private void AddLine()
    {
        if (!SceneActive)
        {
            PanelStroke.Whole();
            BorderWidth = 1;
        }
        else if (SceneEditable && _scene!.HasSlot(SceneDocument.Panel))
        {
            EditScene(s =>
            {
                s.SetOutlineWidth(SceneDocument.Panel, 1);
                if (s.OutlineNumber(SceneDocument.Panel, "opacity", 1) <= 0) s.SetOutlineNumber(SceneDocument.Panel, "opacity", 1);
            });
            NotifyMaterial();
        }
    }

    private void SetFrame(bool same, Action<SceneDocument> change)
    {
        if (same || !SceneEditable || !HasBoard(SceneDocument.Base)) return;
        EditScene(change);
        NotifyMaterial();
    }

    /// <summary>实体边框一条边的粗细：上、右、下、左。</summary>
    public double FrameSide(int index) => _scene?.FrameSide(index) ?? 0;
    public void SetFrameSide(int index, double value) =>
        SetFrame(double.IsNaN(value) || value == FrameSide(index), s => s.SetFrameSide(index, value));

    /// <summary>四边一样粗。</summary>
    private void SetFrameSides(double value) => SetFrame(double.IsNaN(value) || Enumerable.Range(0, 4).All(i => value == FrameSide(i)), s =>
    {
        for (int i = 0; i < 4; i++) s.SetFrameSide(i, value);
    });

    /// <summary>实体边框画在边的哪一侧：inside、center、outside。</summary>
    public string FrameAlign
    {
        get => _scene?.FrameAlign ?? "inside";
        set => SetFrame(value == FrameAlign, s => s.SetFrameAlign(value));
    }

    /// <summary>外侧占粗细的几成。</summary>
    private double FrameOutside => FrameAlign switch { "outside" => 1, "center" => 0.5, _ => 0 };

    /// <summary>边框外沿的圆角或切角。没设时显示自动算出来的。</summary>
    public double FrameCorner
    {
        get => Math.Min(_scene?.FrameCorner ?? Math.Min(CornerRadius, Enumerable.Range(0, 4).Max(FrameSide) / 2), FrameCornerMost);
        set => SetFrame(double.IsNaN(value) || value == FrameCorner, s => s.SetFrameCorner(value));
    }

    /// <summary>最大到边框高度的一半；四边都没有粗细时为 0。</summary>
    public double FrameCornerMost
    {
        get
        {
            double Own(string key) => IsSet(key) ? N(key) : PanelPaddingY;
            double height = Math.Max(ItemHeight, N("highlight_height")) + Own("panel_padding_top") + Own("panel_padding_bottom") + (FrameSide(0) + FrameSide(2)) * FrameOutside;
            return Enumerable.Range(0, 4).All(i => FrameSide(i) == 0) ? 0 : Math.Min(40, Math.Round(height) / 2);
        }
    }

    /// <summary>
    /// 实体边框在画布上占的地方，用来点选。包住箭头的那一段里箭头可以单独点到，所以只算到设定的粗细。
    /// </summary>
    public IEnumerable<CanvasRegion> FrameBars(CanvasPanel box)
    {
        if (!SceneActive || !HasBoard(SceneDocument.Base)) yield break;
        double k = FrameOutside, s = box.Scale;
        double[] outer = Enumerable.Range(0, 4).Select(i => FrameSide(i) * k * s).ToArray();
        double[] inner = Enumerable.Range(0, 4).Select(i => Math.Min(FrameSide(i) * (1 - k) * s, box.H / 4)).ToArray();
        double x = box.X - outer[3], y = box.Y - outer[0], w = box.W + outer[1] + outer[3], h = box.H + outer[0] + outer[2];
        CanvasRegion[] bars =
        {
            new(CanvasElement.Base, x, y, w, outer[0] + inner[0]), new(CanvasElement.Base, box.X + box.W - inner[1], y, outer[1] + inner[1], h),
            new(CanvasElement.Base, x, box.Y + box.H - inner[2], w, outer[2] + inner[2]), new(CanvasElement.Base, x, y, outer[3] + inner[3], h),
        };
        foreach (CanvasRegion bar in bars) if (bar.W > 0 && bar.H > 0) yield return bar;
    }

    /// <summary>用边框的材质填满候选之间的缝。</summary>
    public bool FrameFills
    {
        get => _scene?.FrameFills == true;
        set => SetFrame(value == FrameFills, s => s.SetFrameFills(value));
    }

    /// <summary>右边框加宽，把翻页箭头包进去。</summary>
    public bool FrameHoldsPager
    {
        get => _scene?.FrameHoldsPager == true;
        set => SetFrame(value == FrameHoldsPager, s => s.SetFrameHoldsPager(value));
    }

    /// <summary>每个候选都有底板。</summary>
    private bool EveryCandidateHasCard => (_scene is { Template.Length: > 0 } s ? s.Template : T("render_template")) == CardGrid;

    // ---------------------------------------------------------------- 效果

    private static readonly string[] SurfaceEffects = { "glow", "texture", "reflect", "outline", "shadow", "scanlines", "noise", "sweep", "glass", "lift" };

    /// <summary>选中的底板可以有的效果。场景里的渐变是“填充”的一种，不在这里。背景的描边归在“边框”里；没有场景时只有画得出来的几种。</summary>
    private IReadOnlyList<string> BoxEffects
    {
        get
        {
            bool panel = SelectedElement == CanvasElement.Panel;
            if (AddOns.Count > 0 && !panel) return AddOnsEditable ? AddOns.Where(e => e.Can?.Invoke() != false).Select(e => e.Id).ToList() : Array.Empty<string>();
            if (!SceneActive) return panel ? new[] { "gradient", "sheen", "shadow" } : SelectedElement == CanvasElement.Highlight ? new[] { "gradient", "outline", "shadow" } : Array.Empty<string>();
            if (!HasMaterial || !SceneEditable || (SelectedElement == CanvasElement.Base && Border != BorderKind.Solid)) return Array.Empty<string>();
            return SurfaceEffects.Where(e => !(panel && e == "outline") && (e != "lift" || ShapeCanLift) && (e != "glass" || MaterialSlot != SceneDocument.Base)).ToList();
        }
    }

    private bool HasBoxEffect(string effect)
    {
        if (AddOnOf(effect) is { } addOn) return addOn.On() || (addOn.Keeps && _keptEffects.Contains(KeptName(effect)));
        if (SceneActive) return HasMaterial && _scene!.Effects(MaterialSlot).Contains(effect);
        if (_keptEffects.Contains(KeptName(effect))) return true;
        bool panel = SelectedElement == CanvasElement.Panel;
        return effect switch
        {
            "gradient" => IsSet(panel ? "panel_gradient_end" : "highlight_gradient_end"),
            "outline" => HighlightBorderUniform ? HighlightBorderWidth > 0 : HighlightStroke.WidthOf(StrokeModel.All) > 0,
            _ => panel ? T("shadow_mode") != "none" : HighlightShadow,
        };
    }

    /// <summary>加上或移除。没有场景时，加上的调到 0 也留着，移除才消失。</summary>
    private void SetBoxEffect(string effect, bool on)
    {
        if (!Effects.Contains(effect) || HasBoxEffect(effect) == on) return;
        if (AddOnOf(effect) is { } addOn)
        {
            if (!on) _keptEffects.Remove(KeptName(effect));
            else if (addOn.Keeps) _keptEffects.Add(KeptName(effect));
            if (addOn.On() != on) addOn.Set(on);
            OnPropertyChanged(nameof(ElementChanged));
            return;
        }
        if (SceneActive)
        {
            SetShape(false, (s, slot) => s.SetEffect(slot, effect, on));
            return;
        }
        if (on) _keptEffects.Add(KeptName(effect));
        else _keptEffects.Remove(KeptName(effect));
        bool panel = SelectedElement == CanvasElement.Panel;
        string name = panel ? "panel" : "highlight";
        var values = new Dictionary<string, object>();
        switch (effect)
        {
            case "gradient":
                values[name + "_gradient_end"] = on ? Shaded(panel ? DisplayColors.PanelBackground : DisplayColors.HighlightBackground) : AppearanceExtras.DefaultOf(name + "_gradient_end");
                if (!on) values[name + "_gradient_angle"] = AppearanceExtras.DefaultOf(name + "_gradient_angle");
                break;
            case "outline":
                if (!on) values["highlight_border_segmented"] = false;
                values["highlight_border_width"] = on ? 1.0 : 0.0;
                break;
            default:
                if (panel) values["shadow_mode"] = on ? "system" : "none";
                else values["highlight_shadow"] = on;
                break;
        }
        SetAll(values);
        OnPropertyChanged(nameof(ElementChanged));
    }

    /// <summary>渐变刚加上时的另一端：比原来的颜色暗一些，看得出来。</summary>
    private static string Shaded(string hex)
    {
        if (!AppearanceHex.TryParse(hex, out uint c)) return "#C0C0C0";
        static uint Dim(uint v) => (uint)Math.Round((v & 0xFF) * 0.75, MidpointRounding.AwayFromZero);
        return $"#{Dim(c >> 16):X2}{Dim(c >> 8):X2}{Dim(c):X2}";
    }

    // ---------------------------------------------------------------- 属性栏的字段

    private const string EffectSection = "效果";

    private static ElementField Switch(string title, Func<bool> get, Action<bool> set, Func<bool>? enabled = null, string note = "", string group = "") => new()
    {
        Title = title, Kind = ElementFieldKind.Toggle, Group = group, Note = note.Length > 0 ? () => note : null, Enabled = enabled,
        Get = () => get(), Set = v => set((bool)v),
    };

    private static ElementField Tint(string title, Func<string> get, Action<string> set, string group = "") => new()
    {
        Title = title, Kind = ElementFieldKind.Color, Opaque = true, Group = group, Get = () => get(), Set = v => set((string)v),
    };

    private static ElementField Pick(string title, Func<string> get, Action<string> set, params (string Name, string Value)[] choices) => new()
    {
        Title = title, Kind = ElementFieldKind.Choice, Choices = choices, Get = () => get(), Set = v => set((string)v),
    };

    private static ElementField Segments(ElementField f)
    {
        f.Segmented = true;
        return f;
    }

    private static ElementField Act(string note, params ElementButton[] buttons) => new() { Title = note, Kind = ElementFieldKind.Buttons, Buttons = buttons };

    private static ElementField When(ElementField f, Func<bool> shown)
    {
        f.Available = f.Available is { } own ? () => shown() && own() : shown;
        return f;
    }

    /// <summary>放进同一段；shown、enabled 对整段起作用。</summary>
    private static IEnumerable<ElementField> In(string section, IEnumerable<ElementField> fields, Func<bool>? shown = null, Func<bool>? enabled = null)
    {
        foreach (ElementField f in fields)
        {
            f.Section = section;
            if (enabled != null) f.Enabled ??= enabled;
            yield return shown != null ? When(f, shown) : f;
        }
    }

    private static ElementField Align(Func<string> get, Action<string> set) =>
        Segments(Pick("描边方式", get, set, ("内侧", "inside"), ("居中", "center"), ("外侧", "outside")));

    /// <summary>滑块拖到 0 不算移除：这次打开期间一直留着，可以接着往回拖或拖到另一个方向。</summary>
    private ElementField KeepAtZero(ElementField f, string effect)
    {
        if (f.Kind != ElementFieldKind.Slider) return f;
        Action<object> set = f.Set;
        f.Set = v =>
        {
            if (EffectOf(effect) == EffectState.Own) _keptEffects.Add(KeptName(effect));
            set(v);
        };
        return f;
    }

    /// <summary>一种效果的几项，加上以后才显示。</summary>
    private IEnumerable<ElementField> EffectGroup(string effect, params ElementField[] fields)
    {
        foreach (ElementField f in fields)
        {
            f.Group = EffectTitle(effect);
            f.Effect = effect;
            yield return When(KeepAtZero(f, effect), () => EffectOf(effect) == EffectState.Own);
        }
    }

    // ---- 边框

    private IEnumerable<ElementField> BorderFields()
    {
        yield return Segments(Pick("类型", () => Border.ToString(), v => PickBorder(Enum.Parse<BorderKind>(v)),
            ("线条", nameof(BorderKind.Line)), ("实体", nameof(BorderKind.Solid)), ("贴图", nameof(BorderKind.Image)), ("无", nameof(BorderKind.None))));
        IEnumerable<ElementField> rest = Border switch
        {
            BorderKind.Image or BorderKind.None => Array.Empty<ElementField>(),
            BorderKind.Solid => PlateFields(SceneDocument.Base),
            _ when SceneActive => In("", OutlineFields(), enabled: () => SceneEditable),
            _ => PlainBorder(),
        };
        foreach (ElementField f in rest) yield return f;
    }

    /// <summary>平时的底板、翻页的底板、实体边框：可以没有。</summary>
    private IEnumerable<ElementField> PlateFields(string slot)
    {
        bool solid = slot == SceneDocument.Base;
        bool Has() => SceneActive && HasBoard(slot);
        yield return Switch(solid ? "启用实体边框" : "显示底板", Has, v => SetBoard(slot, v), () => SceneEditable,
            slot == SceneDocument.Item ? "布局会切换为独立卡片。" : "");
        if (solid)
            yield return When(Switch("填充候选间隙", () => FrameFills, v => FrameFills = v, () => SceneEditable), () => Has() && HasItemBoard);
        yield return When(Act("", new ElementButton("添加场景", StartSceneHere, () => CanChangeTheme)), () => T("scene_theme").Length == 0);
        if (solid)
        {
            string[] names = { "上", "右", "下", "左" };
            IEnumerable<ElementField> sides = new[]
                {
                    Always("边框宽度", 0, 24, 0.5, "px", () => Enumerable.Range(0, 4).Max(FrameSide), SetFrameSides),
                    Fine(Align(() => FrameAlign, v => FrameAlign = v)),
                }
                .Concat(Enumerable.Range(0, 4).Select(i => new ElementField
                {
                    Title = names[i], SideTitle = names[i] + "边宽度", Side = i, Group = "各边宽度", Advanced = true, Maximum = 24, Get = () => FrameSide(i), Set = v => SetFrameSide(i, (double)v),
                }))
                .Append(Fine(When(Switch("右侧边框包含翻页箭头", () => FrameHoldsPager, v => FrameHoldsPager = v), () => FrameSide(1) > 0)));
            foreach (ElementField f in In("", sides, Has, () => SceneEditable))
            {
                if (f.Advanced) f.Section = MaterialSection;   // 细节和材质的收在一起
                yield return f;
            }
        }
        foreach (ElementField f in BoxFields()) yield return When(f, Has);
    }

    /// <summary>新建场景，仍停在正在看的元素上。</summary>
    private void StartSceneHere()
    {
        CanvasTarget here = Selected;
        BorderKind border = Border;
        NewScene();
        Select(here);
        if (here.Element == CanvasElement.Base) Border = border;
    }

    // ---- 没有场景时的描边和效果

    private IEnumerable<ElementField> PlainBorder()
    {
        yield return When(Always("描边宽度", 0, 8, 0.5, "px", () => BorderWidth, v => BorderWidth = v), () => BorderUniform);
        foreach (ElementField f in StrokeColor("border_color")) yield return f;
        yield return Shortcuts(PanelStroke);
        // 旧样式只分四边粗细，这里只让已有的外观还能调
        (string Title, int Side, string Key)[] sides = { ("上边", 0, "border_top"), ("右边", 1, "border_right"), ("下边", 2, "border_bottom"), ("左边", 3, "border_left") };
        foreach (var (title, side, key) in sides)
        {
            yield return new()
            {
                Title = title, Side = side, Group = "各边宽度", Advanced = true, Minimum = 0, Maximum = 8, Step = 0.5, Available = () => BorderPerSide,
                Get = () => N(key), Set = v => SetNumber(key, (double)v), IsSet = () => BorderPerSide && N(key) > 0,
            };
        }
        yield return Corners(PanelStroke);
    }

    private static ElementField Shortcuts(StrokeModel stroke) => new() { Title = "快捷样式", Kind = ElementFieldKind.StrokePresets, Stroke = stroke };
    private static ElementField Corners(StrokeModel stroke) => new() { Title = "边与角", Kind = ElementFieldKind.Stroke, Stroke = stroke, Advanced = true };

    private IEnumerable<ElementField> StrokeColor(string key)
    {
        var (color, opacity) = SplitOpacity(PlainColor("描边颜色", key));
        yield return color;
        yield return opacity!;
    }

    private IEnumerable<ElementField> PlainPanelEffects() => In(EffectSection, EffectGroup("gradient",
            GradientEnd("panel_gradient_end", () => DisplayColors.PanelBackground),
            GradientAngle("panel_gradient_angle", "panel_gradient_end"))
        .Concat(EffectGroup("sheen", GlassSheen()))
        .Concat(EffectGroup("shadow", new[]
        {
            Pick("类型", () => IsCustomShadow ? "custom" : "system", v => SetX("shadow_mode", v), ("系统默认", "system"), ("自定义", "custom")),
        }.Concat(Shadow("shadow_").Select(f => When(f, () => IsCustomShadow))).ToArray())), () => SceneInactive);

    private IEnumerable<ElementField> PlainHighlightEffects() => In(EffectSection, EffectGroup("gradient",
            GradientEnd("highlight_gradient_end", () => DisplayColors.HighlightBackground),
            GradientAngle("highlight_gradient_angle", "highlight_gradient_end"))
        .Concat(EffectGroup("outline", StrokeColor("highlight_border_color")
            .Prepend(When(Always("描边宽度", 0, 8, 0.5, "px", () => HighlightBorderWidth, v => HighlightBorderWidth = v), () => HighlightBorderUniform))
            .Append(Shortcuts(HighlightStroke)).Append(Corners(HighlightStroke)).ToArray()))
        .Concat(EffectGroup("shadow", Shadow("highlight_shadow_").ToArray())), () => SceneInactive);

    private IEnumerable<ElementField> Shadow(string name)
    {
        yield return PlainColor("阴影颜色", name + "color");
        (string Title, string Key, double Min, double Max)[] rows =
            { ("扩展", "spread", 0, 20), ("模糊", "radius", 0, 30), ("X 轴偏移", "offset_x", -20, 20), ("Y 轴偏移", "offset_y", -20, 20) };
        foreach (var (title, key, min, max) in rows)
            yield return Shift(title, Always(title, min, max, 1, "px", () => N(name + key), v => SetNumber(name + key, v)));
    }

    private static ElementField Shift(string title, ElementField f) =>
        title[0] is 'X' or 'Y' ? OnAxis("偏移", title[..1], title[0] == 'X' ? AxisTone.X : AxisTone.Y, f) : f;

    // ---- 材质

    private const string MaterialSection = "材质";

    private IEnumerable<ElementField> BoxFields()
    {
        bool Editable() => MaterialEditable;
        var fields = new List<ElementField>(In(MaterialSection, MaterialFields(), () => MaterialShown, Editable));
        fields[0].SectionNow = () => SelectedElement == CanvasElement.Panel && SceneActive && !HasPanelBoard && HasHeaderBoard ? "拼音串背景" : "材质";
        return fields.Concat(In(EffectSection, SurfaceEffectFields(), () => HasMaterial && Effects.Count > 0, Editable));
    }

    private IEnumerable<ElementField> MaterialFields()
    {
        yield return new()
        {
            Title = "材质区域", Kind = ElementFieldKind.Choice, Available = () => HasMaterialSlots,
            ChoicesNow = () => PanelSlotsHere.Select(s => (s.Name, s.Slot)).ToList(),
            Get = () => MaterialSlot, Set = v => MaterialSlotIndex = PanelSlotsHere.FindIndex(s => s.Slot == (string)v),
        };
        yield return new()
        {
            Title = "预设", Kind = ElementFieldKind.Choice,
            ChoicesNow = () => MaterialChoices.Take(MaterialIndex < MaterialPresets.Length ? MaterialPresets.Length : MaterialPresets.Length + 1).Select(n => (n, n)).ToList(),
            Get = () => MaterialChoices[MaterialIndex], Set = v => MaterialIndex = MaterialChoices.ToList().IndexOf((string)v),
        };
        ElementField[] details =
        {
            When(Act("当前没有灯光，添加主灯可呈现材质效果。", new ElementButton("添加主灯", AddMainLight)), () => MaterialNeedsLight),
            // 场景没有背景时，卡片和拼音行用的就是背景颜色
            When(Segments(Pick("填充", () => MaterialFill.Count > 1 ? "ramp" : "solid", v => SetMaterialFill(v != "ramp" ? MaterialFill.Take(1).ToList() : MaterialFill.Count > 1 ? MaterialFill : new[] { MaterialFill[0], new ColorStop(1, Shaded(MaterialFill[0].Hex)) }),
                ("纯色", "solid"), ("渐变", "ramp"))), () => MaterialCanGradient),
            When(Tint("颜色", () => MaterialHasOwnColor ? MaterialColor : GetColor(BoardColorKey)[..7], v =>
            {
                if (MaterialHasOwnColor) SetMaterialColor("base", v);
                else SetBoardColor(v);
            }), () => !MaterialHasGradient),
            new()
            {
                Title = "色标颜色", Kind = ElementFieldKind.Ramp, Available = () => MaterialHasGradient, Get = () => MaterialFill,
                Set = v => SetMaterialFill((IReadOnlyList<ColorStop>)v),
            },
            When(Always("渐变角度", 0, 360, 5, "°", () => MaterialGradientAngle, v => MaterialGradientAngle = v), () => MaterialHasGradient),
            Always("不透明度", 0, 100, 1, "%", () => MaterialOpacity, v => MaterialOpacity = v),
            Switch("光照响应", () => MaterialLit, v => MaterialLit = v, note: LitNote),
            Switch("切角", () => ShapeChamfer, v => ShapeChamfer = v),
            new()
            {
                Title = "圆角半径", TitleNow = () => ShapeChamfer ? "切角大小" : "圆角半径", Maximum = 40, MaximumNow = () => FrameCornerMost,
                Available = () => MaterialSlot == SceneDocument.Base && FrameCornerMost > 0, Get = () => FrameCorner, Set = v => FrameCorner = (double)v,
            },
            Always("光滑度", 0, 100, 1, "%", () => MaterialSmooth, v => MaterialSmooth = v, Texture),
            Always("厚度", 0, 20, 0.5, "px", () => MaterialThickness, v => MaterialThickness = v, Texture),
            Always("颗粒强度", 0, 100, 1, "%", () => MaterialGrain, v => MaterialGrain = v, Texture),
            Always("金属度", 0, 100, 1, "%", () => MaterialMetal, v => MaterialMetal = v, Texture),
        };
        foreach (ElementField f in details)
        {
            f.Advanced = f.Group == Texture || f.Title == "光照响应";
            yield return When(f, () => HasMaterial);
        }
    }

    private const string Texture = "质感", LitNote = "关闭后不受场景灯光影响。";
    private string BoardColorKey => MaterialSlot == SceneDocument.Selected ? "highlight_bg" : "panel_bg";

    private IEnumerable<ElementField> SurfaceEffectFields() =>
        EffectGroup("glow",
            Always("强度", 0, 300, 5, "%", () => MaterialGlow, v => MaterialGlow = v),
            When(Tint("颜色", () => MaterialGlowColor, v => SetMaterialColor("glow", v)), () => MaterialGlows))
        .Concat(EffectGroup("texture",
            Pick("纹理", () => MaterialTexture, v => MaterialTexture = v, ("圆点", "dot"), ("方格", "square"), ("蜂窝", "hex")),
            Tint("纹理颜色", () => TextureColor, v => SetMaterialColor("texture", v)),
            Always("纹理间距", 4, 64, 0.5, "px", () => DotSpacing, v => DotSpacing = v),
            When(Always("圆点半径", 0.25, 4, 0.25, "px", () => DotRadius, v => DotRadius = v), () => MaterialTexture == "dot"),
            When(Pick("网格层级", () => TextureInFront ? "front" : "back", v => TextureInFront = v == "front", ("文字前方", "front"), ("文字后方", "back")), () => MaterialTexture != "dot"),
            When(Always("线条宽度", 0.5, 4, 0.25, "px", () => TextureLine, v => TextureLine = v), () => MaterialTexture != "dot"),
            Always("纹理强度", 0, 100, 1, "%", () => DotStrength, v => DotStrength = v)))
        .Concat(EffectGroup("reflect",
            Always("强度", 0, 100, 1, "%", () => MaterialReflect, v => MaterialReflect = v),
            When(Act("反光需要光源。请为光环或模型启用内置光源，或开启环境反射。"), () => ReflectNeedsLight)))
        .Concat(EffectGroup("outline", OutlineFields().ToArray()).Select(f => When(f, () => SelectedElement != CanvasElement.Panel)))
        .Concat(EffectGroup("shadow", SurfaceShadow().ToArray()))
        .Concat(EffectGroup("lift", Always("抬升高度", 0, 12, 0.5, "px", () => ShapeLift, v => ShapeLift = v)))
        .Concat(GlassFields())
        .Concat(PatternFields());

    private IEnumerable<ElementField> SurfaceShadow()
    {
        yield return Pick("类型", () => ShadowIsOwn ? "own" : "light", v => ShadowIsOwn = v == "own", ("跟随灯光", "light"), ("自定义", "own"));
        yield return When(Always("高度", 0, 24, 0.5, "px", () => ShapeElevation, v => ShapeElevation = v), () => !ShadowIsOwn);
        yield return When(Tint("阴影颜色", () => OwnShadowColor, v => OwnShadowColor = v), () => ShadowIsOwn);
        yield return When(Always("不透明度", 0, 100, 1, "%", () => Math.Round(ShadowNumber("opacity") * 100), v => SetShadowNumber("opacity", v / 100)), () => ShadowIsOwn);
        (string Title, string Key, double Min, double Max)[] rows =
            { ("模糊", "blur", 0, 40), ("扩展", "spread", 0, 20), ("X 轴偏移", "x", -40, 40), ("Y 轴偏移", "y", -40, 40) };
        foreach (var (title, key, min, max) in rows)
            yield return When(Shift(title, Always(title, min, max, 0.5, "px", () => ShadowNumber(key), v => SetShadowNumber(key, v))), () => ShadowIsOwn);
    }

    private IEnumerable<ElementField> OutlineFields()
    {
        yield return When(Always("描边宽度", 0, 8, 0.25, "px", () => OutlineWidth, v => OutlineWidth = v), () => OutlineIsWhole);
        ElementField[] rows =
        {
            FirstColor("颜色", () => OutlineIsRamp, () => OutlineRamp.Count > 0 ? OutlineRamp[0].Hex : "#000000", v => SetOutlineRamp(new[] { new ColorStop(0, v) }), () => OutlineRamp, SetOutlineRamp),
            Always("不透明度", 0, 100, 1, "%", () => OutlineOpacity, v => OutlineOpacity = v),
            Fine(Align(() => OutlineAlign, v => OutlineAlign = v)),
            Fine(Segments(Pick("填充", () => OutlineIsRamp ? "ramp" : "solid", v => OutlineIsRamp = v == "ramp", ("纯色", "solid"), ("渐变", "ramp")))),
            new() { Title = "色标颜色", Kind = ElementFieldKind.Ramp, Advanced = true, Available = () => OutlineIsRamp, Get = () => OutlineRamp, Set = v => SetOutlineRamp((IReadOnlyList<ColorStop>)v) },
            Fine(When(Always("渐变角度", 0, 360, 5, "°", () => OutlineAngle, v => OutlineAngle = v), () => OutlineCanFlow)),
            Fine(When(Always("流动速度", -180, 180, 5, "°/s", () => OutlineSpeed, v => OutlineSpeed = v), () => OutlineCanFlow)),
            Fine(Always("泛光", 0, 400, 5, "%", () => OutlineBloom, v => OutlineBloom = v)),
        };
        foreach (ElementField f in rows) yield return When(f, () => HasOutline);
        yield return Shortcuts(SceneStroke);
        yield return Corners(SceneStroke);
    }
}
