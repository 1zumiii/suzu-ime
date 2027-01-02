using SuzuSettings.Models;
using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>
/// 底板、边框和选中框的材质、形状、描边和投影，写进场景文件。没有选场景时换材质，会从当前的候选框起一份场景。
/// </summary>
public sealed partial class AppearanceViewModel
{
    /// <summary>一套材质参数。Opacity 小于 1 的才改不透明度。</summary>
    private sealed record MaterialPreset(string Name, double Roughness, double Thickness, double Grain, double Metal = 0, double Glow = 0, double Opacity = 1);

    private static readonly MaterialPreset[] MaterialPresets =
    {
        new("哑光", 1, 0, 0),
        new("磨砂玻璃", 0.42, 5, 0.35),
        new("玻璃", 0.12, 6, 0, Opacity: 0.7),
        new("纸", 0.95, 1.5, 0.8),
        new("金属", 0.25, 4, 0.1, Metal: 1),
        new("自发光", 0.35, 9, 0, Glow: 1.1),
    };

    private const string CustomMaterial = "自定义";

    public IReadOnlyList<string> MaterialChoices { get; } = MaterialPresets.Select(p => p.Name).Append(CustomMaterial).ToList();

    // ---------------------------------------------------------------- 正在改的部位

    private static readonly (string Slot, string Name)[] PanelSlots =
    {
        (SceneDocument.Panel, "整体背景"), (SceneDocument.Header, "拼音串背景"),
    };

    /// <summary>选中“背景”时在改哪一块；当前场景没有这一块时用第一块有的。候选卡片、边框和翻页底板在图层里各有一行。</summary>
    private string _panelSlot = SceneDocument.Panel;

    private List<(string Slot, string Name)> PanelSlotsHere =>
        SceneActive && _scene != null ? PanelSlots.Where(s => _scene.HasSlot(s.Slot)).ToList() : new();

    private string MaterialSlot
    {
        get
        {
            switch (SelectedElement)
            {
                case CanvasElement.Highlight: return SceneDocument.Selected;
                case CanvasElement.Card: return SceneDocument.Item;
                case CanvasElement.Base: return Border == BorderKind.Solid ? SceneDocument.Base : SceneDocument.Panel;
                case CanvasElement.PagerPlate: return SceneDocument.Pager;
            }
            List<(string Slot, string Name)> here = PanelSlotsHere;
            return here.Count == 0 || here.Any(s => s.Slot == _panelSlot) ? _panelSlot : here[0].Slot;
        }
    }

    /// <summary>背景不止一块，要先选改哪一块。</summary>
    public bool HasMaterialSlots => SelectedElement == CanvasElement.Panel && PanelSlotsHere.Count > 1;

    /// <summary>内容没变时给同一个列表，拖滑块时下拉框不会反复重建。</summary>
    public IReadOnlyList<string> MaterialSlotNames
    {
        get
        {
            List<string> names = PanelSlotsHere.Select(s => s.Name).ToList();
            return names.SequenceEqual(_materialSlotNames) ? _materialSlotNames : _materialSlotNames = names;
        }
    }
    private IReadOnlyList<string> _materialSlotNames = Array.Empty<string>();

    public int MaterialSlotIndex
    {
        get => PanelSlotsHere.FindIndex(s => s.Slot == MaterialSlot);
        set
        {
            List<(string Slot, string Name)> here = PanelSlotsHere;
            if (value < 0 || value >= here.Count || here[value].Slot == MaterialSlot) return;
            _panelSlot = here[value].Slot;
            NotifyMaterial();
        }
    }

    // ---------------------------------------------------------------- 有哪几块底板

    public bool BoardsEditable =>
        SelectedElement is CanvasElement.Panel or CanvasElement.Card or CanvasElement.Base or CanvasElement.PagerPlate or CanvasElement.Highlight && SceneEditable;

    public bool HasPanelBoard
    {
        get => _scene?.HasSlot(SceneDocument.Panel) == true;
        set => SetBoard(SceneDocument.Panel, value);
    }

    /// <summary>每个候选一张卡片，只在“独立卡片”排版里有，打开时一并换过去。</summary>
    public bool HasItemBoard
    {
        get => _scene?.HasSlot(SceneDocument.Item) == true && _scene.Template == CardGrid;
        set => SetBoard(SceneDocument.Item, value);
    }

    public bool HasHeaderBoard
    {
        get => _scene?.HasSlot(SceneDocument.Header) == true;
        set => SetBoard(SceneDocument.Header, value);
    }

    /// <summary>选中的候选下面有没有底板。</summary>
    public bool HasHighlightBoard
    {
        get => SceneActive ? HasBoard(SceneDocument.Selected) : F("show_highlight");
        set
        {
            if (SceneActive) SetBoard(SceneDocument.Selected, value);
            else SetX("show_highlight", value);
        }
    }

    private bool HasBoard(string slot) => slot == SceneDocument.Item ? HasItemBoard : _scene?.HasSlot(slot) == true;

    private void SetBoard(string slot, bool on)
    {
        if (!BoardsEditable || on == HasBoard(slot)) return;
        if (on && slot is SceneDocument.Panel or SceneDocument.Header) _panelSlot = slot;
        // 有没有背景，决定候选底板用自己的颜色还是背景颜色。开关背景时候选底板看上去不变
        string shown = DisplayColors.PanelBackground[..7];
        bool follows = SceneFollowsColors, panel = slot == SceneDocument.Panel;
        if (panel && !on && follows && _scene!.HasSlot(SceneDocument.Item)) SetColor("panel_bg", _scene.MainColor(SceneDocument.Item));
        SetWhole(false, s =>
        {
            if (panel && on && follows)
            {
                foreach (string t in new[] { SceneDocument.Item, SceneDocument.Header }.Where(s.HasSlot)) s.SetMainColor(t, shown);
            }
            s.SetSlot(slot, on);
            if (on && slot == SceneDocument.Item) s.Template = CardGrid;
        });
        NotifyMaterial();
    }

    /// <summary>选中的是一块底板或边框，有材质可调。</summary>
    private bool OnSurface => SelectedElement is CanvasElement.Panel or CanvasElement.Card or CanvasElement.Base or CanvasElement.PagerPlate or CanvasElement.Highlight;

    private bool HasMaterial => OnSurface && SceneActive && _scene?.HasSlot(MaterialSlot) == true;

    /// <summary>可以换材质：场景里有这个部位，或者还没有场景、可以现起一份。</summary>
    public bool MaterialShown => HasMaterial || (OnSurface && T("scene_theme").Length == 0);
    public bool MaterialEditable => SceneEditable || SceneStartable;
    public bool MaterialDetails => HasMaterial;

    // ---------------------------------------------------------------- 材质

    public int MaterialIndex
    {
        get
        {
            if (!HasMaterial) return 0;
            int i = Array.FindIndex(MaterialPresets, p => p.Roughness == Raw("roughness") && p.Thickness == Raw("thickness") &&
                p.Grain == Raw("grain") && p.Metal == Raw("metal") && Raw("reflect") == 0 && p.Glow > 0 == _scene!.Glow(MaterialSlot) > 0);
            return i >= 0 ? i : MaterialPresets.Length;
        }
        set
        {
            if (value < 0 || value == MaterialIndex || !MaterialEditable) return;
            if (value >= MaterialPresets.Length)
            {
                OnPropertyChanged(nameof(MaterialIndex));   // “自定义”只用来显示
                return;
            }
            MaterialPreset p = MaterialPresets[value];
            // 从玻璃换走时恢复不透明；自己调过的不动
            double before = HasMaterial ? MaterialOpacity : 100;
            double? opacity = p.Opacity < 1 ? p.Opacity * 100 : before == MaterialPresets.Min(m => m.Opacity) * 100 ? 100 : null;
            string slot = MaterialSlot;
            double? ambient = null;
            EditScene(s =>
            {
                s.SetMaterialNumber(slot, "roughness", p.Roughness);
                s.SetMaterialNumber(slot, "thickness", p.Thickness);
                s.SetMaterialNumber(slot, "grain", p.Grain);
                s.SetMaterialNumber(slot, "metal", p.Metal);
                s.SetMaterialNumber(slot, "reflect", 0);
                s.SetGlow(slot, p.Glow);
                if (p.Roughness < 1 || p.Thickness > 0) LightUp(s, ref ambient);
                else DropAutoLight(s);
            });
            if (opacity is { } o) MaterialOpacity = o;
            RebuildStructure();
            NotifyMaterial();
            NoteLight(ambient);
        }
    }

    private double Raw(string key) => HasMaterial ? _scene!.MaterialNumber(MaterialSlot, key) : 0;

    /// <summary>改材质的一项。没有灯时看不出变化，界面上会提示（<see cref="MaterialNeedsLight"/>），不自动补。</summary>
    private void SetRaw(double now, double value, string key, double unit) =>
        SetShape(double.IsNaN(value) || now == value, (s, slot) => s.SetMaterialNumber(slot, key, Math.Round(value * unit, 4)));

    private void SetShape(bool same, Action<SceneDocument, string> change)
    {
        if (same || !HasMaterial || !SceneEditable) return;
        string slot = MaterialSlot;
        EditScene(s => change(s, slot));
        NotifyMaterial();
    }

    /// <summary>光滑度，百分比；引擎里存的是粗糙度。</summary>
    public double MaterialSmooth
    {
        get => Math.Round((1 - Raw("roughness")) * 100);
        set => SetRaw(100 - MaterialSmooth, 100 - value, "roughness", 0.01);
    }

    public double MaterialThickness
    {
        get => Raw("thickness");
        set => SetRaw(MaterialThickness, value, "thickness", 1);
    }

    public double MaterialGrain
    {
        get => Math.Round(Raw("grain") * 100);
        set => SetRaw(MaterialGrain, value, "grain", 0.01);
    }

    public double MaterialMetal
    {
        get => Math.Round(Raw("metal") * 100);
        set => SetShape(double.IsNaN(value) || value == MaterialMetal, (s, slot) => s.SetMaterialNumber(slot, "metal", Math.Round(value / 100, 4)));
    }

    /// <summary>自发光强度，0 为不发光。</summary>
    public double MaterialGlow
    {
        get => HasMaterial ? Math.Round(_scene!.Glow(MaterialSlot) * 100) : 0;
        set => SetShape(double.IsNaN(value) || value == MaterialGlow, (s, slot) => s.SetGlow(slot, Math.Round(value / 100, 4), keep: true));
    }

    /// <summary>映出光环和模型自带的灯。</summary>
    public double MaterialReflect
    {
        get => Math.Round(Raw("reflect") * 100);
        set => SetShape(double.IsNaN(value) || value == MaterialReflect, (s, slot) => s.SetMaterialNumber(slot, "reflect", Math.Round(value / 100, 4), keep: true));
    }

    /// <summary>场景里没有这种灯，也没有环境可映，反光看不出来。</summary>
    public bool ReflectNeedsLight => HasMaterial && SceneEditable && Raw("reflect") > 0 && !ReflectsEnvironment && !_scene!.HasPartLight;

    /// <summary>受不受场景的光照。</summary>
    public bool MaterialLit
    {
        get => !HasMaterial || _scene!.IsLit(MaterialSlot);
        set => SetShape(value == MaterialLit, (s, slot) => s.SetLit(slot, value));
    }

    /// <summary>
    /// 这个部位的颜色由外观里的自定义配色盖住了场景的，不透明度也在那个颜色里。
    /// </summary>
    private string? RecoloredKey => !SceneRecolored || _scene == null || MaterialSlot is SceneDocument.Base or SceneDocument.Pager ? null
        : MaterialSlot == SceneDocument.Selected ? "highlight_bg"
        : MaterialSlot == SceneDocument.Panel || !_scene.HasSlot(SceneDocument.Panel) ? "panel_bg" : null;

    public double MaterialOpacity
    {
        get
        {
            if (RecoloredKey is { } key) return Models.AppearanceHex.TryParse(GetColor(key), out _, out byte a) ? Math.Round(a / 2.55) : 100;
            return HasMaterial ? Math.Round(Raw("opacity") * 100) : 100;
        }
        set
        {
            if (double.IsNaN(value) || value == MaterialOpacity || !HasMaterial) return;
            if (RecoloredKey is { } key)
            {
                SetColor(key, $"{GetColor(key)[..7]}{(int)Math.Round(value * 2.55):X2}");
                NotifyMaterial();
                return;
            }
            SetShape(false, (s, slot) => s.SetMaterialNumber(slot, "opacity", Math.Round(value / 100, 4)));
        }
    }

    /// <summary>
    /// 候选卡片和输入码底板自己的颜色。整块底板和选中框的颜色在配色里；没有整块底板时，卡片用底板的颜色。
    /// </summary>
    public bool MaterialHasOwnColor => HasMaterial && MaterialSlot switch
    {
        SceneDocument.Item => HasPanelBoard,
        SceneDocument.Header => HasPanelBoard || !SceneRecolored,
        SceneDocument.Base or SceneDocument.Pager => true,
        _ => false,
    };

    public string MaterialColor => HasMaterial ? _scene!.MainColor(MaterialSlot) : "#FFFFFF";

    /// <summary>规则纹理：none、dot、square、hex。</summary>
    public string MaterialTexture
    {
        get => HasMaterial ? _scene!.Texture(MaterialSlot) : "none";
        set => SetShape(value == MaterialTexture, (s, slot) => s.SetTexture(slot, value));
    }

    /// <summary>没设时，前面的网是黑的，后面的纹理提亮底色。</summary>
    public string TextureColor => HasMaterial ? _scene!.TextureColor(MaterialSlot) ?? (TextureInFront ? "#000000" : "#FFFFFF") : "#FFFFFF";

    public bool TextureInFront
    {
        get => HasMaterial && _scene!.TextureInFront(MaterialSlot);
        set => SetShape(value == TextureInFront, (s, slot) => s.SetTextureInFront(slot, value));
    }

    /// <summary>方格和蜂窝的线宽，文件里存的是一半。</summary>
    public double TextureLine
    {
        get => DotRadius * 2;
        set => DotRadius = value / 2;
    }

    public double DotSpacing
    {
        get => Dots("spacing");
        set => SetShape(double.IsNaN(value) || value == DotSpacing, (s, slot) => s.SetDotsNumber(slot, "spacing", value));
    }

    public double DotRadius
    {
        get => Dots("radius");
        set => SetShape(double.IsNaN(value) || value == DotRadius, (s, slot) => s.SetDotsNumber(slot, "radius", value));
    }

    public double DotStrength
    {
        get => Math.Round(Dots("strength") * 100);
        set => SetShape(double.IsNaN(value) || value == DotStrength, (s, slot) => s.SetDotsNumber(slot, "strength", Math.Round(value / 100, 4)));
    }

    private double Dots(string key) => HasMaterial ? _scene!.DotsNumber(MaterialSlot, key) : 0;

    /// <summary>发光的颜色。颜色跟随用户配色或已改过配色时，光就是背景颜色，不单独列出。</summary>
    public bool MaterialGlows => HasMaterial && !MaterialHasOwnColor && SceneOwnsColors && RecoloredKey == null && _scene!.GlowColor(MaterialSlot) != null;
    public string MaterialGlowColor => HasMaterial ? _scene!.GlowColor(MaterialSlot) ?? "#FFFFFF" : "#FFFFFF";

    /// <summary>改过场景配色的部位引擎不画渐变。</summary>
    public bool MaterialCanGradient => HasMaterial && RecoloredKey == null;
    public bool MaterialHasGradient
    {
        get => MaterialCanGradient && _scene!.Gradient(MaterialSlot) != null;
        set
        {
            if (!MaterialCanGradient) return;
            string from = SceneFollowsColors && !MaterialHasOwnColor
                ? MaterialSlot == SceneDocument.Selected ? DisplayColors.HighlightBackground : DisplayColors.PanelBackground
                : _scene!.MainColor(MaterialSlot);
            SetShape(value == MaterialHasGradient, (s, slot) => s.SetGradient(slot, value, from[..7]));
        }
    }

    public string MaterialGradientColor => HasMaterial ? _scene!.Gradient(MaterialSlot)?.Color ?? "#FFFFFF" : "#FFFFFF";

    /// <summary>背景和选中框的颜色在配色里，填充的第一个颜色就是它。</summary>
    private bool FillStartsWithUserColor => HasMaterial && !MaterialHasOwnColor && SceneFollowsColors;

    /// <summary>填充的全部色标，纯色只有一个。</summary>
    public IReadOnlyList<ColorStop> MaterialFill
    {
        get
        {
            if (!HasMaterial) return Array.Empty<ColorStop>();
            IReadOnlyList<ColorStop> own = _scene!.Fill(MaterialSlot);
            return FillStartsWithUserColor ? own.Select((s, i) => i == 0 ? s with { Hex = GetColor(BoardColorKey)[..7] } : s).ToList() : own;
        }
    }

    public void SetMaterialFill(IReadOnlyList<ColorStop> stops)
    {
        if (!MaterialCanGradient || !SceneEditable || ColorRamp.Clean(stops) is not { } next || next.SequenceEqual(MaterialFill)) return;
        if (FillStartsWithUserColor && !next[0].Hex.Equals(MaterialFill[0].Hex, StringComparison.OrdinalIgnoreCase)) SetBoardColor(next[0].Hex);
        SetShape(false, (s, slot) => s.SetFill(slot, next));
    }

    /// <summary>改配色里的颜色，它自己的透明度不变。自己的场景用自己的配色时改在场景里，渐变才留得住。</summary>
    private void SetBoardColor(string hex)
    {
        if (AppearanceHex.Normalize(hex) is not { Length: >= 7 } c) return;
        if (SceneIsOwn && SceneOwnsColors && RecoloredKey == null) SetShape(c[..7].Equals(MaterialColor, StringComparison.OrdinalIgnoreCase), (s, slot) => s.SetMainColor(slot, c[..7]));
        else SetColor(BoardColorKey, c[..7] + GetColor(BoardColorKey)[7..]);
    }

    public double MaterialGradientAngle
    {
        get => HasMaterial ? Math.Round(_scene!.Gradient(MaterialSlot)?.Angle ?? 0) : 0;
        set => SetShape(double.IsNaN(value) || value == MaterialGradientAngle, (s, slot) => s.SetGradientAngle(slot, value));
    }

    /// <summary>key：base 为这块自己的颜色，gradient 为渐变的另一端，texture 为纹理的颜色，glow 为光的颜色。</summary>
    public void SetMaterialColor(string key, string hex)
    {
        if (Models.AppearanceHex.Normalize(hex) is not { Length: >= 7 } c) return;
        c = c[..7];
        if (key == "base") SetShape(!MaterialHasOwnColor || c.Equals(MaterialColor, StringComparison.OrdinalIgnoreCase), (s, slot) => s.SetMainColor(slot, c));
        else if (key == "texture") SetShape(c.Equals(TextureColor, StringComparison.OrdinalIgnoreCase), (s, slot) => s.SetTextureColor(slot, c));
        else if (key == "gradient") SetShape(!MaterialHasGradient || c.Equals(MaterialGradientColor, StringComparison.OrdinalIgnoreCase), (s, slot) => s.SetGradientColor(slot, c));
        else SetShape(!MaterialGlows || c.Equals(MaterialGlowColor, StringComparison.OrdinalIgnoreCase), (s, slot) => s.SetGlowColor(slot, c));
    }

    // ---------------------------------------------------------------- 形状和描边

    public bool ShapeChamfer
    {
        get => HasMaterial && _scene!.IsChamfer(MaterialSlot);
        set => SetShape(value == ShapeChamfer, (s, slot) => s.SetChamfer(slot, value));
    }

    /// <summary>离开下面表面的高度，决定投影。</summary>
    public double ShapeElevation
    {
        get => HasMaterial ? _scene!.SlotNumber(MaterialSlot, "elevation") : 0;
        set => SetShape(double.IsNaN(value) || value == ShapeElevation, (s, slot) => s.SetSlotNumber(slot, "elevation", value));
    }

    /// <summary>投影自己指定颜色和远近，不按高度和灯光算。</summary>
    public bool ShadowIsOwn
    {
        get => HasMaterial && _scene!.HasOwnShadow(MaterialSlot);
        set => SetShape(value == ShadowIsOwn, (s, slot) => s.SetOwnShadow(slot, value));
    }

    public string OwnShadowColor
    {
        get => HasMaterial ? _scene!.ShadowColor(MaterialSlot) : "#000000";
        set
        {
            if (AppearanceHex.Normalize(value) is { Length: >= 7 } c)
                SetShape(!ShadowIsOwn || c[..7].Equals(OwnShadowColor, StringComparison.OrdinalIgnoreCase), (s, slot) => s.SetShadowColor(slot, c[..7]));
        }
    }

    /// <summary>opacity、blur、spread、x、y。</summary>
    public double ShadowNumber(string key) => HasMaterial ? _scene!.ShadowNumber(MaterialSlot, key) : 0;
    public void SetShadowNumber(string key, double value) =>
        SetShape(double.IsNaN(value) || !ShadowIsOwn || value == ShadowNumber(key), (s, slot) => s.SetShadowNumber(slot, key, value));

    public bool ShapeCanLift => HasMaterial && MaterialSlot == SceneDocument.Selected;

    /// <summary>选中框连同文字上浮。</summary>
    public double ShapeLift
    {
        get => ShapeCanLift ? _scene!.SlotNumber(MaterialSlot, "lift") : 0;
        set => SetShape(double.IsNaN(value) || value == ShapeLift || !ShapeCanLift, (s, slot) => s.SetSlotNumber(slot, "lift", value));
    }

    private (string From, string To)? Outline => HasMaterial ? _scene!.OutlineColors(MaterialSlot) : null;

    public bool HasOutline => Outline != null;

    /// <summary>描边的边和角。</summary>
    public StrokeModel SceneStroke => _sceneStroke ??= new(
        () => HasOutline ? _scene!.OutlineParts(MaterialSlot) : StrokeModel.Empty,
        on => SetShape(false, (s, slot) => s.SetOutlineSegmented(slot, on)),
        (parts, value) => SetShape(false, (s, slot) =>
        {
            foreach (var (group, index) in parts) s.SetOutlineSegment(slot, group, index, value);
        }),
        on => SetShape(false, (s, slot) => s.SetOutlineRound(slot, on)),
        () => SetShape(false, (s, slot) => s.SetOutlineLeftBar(slot)));
    private StrokeModel? _sceneStroke;

    /// <summary>整圈一样粗时才有一个总的粗细。</summary>
    public bool OutlineIsWhole => !SceneStroke.Segmented;

    public double OutlineWidth
    {
        get => HasOutline ? _scene!.OutlineNumber(MaterialSlot, "width", 1) : 0;
        set => SetShape(double.IsNaN(value) || value == OutlineWidth, (s, slot) => s.SetOutlineWidth(slot, value));
    }

    public double OutlineOpacity
    {
        get => HasOutline ? Math.Round(_scene!.OutlineNumber(MaterialSlot, "opacity", 1) * 100) : 100;
        set => SetShape(double.IsNaN(value) || value == OutlineOpacity, (s, slot) => s.SetOutlineNumber(slot, "opacity", Math.Round(value / 100, 4)));
    }

    /// <summary>描边的泛光，百分比。</summary>
    public double OutlineBloom
    {
        get => HasOutline ? Math.Round(_scene!.OutlineNumber(MaterialSlot, "bloom", 0) * 100) : 0;
        set => SetShape(double.IsNaN(value) || value == OutlineBloom, (s, slot) => s.SetOutlineNumber(slot, "bloom", Math.Round(value / 100, 4)));
    }

    /// <summary>线条画在边的哪一侧：inside、center、outside。</summary>
    public string OutlineAlign
    {
        get => HasMaterial ? _scene!.OutlineAlign(MaterialSlot) : "inside";
        set => SetShape(value == OutlineAlign, (s, slot) => s.SetOutlineAlign(slot, value));
    }

    /// <summary>描边的渐变，1 到 4 个色标。</summary>
    public IReadOnlyList<ColorStop> OutlineRamp => HasOutline ? _scene!.OutlineRamp(MaterialSlot) : Array.Empty<ColorStop>();

    /// <summary>纯色只有一个颜色。改成纯色留下第一个，改成渐变从现在的颜色开始。</summary>
    public bool OutlineIsRamp
    {
        get => OutlineRamp.Count > 1;
        set
        {
            if (HasOutline && value != OutlineIsRamp) SetOutlineRamp(value ? ColorRamp.Add(OutlineRamp).Stops : OutlineRamp.Take(1).ToList());
        }
    }

    public void SetOutlineRamp(IReadOnlyList<ColorStop> stops)
    {
        IReadOnlyList<ColorStop>? next = ColorRamp.Clean(stops);
        SetShape(!HasOutline || next == null || next.SequenceEqual(OutlineRamp), (s, slot) => s.SetOutlineRamp(slot, next!));
    }

    /// <summary>有不同的颜色时，才能绕着边缘流动、才有方向。</summary>
    public bool OutlineCanFlow => HasOutline && (_scene!.OutlineIsGradient(MaterialSlot) || OutlineSpeed != 0);

    public double OutlineAngle
    {
        get => HasOutline ? Math.Round(_scene!.OutlineNumber(MaterialSlot, "angle", 0)) : 0;
        set => SetShape(double.IsNaN(value) || value == OutlineAngle, (s, slot) => s.SetOutlineNumber(slot, "angle", value));
    }

    public double OutlineSpeed
    {
        get => HasOutline ? _scene!.OutlineNumber(MaterialSlot, "speed", 0) : 0;
        set => SetShape(double.IsNaN(value) || value == OutlineSpeed, (s, slot) => s.SetOutlineNumber(slot, "speed", value));
    }

    private static readonly string[] MaterialProperties =
    {
        nameof(HasMaterialSlots), nameof(MaterialSlotNames), nameof(MaterialSlotIndex), nameof(MaterialShown), nameof(MaterialEditable),
        nameof(MaterialDetails), nameof(MaterialIndex), nameof(MaterialSmooth), nameof(MaterialThickness), nameof(MaterialGrain), nameof(MaterialMetal),
        nameof(MaterialGlow), nameof(MaterialGlows), nameof(MaterialGlowColor), nameof(MaterialCanGradient), nameof(MaterialHasGradient),
        nameof(MaterialGradientColor), nameof(MaterialGradientAngle), nameof(MaterialFill), nameof(HasHighlightBoard), nameof(ShadowIsOwn), nameof(OwnShadowColor), nameof(MaterialOpacity), nameof(ShapeChamfer), nameof(ShapeElevation), nameof(ShapeCanLift), nameof(ShapeLift),
        nameof(MaterialReflect), nameof(ReflectNeedsLight), nameof(GlassThickness), nameof(GlassBend), nameof(GlassDispersion), nameof(GlassShine), nameof(GlassSoft), nameof(GlassTint), nameof(GlassColor),
        nameof(MaterialLit), nameof(MaterialTexture), nameof(TextureColor), nameof(OutlineBloom), nameof(OutlineAlign),
        nameof(BoardsEditable), nameof(HasPanelBoard), nameof(HasItemBoard), nameof(HasHeaderBoard), nameof(MaterialHasOwnColor), nameof(MaterialColor),
        nameof(DotSpacing), nameof(DotRadius), nameof(DotStrength), nameof(OutlineAngle), nameof(OutlineRamp),
        nameof(HasOutline), nameof(OutlineIsWhole), nameof(MaterialNeedsLight), nameof(LightAdded), nameof(LightNotice), nameof(OutlineWidth), nameof(OutlineOpacity), nameof(OutlineCanFlow),
        nameof(OutlineSpeed), nameof(DisplayColors), nameof(SceneMoves), nameof(HasMotionSettings), nameof(NoMotionSettings), nameof(SceneDraft),
    };

    private void NotifyMaterial()
    {
        foreach (string name in MaterialProperties) OnPropertyChanged(name);
        _sceneStroke?.Refresh();
    }
}
