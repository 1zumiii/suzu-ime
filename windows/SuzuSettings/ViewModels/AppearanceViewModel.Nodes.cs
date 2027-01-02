using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>一种效果现在的样子：没有、自己设的、从别处跟随来的、明确关掉的。</summary>
public enum EffectState { None, Own, Inherited, Off }

/// <summary>五种文字的属性和效果。有哪些属性由 <see cref="NodeTable"/> 决定，与 Mac 相同。</summary>
public sealed partial class AppearanceViewModel
{
    private const string SharedGroup = "所有状态共用";
    private const double GlowSizeDefault = 4;

    // ---------------------------------------------------------------- 状态

    /// <summary>候选词看的是选中状态。底板和候选文字在两个状态下是两个元素，跟着换。</summary>
    [ObservableProperty]
    private bool _itemActive;

    /// <summary>翻页箭头看的是不能翻时的样子。</summary>
    [ObservableProperty]
    private bool _pagerDisabled;

    partial void OnItemActiveChanged(bool value)
    {
        if (SelectedElement is CanvasElement.Card or CanvasElement.Highlight) SelectedElement = value ? CanvasElement.Highlight : CanvasElement.Card;
        if (SelectedElement is CanvasElement.Text or CanvasElement.HighlightText) SelectedElement = value ? CanvasElement.HighlightText : CanvasElement.Text;
        OnPropertyChanged(nameof(ElementFields));
        OnPropertyChanged(nameof(NodeState));
    }

    partial void OnPagerDisabledChanged(bool value)
    {
        OnPropertyChanged(nameof(ElementFields));
        OnPropertyChanged(nameof(NodeState));
    }

    /// <summary>选中的元素对应哪一种文字、哪个状态；不是这五种文字时为空。</summary>
    private (string Id, string State) Node => SelectedElement switch
    {
        CanvasElement.Text or CanvasElement.HighlightText => ("text", ItemState),
        CanvasElement.Label => ("label", ItemState),
        CanvasElement.Comment => ("comment", ItemState),
        CanvasElement.Marker => ("marker", ItemState),
        CanvasElement.Pager => ("arrow", PagerDisabled ? "disabled" : NodeTable.Normal),
        _ => ("", ""),
    };

    private string ItemState => ItemActive ? "selected" : NodeTable.Normal;

    /// <summary>能切换的两个状态的名字，没有状态的为空。</summary>
    public IReadOnlyList<string> StateNames => Node.Id switch
    {
        "" when SelectedElement is CanvasElement.Card or CanvasElement.Highlight => new[] { "默认", "选中" },
        "" => Array.Empty<string>(),
        "arrow" => new[] { "可用", "禁用" },
        _ => new[] { "默认", "选中" },
    };

    public int StateIndex
    {
        get => (SelectedElement == CanvasElement.Pager ? PagerDisabled : ItemActive) ? 1 : 0;
        set
        {
            if (value < 0 || StateNames.Count == 0) return;   // 换列表时会短暂给 -1
            if (SelectedElement == CanvasElement.Pager) PagerDisabled = value == 1;
            else ItemActive = value == 1;
        }
    }

    /// <summary>选中的元素正在调哪种状态，true 是选中或不可翻页；没有状态之分时为 null。</summary>
    public bool? NodeState => SelectedElement switch
    {
        CanvasElement.Label or CanvasElement.Comment or CanvasElement.Marker => ItemActive,
        CanvasElement.Pager => PagerDisabled,
        _ => null,
    };

    /// <summary>在画布上点中：点的是哪个候选里的，就看哪个状态。</summary>
    public void Select(CanvasTarget target, bool? state)
    {
        Select(target);
        if (state is not { } on || NodeState == null) return;
        if (target.Element == CanvasElement.Pager) PagerDisabled = on;
        else ItemActive = on;
    }

    // ---------------------------------------------------------------- 效果

    /// <summary>已经加上的效果，值全是 0 也留着，移除才消失。只在这次打开期间记得，换主题后按文件里的值算。</summary>
    private readonly HashSet<string> _keptEffects = new();

    public string EffectTitle(string id) => id switch
    {
        "glow" => Node.Id.Length > 0 ? "外发光" : "发光",
        "gradient" => "渐变",
        "texture" => "纹理",
        "reflect" => "反光",
        "outline" => "描边",
        "shadow" => "投影",
        "glass" => "玻璃覆层",
        "inner_glow" => "内发光",
        "inner_shadow" => "内阴影",
        "blur" => "模糊",
        "sheen" => "玻璃高光",
        "bloom" => "泛光",
        "contact" => "接触阴影",
        "environment" => "环境反射",
        "emphasis" => "强调效果",
        "tremble" => "震颤",
        "breathe" => "呼吸",
        "sway" => "摆动",
        "turn" => "旋转动画",
        "refract" => "透光材质",
        "react" => "旋转过渡",
        "soft_shadow" => "柔和阴影",
        "ring_glow" => "外发光",
        "trail" => "拖尾",
        "light" => "内置光源",
        "scroll" => "自动滚动",
        "overlay" => "颜色叠加",
        "scanlines" => "扫描线",
        "noise" => "噪点",
        "sweep" => "扫光",
        "pixelate" => "像素化",
        "hdr" => "高动态范围",
        "selected_look" => "选中样式",
        "on_appear" => "出现动画",
        "on_select" => "切换动画",
        "on_page" => "翻页动画",
        "states" => "状态机",
        "route" => "路径动画",
        "stretch" => "伸缩",
        _ => "抬升",
    };

    /// <summary>选中的元素可以有的效果。</summary>
    public IReadOnlyList<string> Effects => Node.Id.Length == 0 ? BoxEffects : NodeTable.Modules.Where(m => m.Extra).Select(m => m.Id).ToList();

    public EffectState EffectOf(string effect)
    {
        if (Node.Id.Length == 0) return HasBoxEffect(effect) ? EffectState.Own : EffectState.None;
        IReadOnlyList<NodeParam> all = EffectParams(effect);
        if (all.Count == 0) return EffectState.None;
        bool own = all.Any(p => IsSet(p.Key));
        if (all.FirstOrDefault(p => p.IsColor) is not { } color) return own || _keptEffects.Contains(KeptName(effect)) ? EffectState.Own : EffectState.None;
        if (T(color.Key) == "none") return EffectState.Off;
        if (!HasColor(color)) return EffectState.None;
        return own ? EffectState.Own : EffectState.Inherited;
    }

    /// <summary>写在效果标题旁边：跟随谁，或两个状态共用。</summary>
    public string EffectNote(string effect) => Node.Id.Length == 0 ? "" : EffectOf(effect) switch
    {
        EffectState.Inherited => Node.Id == "text" ? "跟随默认状态" : "跟随候选文字",
        EffectState.Own when EffectShared(effect) => SharedGroup,
        _ => "",
    };

    /// <summary>去掉自己的设置后，会从别处跟随来同一种效果。</summary>
    public bool EffectInherits(string effect) =>
        Node.Id.Length > 0 && EffectParams(effect).FirstOrDefault(p => p.IsColor) is { } color && NodeTable.Find(color.Follow) is { } from && HasColor(from);

    public void AddEffect(string effect)
    {
        if (EffectOf(effect) != EffectState.None) return;
        if (Node.Id.Length == 0)
        {
            SetBoxEffect(effect, true);
            return;
        }
        _keptEffects.Add(KeptName(effect));
        if (effect == "glow")
        {
            string text = ElementFields.FirstOrDefault(f => f.Param == "color")?.Get() as string ?? SceneMarkerColor;   // 只读场景里没有标记的颜色这一项
            foreach (NodeParam p in EffectParams(effect))
                SetX(p.Key, p.IsColor ? GlowStart(text) : p.Id == "glow_size" ? GlowSizeDefault : 1.0, save: false);
            ScheduleSave();
        }
        else if (effect == "outline") SetGroup(effect, ("width", 1.0));
        else if (effect is "shadow" or "inner_shadow" or "inner_glow") SetGroup(effect);
        else if (effect == "blur") SetX(EffectParams(effect)[0].Key, 1.0);
        OnPropertyChanged(nameof(ElementChanged));
    }

    /// <summary>移除：跟随来的要明确关掉，自己加的删干净。</summary>
    public void RemoveEffect(string effect)
    {
        if (Node.Id.Length == 0) SetBoxEffect(effect, false);
        else ClearEffect(effect, off: EffectInherits(effect));
    }

    public void FollowEffect(string effect) => ClearEffect(effect, off: false);

    private void ClearEffect(string effect, bool off)
    {
        IReadOnlyList<NodeParam> all = EffectParams(effect);
        if (all.Count == 0) return;
        _keptEffects.Remove(KeptName(effect));
        bool changed = false;
        for (int i = 0; i < all.Count; i++)
            changed |= SetX(all[i].Key, all[i].IsColor && off ? "none" : AppearanceExtras.DefaultOf(all[i].Key), save: false);
        if (changed) ScheduleSave();
        OnPropertyChanged(nameof(ElementChanged));
    }

    /// <summary>这个状态没有单独一份的（如偏移），用平时的那份，两个状态一起改。</summary>
    private IReadOnlyList<NodeParam> EffectParams(string effect)
    {
        IReadOnlyList<string> ids = NodeTable.Modules.First(m => m.Id == effect).Params;
        string state = EffectShared(effect) ? NodeTable.Normal : Node.State;
        return ids.Select(id => NodeTable.Find(Node.Id, state, id)).OfType<NodeParam>().ToList();
    }

    private bool EffectShared(string effect) =>
        Node.State != NodeTable.Normal && NodeTable.Modules.First(m => m.Id == effect).Params.All(id => NodeTable.Find(Node.Id, Node.State, id) == null);

    private string KeptName(string effect) => Node.Id.Length == 0 ? $"{SelectedElement}/{(PartKind == ScenePartKind.None ? "" : SelectedPart)}/{effect}" : $"{Node.Id}/{(EffectShared(effect) ? NodeTable.Normal : Node.State)}/{effect}";

    /// <summary>顺着跟随关系找到自己设过的那个键。</summary>
    private string? SetKey(NodeParam p) => IsSet(p.Key) ? p.Key : NodeTable.Find(p.Follow) is { } from ? SetKey(from) : null;

    private bool HasColor(NodeParam p) => SetKey(p) is { } key && T(key) is not ("" or "none");

    /// <summary>刚加上发光时的颜色：深色字垫浅光，浅色字用自己的颜色。</summary>
    private static string GlowStart(string text)
    {
        return !AppearanceHex.TryParse(text, out uint c) || IsDark(text) ? "#FFFFFF" : $"#{c:X6}";
    }

    private static bool IsDark(string text) =>
        AppearanceHex.TryParse(text, out uint c) && 0.299 * (c >> 16) + 0.587 * ((c >> 8) & 0xFF) + 0.114 * (c & 0xFF) < 127.5;

    // ---------------------------------------------------------------- 属性栏的字段

    private IEnumerable<ElementField> NodeFields()
    {
        var (node, state) = Node;
        List<ElementField> shared = new(), effects = new();
        foreach (NodeModule m in NodeTable.Modules)
        {
            if (m.Extra)
            {
                effects.AddRange(m.Id == "outline" ? TextStrokeFields().Select(f => InEffect(f, m.Id)) : m.Id is "shadow" or "inner_shadow" or "inner_glow" ? GroupEffectFields(m.Id).Select(f => InEffect(f, m.Id)) : EffectParams(m.Id).Select(p => EffectField(m.Id, p)));
                continue;
            }
            if (m.Id == "color")
            {
                foreach (ElementField f in TextFillFields(NodeField(NodeTable.Find(node, state, "color")!, ""), FollowsTextField(node, state))) yield return f;
                continue;
            }
            foreach (string id in m.Params)
            {
                if (NodeTable.Find(node, state, id) is { } own)
                {
                    if (NodeField(own, "") is { } field) yield return field;
                }
                else if (NodeTable.Find(node, NodeTable.Normal, id) is { } plain && NodeField(plain, SharedGroup) is { } both) shared.Add(both);
            }
        }
        foreach (ElementField f in shared) yield return f;
        foreach (ElementField f in In(EffectSection, effects)) yield return f;
    }

    private static string ParamTitle(string id) => id switch
    {
        "color" or "glow_color" => "颜色",
        "letter_spacing" => "字间距",
        "blur" => "模糊",
        "font" => "字体",
        "size" => "字号",
        "weight" => "字重",
        "scale" or "glow_size" => "大小",
        "stroke" => "线宽",
        "spacing" => "间距",
        "glow_strength" => "强度",
        "offset_x" => "X 轴偏移",
        "offset_y" => "Y 轴偏移",
        _ => id,
    };

    private ElementField? NodeField(NodeParam p, string group)
    {
        ElementField? f = p.Key switch
        {
            "color_text" => PlainColor("颜色", "text"),
            "color_highlight_text" => PlainColor("颜色", "highlight_text"),
            "color_label" => PlainColor("颜色", "label"),
            "color_comment" => PlainColor("颜色", "comment"),
            "color_marker" => SceneActive ? SceneColor("marker", () => SceneMarkerColor) : OwnColor("颜色", p.Key, () => IsCustomTheme ? DisplayColors.Comment : DisplayColors.Text),
            "color_pager" => OwnColor("颜色", p.Key, () => PagerDisplayColor),
            "color_disabled_pager" => KeyColor(p, () => PagerDisplayColor),
            _ when p.IsColor => OwnColor("颜色", p.Key, () => DisplayColors.HighlightText),
            "font_family" => MainFont(),
            _ when p.Id == "font" => Font(p.Key),
            _ when p.Id == "italic" => Italic(p.Key),
            "font_size" => Slider(p, () => FontSize, v => FontSize = v),
            "label_font_size" => Slider(p, () => LabelFontSize, v => LabelFontSize = v),
            "font_weight" => Slider(p, () => TextWeight, v => TextWeight = v),
            "highlight_font_weight" => HighlightWeightField(),
            "label_font_weight" => Slider(p, () => LabelWeight),
            "comment_font_weight" => Slider(p, () => IsSet(p.Key) ? N(p.Key) : TextWeight),
            "pager_font_weight" => Slider(p, () => PagerWeight),
            "highlight_font_size" => Slider(p, () => IsSet(p.Key) ? N(p.Key) : FontSize),
            "comment_font_size" => Slider(p, () => IsSet(p.Key) ? N(p.Key) : FontSize * 0.75),
            "pager_font_size" => Slider(p, () => IsSet(p.Key) ? N(p.Key) : LabelFontSize),
            "label_spacing" or "comment_spacing" => Slider(p, () => IsSet(p.Key) ? N(p.Key) : 4),
            "pager_gap" => Slider(p, () => IsSet(p.Key) ? N(p.Key) : ShownPagerGap),
            _ => Slider(p, null),
        };
        if (f == null) return null;
        f.Param = p.Id;
        f.Group = group;
        f.Advanced = p.Id is "letter_spacing" or "offset_x" or "offset_y";
        if (p.Id is "offset_x" or "offset_y") f.Axis = p.Id == "offset_x" ? new("位置偏移", "X", AxisTone.X) : new("位置偏移", "Y", AxisTone.Y);
        return f;
    }

    private double _shownPagerGap;

    /// <summary>画布量出来的箭头间距，没单独设时显示它。</summary>
    public double ShownPagerGap
    {
        get => _shownPagerGap;
        set => SetProperty(ref _shownPagerGap, Math.Round(Math.Max(0, value) * 2) / 2);
    }

    /// <summary>get 是没设时也能用的实际值，null 表示默认值本身就有意义；set 只给一直有自己的值的几项。</summary>
    private ElementField Slider(NodeParam p, Func<double>? get, Action<double>? set = null)
    {
        double k = p.Unit == "%" ? 100 : 1;
        string unit = p.Unit == "pt" && p.Id != "size" ? "px" : p.Unit;   // 只有字号按磅，长度都是 px
        Func<double> value = get ?? (() => N(p.Key));
        return new()
        {
            Title = ParamTitle(p.Id), Minimum = p.Minimum * k, Maximum = p.Maximum * k, Step = p.Step * k, Unit = unit, Follows = get != null && set == null,
            Get = () => Math.Round(value() * k, 2),
            Set = v =>
            {
                double to = Math.Round((double)v / k, 4);
                if (set != null) set(to);
                else SetNumber(p.Key, to);
            },
            IsSet = set != null ? null : () => IsSet(p.Key),
            Reset = set != null ? null : () => ResetKey(p.Key),
        };
    }

    /// <summary>不受场景配色影响、直接存在外观文件里的颜色。</summary>
    private ElementField KeyColor(NodeParam p, Func<string> shown, Action? changed = null) => new()
    {
        Title = "颜色", Kind = ElementFieldKind.Color, Follows = true,
        Get = () => IsSet(p.Key) && T(p.Key) != "none" ? T(p.Key) : shown(),
        Set = v =>
        {
            string? norm = AppearanceHex.Normalize((string)v);
            bool changedNow = false;
            if (norm != null && (IsSet(p.Key) || norm != shown())) changedNow = SetX(p.Key, norm);   // 打开取色器时会回填当前值
            if (changedNow) changed?.Invoke();
        },
        IsSet = () => IsSet(p.Key), Reset = () => ResetKey(p.Key),
    };

    /// <summary>发光换了颜色，强度却还跟着别处很淡的光时，换什么颜色都看不出来：改用自己的 100%。</summary>
    private void ShowGlow()
    {
        if (EffectParams("glow").FirstOrDefault(p => p.Id == "glow_strength") is { } p && !IsSet(p.Key) && SetKey(p) is { } from && N(from) < 1) SetX(p.Key, 1.0);
    }

    private ElementField EffectField(string effect, NodeParam p)
    {
        ElementField f = p.Id switch
        {
            "glow_color" => KeyColor(p, () => HasColor(p) ? T(SetKey(p)!) : "#FFFFFF", ShowGlow),
            "glow_size" => Slider(p, () => SetKey(p) is { } key ? N(key) : GlowSizeDefault),
            "glow_strength" => Slider(p, () => SetKey(p) is { } key ? N(key) : 1),
            _ => Slider(p, null),
        };
        f.Param = p.Id;
        return InEffect(f, effect);
    }

    private ElementField InEffect(ElementField f, string effect)
    {
        f.Effect = effect;
        f.Group = EffectTitle(effect);
        return When(KeepAtZero(f, effect), () => EffectOf(effect) is EffectState.Own or EffectState.Inherited);
    }

    /// <summary>颜色跟随同状态的候选文字。候选文字自己、箭头和默认状态的标记没有这一项。</summary>
    private ElementField? FollowsTextField(string node, string state)
    {
        if (node is "text" or "arrow") return null;
        if (state != NodeTable.Normal)
        {
            string key = $"color_highlight_{node}";
            return new()
            {
                Title = "跟随候选文字", Kind = ElementFieldKind.Toggle, Get = () => !OwnColorSet(key),
                Set = v =>
                {
                    if ((bool)v) ResetKey(key);
                    else if (!OwnColorSet(key)) SetColor(key, DisplayColors.HighlightText);
                },
            };
        }
        if (node == "marker") return null;
        string from = $"{node}_color_from";
        return new()
        {
            Title = "跟随候选文字", Kind = ElementFieldKind.Toggle, Get = () => FollowsText(from), Set = v => SetFollowsText(from, (bool)v),
            IsSet = () => FollowsText(from), Reset = () => SetFollowsText(from, false),
        };
    }

    /// <summary>内置配色和场景自己的配色不看这一项。</summary>
    private bool FollowsText(string key) => IsCustomTheme && OwnSceneColors() == null && T(key) == "text";

    /// <summary>自己的颜色照样存着，关掉跟随就回来。</summary>
    private void SetFollowsText(string key, bool on)
    {
        if (on == FollowsText(key)) return;
        if (on)
        {
            AdoptSceneColors();
            if (!IsCustomTheme) _customColors = BuiltinColors();
            SetX(key, "text", save: false);
            Theme = "custom";
        }
        else SetX(key, "own", save: false);
        OnColorsChanged();
        ScheduleSave();
    }

    /// <summary>序号和注释设成跟随时，换成候选文字的颜色。</summary>
    private AppearanceColors WithFollowing(AppearanceColors c) => !IsCustomTheme ? c : c with
    {
        Label = T("label_color_from") == "text" ? c.Text : c.Label,
        Comment = T("comment_color_from") == "text" ? c.Text : c.Comment,
    };
}
