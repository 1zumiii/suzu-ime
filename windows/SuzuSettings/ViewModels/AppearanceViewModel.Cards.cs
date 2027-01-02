using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>卡片图标的颜色：形状和运动用主题色，光用暖色，表面和影子用青色。</summary>
public enum CardTone { Accent, Warm, Cool }

/// <summary>
/// 属性栏里的一张卡片。Title 为空的没有标题栏，也不能收起；Fold 是收在 FoldTitle 下面、默认不展开的几项；
/// Effect 是能移除的效果；Action 不小于 0 的可以试播，见 <see cref="AppearanceViewModel.PlayAction"/>。
/// </summary>
public sealed record InspectorCard(string Title, string Glyph, CardTone Tone)
{
    public string Effect { get; init; } = "";
    public Func<string>? TitleNow { get; init; }
    public string FoldTitle { get; init; } = "高级";

    /// <summary>记住“高级”展开与否用的名字。</summary>
    public string FoldKey { get; init; } = "";
    public int Action { get; init; } = -1;
    public List<ElementField> Rows { get; } = new();
    public List<ElementField> Fold { get; } = new();

    public IEnumerable<ElementField> All => Rows.Concat(Fold);

    /// <summary>只有一行名字的效果。</summary>
    public bool Bare => Rows.Count == 1 && Rows[0].Kind == ElementFieldKind.Mark;
}

/// <summary>属性栏的两个页签，数字是各自已经加上的效果。</summary>
public readonly record struct InspectorTabs(string First, int FirstCount, string Second, int SecondCount);

/// <summary>“添加效果”菜单里的一段。</summary>
public sealed record EffectMenuGroup(string Title, IReadOnlyList<string> Effects);

/// <summary>属性栏的标题、页签和卡片。分法和名称与 Mac 的 StudioInspector、StudioVectorRows 相同。</summary>
public sealed partial class AppearanceViewModel
{
    // ---------------------------------------------------------------- 标题

    /// <summary>选中的图层，标题、图标和眼睛都取自它。</summary>
    public StructureItem? SelectedLayer => SelectedRow;

    public string InspectorBreadcrumb => SelectedElement switch
    {
        CanvasElement.Overall => "候选框 › 整体",
        CanvasElement.Panel => "候选框 › 背景",
        CanvasElement.Base or CanvasElement.Frame => "候选框 › 边框",
        CanvasElement.Preedit => "候选框 › 拼音串",
        CanvasElement.AiBadge => "候选框 › AI 状态",
        CanvasElement.Item => "候选词 › 整体",
        CanvasElement.Card or CanvasElement.Highlight => "候选词 › 底板",
        CanvasElement.Text or CanvasElement.HighlightText => "候选词 › 文字",
        CanvasElement.Label => "候选词 › 序号",
        CanvasElement.Comment => "候选词 › 注释",
        CanvasElement.Marker => "候选词 › AI 标记",
        CanvasElement.Pages => "翻页 › 整体",
        CanvasElement.PagerPlate => "翻页 › 底板",
        CanvasElement.Pager => "翻页 › 箭头",
        CanvasElement.Scene => "环境与后期 › 场景",
        CanvasElement.ScenePart when PartKind != ScenePartKind.None => "场景部件 › " + SceneDocument.KindName(PartKind),
        CanvasElement.Decor => "装饰图片 › 总开关",
        CanvasElement.Background => "装饰图片 › 背景图片",
        CanvasElement.Widget => "装饰图片 › 挂件",
        _ => "点击画布或大纲中的元素进行编辑",
    };

    // ---------------------------------------------------------------- 页签

    /// <summary>同一个元素的两种状态、同一种部件算一个：共用正在看的页签，以及“高级”展开与否。</summary>
    public string InspectorKey => SelectedElement switch
    {
        CanvasElement.Text or CanvasElement.HighlightText => "text",
        CanvasElement.Card or CanvasElement.Highlight => "plate",
        CanvasElement.ScenePart => PartKind.ToString(),
        _ => SelectedElement.ToString(),
    };

    private (string Key, int Page) _inspectorPage = ("", 0);

    /// <summary>正在看第几页。换成别的元素时回到第一页。</summary>
    public int InspectorPage
    {
        get => InspectorTabs != null && _inspectorPage.Key == InspectorKey ? _inspectorPage.Page : 0;
        set
        {
            if (value < 0 || value == InspectorPage) return;
            _inspectorPage = (InspectorKey, value);
            OnPropertyChanged(nameof(InspectorPage));
        }
    }

    /// <summary>只有一页的元素没有页签。</summary>
    public InspectorTabs? InspectorTabs
    {
        get
        {
            bool board = SceneActive && HasMaterial;
            return SelectedElement switch
            {
                CanvasElement.ScenePart => new("属性", Added(0), "动画", Added(1)),
                CanvasElement.Panel => new("基础", 0, "效果", Added(1)),
                CanvasElement.Highlight when HasHighlightBoard => new("基础", 0, "效果", Added(1)),
                CanvasElement.Card or CanvasElement.PagerPlate when board => new("基础", 0, "效果", Added(1)),
                CanvasElement.Base when Border == BorderKind.Solid && board => new("基础", 0, "效果", Added(1)),
                CanvasElement.Scene when SceneActive => new("环境", 0, "后期", Added(1)),
                CanvasElement.Item when SceneActive && !ScenePours => new("布局", 0, "动画", Added(1)),
                _ when Node.Id.Length > 0 => new("排版", 0, "效果", Added(1)),
                _ => null,
            };
        }
    }

    private int Added(int page) => Effects.Count(e => EffectOf(e) != EffectState.None && PageOf(e) == page);

    private static readonly HashSet<string> MotionEffects = new()
        { "turn", "react", "trail", "breathe", "sway", "on_appear", "on_select", "on_page", "states", "route", "selected_look" };

    /// <summary>部件的效果按是不是动画分在两页，其余元素的效果都在第二页。</summary>
    private int PageOf(string effect) => SelectedElement != CanvasElement.ScenePart || MotionEffects.Contains(effect) ? 1 : 0;

    /// <summary>这张卡片现在在哪一页。</summary>
    public int PageOf(InspectorCard card) => InspectorTabs == null ? 0 : card.Title is EmitSection or FlySection ? 1 : card.Effect.Length == 0 ? 0 : PageOf(card.Effect);

    // ---------------------------------------------------------------- 添加效果

    /// <summary>这一页最下面那个按钮的文字，没有能加的效果的页为空。</summary>
    public string AddEffectTitle => (SelectedElement, InspectorPage) switch
    {
        (CanvasElement.ScenePart, 0) => "添加光影效果",
        (CanvasElement.ScenePart, _) => "添加动画",
        (CanvasElement.Background, _) => "添加背景效果",
        (_, 0) => "",
        (CanvasElement.Panel, _) => "添加背景效果",
        (CanvasElement.Highlight, _) => "添加选中底板效果",
        (CanvasElement.Scene, _) => "添加后期效果",
        (CanvasElement.Item, _) => "添加切换动画",
        _ when Node.Id.Length > 0 => "添加文字效果",
        _ => "添加底板效果",
    };

    /// <summary>这一页还没有任何效果时的一句提示。</summary>
    public string NoEffectHint
    {
        get
        {
            if (InspectorPage == 0 || Added(1) > 0) return "";
            return SelectedElement switch
            {
                CanvasElement.ScenePart when PartKind == ScenePartKind.Particles => "",
                CanvasElement.ScenePart => "还没有动画，可添加旋转、摆动、触发动画或状态机。",
                CanvasElement.Scene => "还没有后期效果，可添加泛光、接触阴影、环境反射、像素化或高动态范围。",
                CanvasElement.Item => "还没有切换动画，可添加强调效果或震颤。",
                _ when Node.Id.Length > 0 => "还没有文字效果，可添加描边、外发光、投影等。",
                _ => "还没有添加效果。",
            };
        }
    }

    /// <summary>这一页还能加的效果，按类别分段。</summary>
    public IReadOnlyList<EffectMenuGroup> EffectsToAdd
    {
        get
        {
            if (AddEffectTitle.Length == 0) return Array.Empty<EffectMenuGroup>();
            int page = InspectorPage;
            return Effects.Where(e => EffectOf(e) == EffectState.None && (InspectorTabs == null || PageOf(e) == page))
                .GroupBy(Bucket).OrderBy(g => g.Key.Order).Select(g => new EffectMenuGroup(g.Key.Title, g.ToList())).ToList();
        }
    }

    private (int Order, string Title) Bucket(string effect) => Node.Id.Length > 0 ? (0, "文字效果") : effect switch
    {
        "refract" or "soft_shadow" or "bloom" or "ring_glow" or "light" or "glow" or "reflect" or "glass" or "shadow" or "contact" or "environment" or "hdr" => (1, "光影"),
        "texture" or "outline" or "scanlines" or "noise" or "sweep" or "lift" or "gradient" or "sheen" or "pixelate" or "stretch" or "overlay" => (2, "表面与形状"),
        "turn" or "breathe" or "sway" or "route" or "trail" or "scroll" => (3, "持续动画"),
        "on_appear" or "on_select" or "on_page" or "react" or "selected_look" or "emphasis" or "tremble" => (4, "触发动画"),
        "states" => (5, "状态机"),
        _ => (6, "其他效果"),
    };

    // ---------------------------------------------------------------- 卡片

    private (IReadOnlyList<ElementField>? Fields, IReadOnlyList<InspectorCard> Cards) _cards;

    /// <summary>把 <see cref="ElementFields"/> 分进卡片，两页的都在里面。同一组属性总是给同一份。</summary>
    public IReadOnlyList<InspectorCard> InspectorCards
    {
        get
        {
            IReadOnlyList<ElementField> fields = ElementFields;
            if (!ReferenceEquals(_cards.Fields, fields)) _cards = (fields, DealCards(fields));
            return _cards.Cards;
        }
    }

    private IReadOnlyList<InspectorCard> DealCards(IReadOnlyList<ElementField> fields)
    {
        var all = new List<InspectorCard>();
        var byKey = new Dictionary<string, InspectorCard>();
        foreach (ElementField f in fields)
        {
            string key = CardKey(f);
            if (!byKey.TryGetValue(key, out InspectorCard? card)) all.Add(byKey[key] = card = NewCard(key, f));
            (f.Advanced ? card.Fold : card.Rows).Add(f);
        }
        return all;
    }

    private const string MainCard = "", KindCard = "kind", FineCard = "fine", LastCard = "last";

    private string CardKey(ElementField f)
    {
        if (f.Effect.Length > 0) return "effect:" + f.Effect;
        if (f.Last) return LastCard;
        if (f.Section is MaterialSection or LookSection or EmitSection or FlySection) return f.Section;
        // 文字和场景不常用的几项另成一张，不接在某一张后面
        if (f.Advanced && (Node.Id.Length > 0 || SelectedElement is CanvasElement.Scene or CanvasElement.Preedit or CanvasElement.AiBadge)) return FineCard;
        if (f.Group == SharedGroup) return SharedGroup;
        return SelectedElement == CanvasElement.Base && f.Title == "类型" ? KindCard : MainCard;
    }

    private InspectorCard NewCard(string key, ElementField first)
    {
        string fold = $"高级|{InspectorKey}|{first.Effect}";
        if (first.Effect.Length > 0)
        {
            var (glyph, tone) = EffectIcon(first.Effect);
            return new(first.Group, glyph, tone) { Effect = first.Effect, FoldKey = fold, Action = Array.IndexOf(PlayedEffects, first.Effect) };
        }
        switch (key)
        {
            case KindCard or FineCard or LastCard:
                return new("", "", CardTone.Accent) { FoldKey = fold };
            case MaterialSection:
                return new("材质", "\uE81E", CardTone.Cool) { TitleNow = first.SectionNow, FoldTitle = "表面材质", FoldKey = "表面材质" };
            case LookSection:
                return new(key, "\uE81E", CardTone.Cool) { FoldKey = fold + key };
            case EmitSection:
                return new(key, "\uE768", CardTone.Accent) { FoldKey = fold + key };
            case FlySection:
                return new(key, "\uE8AB", CardTone.Accent) { FoldKey = fold + key };
            case SharedGroup:
                return new(SharedGroup, TextGlyph, CardTone.Accent);
        }
        var (title, icon, color) = SelectedElement switch
        {
            CanvasElement.Panel or CanvasElement.Highlight => ("形状与显示", LayoutGlyph, CardTone.Accent),
            CanvasElement.Item => ("布局与切换", LayoutGlyph, CardTone.Accent),
            CanvasElement.ScenePart => ("变换", "\uE7C2", CardTone.Accent),
            CanvasElement.Scene => ("环境与光照", "\uE706", CardTone.Warm),
            CanvasElement.Preedit or CanvasElement.AiBadge => ("排版与填充", TextGlyph, CardTone.Accent),
            _ when Node.Id.Length > 0 => ("排版与填充", TextGlyph, CardTone.Accent),
            _ => ("", "", CardTone.Accent),
        };
        return new(title, icon, color) { FoldKey = fold };
    }

    private const string TextGlyph = "\uE8E4", LayoutGlyph = "\uED5E";

    /// <summary>下标是 <see cref="PlayAction"/> 的动作。</summary>
    private static readonly string[] PlayedEffects = { "on_appear", "on_select", "on_page" };

    private static (string Glyph, CardTone Tone) EffectIcon(string effect) => effect switch
    {
        "glow" or "ring_glow" or "inner_glow" or "bloom" => ("\uF4A5", CardTone.Warm),
        "light" => ("\uEA80", CardTone.Warm),
        "sheen" or "reflect" or "sweep" or "emphasis" or "hdr" => ("\uE706", CardTone.Warm),
        "environment" => ("\uE774", CardTone.Warm),
        "shadow" or "soft_shadow" or "contact" or "inner_shadow" => ("\uE8C8", CardTone.Cool),
        "refract" or "glass" => ("\uEB42", CardTone.Cool),
        "gradient" or "overlay" => ("\uE790", CardTone.Cool),
        "outline" => ("\uE7A8", CardTone.Cool),
        "texture" or "pixelate" => ("\uE80A", CardTone.Cool),
        "scanlines" or "noise" or "blur" => ("\uE9D9", CardTone.Cool),
        "turn" or "react" => ("\uE7AD", CardTone.Accent),
        "states" => ("\uF003", CardTone.Accent),
        "route" or "trail" or "scroll" => ("\uE816", CardTone.Accent),
        "stretch" or "lift" => ("\uE740", CardTone.Accent),
        "breathe" or "sway" or "tremble" => ("\uE8AB", CardTone.Accent),
        _ => ("\uE768", CardTone.Accent),
    };

    /// <summary>写在“高级”右边：两个状态共用，或者里面有单独设过的。</summary>
    public string FoldNote(InspectorCard card)
    {
        if (card.Fold.Select(f => f.Summary).FirstOrDefault(s => s != null) is { } own) return own();
        if (card.Effect.Length > 0) return "";
        return card.Fold.Any(f => f.Group == SharedGroup) ? SharedGroup : card.Fold.Any(f => f.Changed) ? "已修改" : "";
    }
}
