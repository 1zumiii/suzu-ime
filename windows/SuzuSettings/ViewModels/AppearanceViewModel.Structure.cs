using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>绘境“场景结构”里的一行。</summary>
public sealed partial class StructureItem : ObservableObject
{
    private readonly Action<bool>? _setShown;

    public StructureItem(CanvasElement element, string name, string glyph, bool isGroup = false, Action<bool>? setShown = null)
    {
        Element = Role = element;
        Name = name;
        Glyph = glyph;
        IsGroup = isGroup;
        _setShown = setShown;
    }

    /// <summary>现在是哪个元素。候选词的底板和文字随状态换，边框随种类换。</summary>
    public CanvasElement Element { get; internal set; }

    /// <summary>建好时的元素，不随状态变。</summary>
    internal CanvasElement Role { get; }

    /// <summary>场景里的部件是哪一个。</summary>
    public ScenePartId Part { get; init; }
    public CanvasTarget Target => new(Element, Part);

    public string Name { get; }
    public string Glyph { get; }

    /// <summary>候选框、候选词、翻页、场景、装饰这一级；其余是它们的子元素。</summary>
    public bool IsGroup { get; }

    /// <summary>场景部件里标出候选框在哪一层的那一行：不能选，也不能拖。</summary>
    public bool IsDivider { get; init; }

    /// <summary>可以上下拖动来改前后。灯光没有前后。</summary>
    public bool CanDrag => Part.Kind is ScenePartKind.Model or ScenePartKind.Ring or ScenePartKind.Halo or ScenePartKind.Sprite or ScenePartKind.Particles;

    /// <summary>可以单独隐藏。底板、边框、候选文字和序号不能，所以没有眼睛。</summary>
    public bool CanHide => _setShown != null;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(EyeName))]
    private bool _shown = true;

    /// <summary>名称后面的小字，例如“未设置”、当前场景的名字。</summary>
    [ObservableProperty]
    private string _detail = "";

    public string EyeName => (Shown ? "隐藏" : "显示") + (char.IsAscii(Name[0]) ? " " : "") + Name;

    /// <summary>列表行没有单独设名称时，读屏软件念的是这个。</summary>
    public override string ToString() => Name;

    public void Toggle() => _setShown?.Invoke(!Shown);
}

/// <summary>绘境的场景大纲。</summary>
public sealed partial class AppearanceViewModel
{
    private IReadOnlyList<StructureItem>? _structure;

    /// <summary>每行一个元素；场景下面接着列出它的部件。</summary>
    public IReadOnlyList<StructureItem> Structure
    {
        get
        {
            if (_structure != null)
            {
                foreach (StructureItem i in _structure) i.Element = ElementOf(i.Role);
                return _structure;
            }
            _structure = BuildStructure();
            RefreshStructure();
            PropertyChanged += (_, e) =>
            {
                if (e.PropertyName is null or "" or nameof(ShowComment) or nameof(ShowCommentText) or nameof(ShowModelBadge) or nameof(ShowPreedit) or nameof(ShowAiBadge)
                    or nameof(ShowPagination) or nameof(DecorationsEnabled) or nameof(SceneSummary)
                    or nameof(PartShown))
                {
                    RefreshStructure();
                }
            };
            return Structure;
        }
    }

    private CanvasElement ElementOf(CanvasElement role) => role switch
    {
        CanvasElement.Card => ItemActive ? CanvasElement.Highlight : role,
        CanvasElement.Text => ItemActive ? CanvasElement.HighlightText : role,
        CanvasElement.Base => (SelectedElement is CanvasElement.Base or CanvasElement.Frame ? Border : BorderInUse) == BorderKind.Image ? CanvasElement.Frame : role,
        _ => role,
    };

    // ---------------------------------------------------------------- 场景部件的前后

    private IReadOnlyList<StructureItem>? _sceneRows;
    private int _boxRow = -1;

    /// <summary>场景部件，灯光在上，其余从前到后，中间插一行标出候选框在哪一层。没有能分前后的部件时不插。</summary>
    public IReadOnlyList<StructureItem> SceneRows
    {
        get
        {
            if (_sceneRows != null) return _sceneRows;
            List<StructureItem> rows = Structure.Where(i => i.Role == CanvasElement.ScenePart).ToList();
            if (rows.Any(i => i.CanDrag))
            {
                int above = _scene!.Layers.TakeWhile(p => p.Kind != ScenePartKind.None).Count();
                rows.Insert(rows.Count(i => !i.CanDrag) + above, new(CanvasElement.Overall, "候选框", "\uE737") { IsDivider = true });
            }
            return _sceneRows = rows;
        }
    }

    /// <summary>场景部件可以上下拖动来改前后。</summary>
    public bool CanReorderLayers => SceneEditable && SceneRows.Any(i => i.CanDrag);

    /// <summary>把部件放到第 row 层。0 是最前，候选框那一行也算一层，灯光不算。</summary>
    public void PlaceLayer(StructureItem item, int row)
    {
        if (item.CanDrag && row >= 0 && CanReorderLayers) ChangeLayers(s => s.Place(item.Part, row));
    }

    private void NotifySelection() => OnPropertyChanged(nameof(SelectedElementIndex));

    /// <summary>灯光在上，其余从前到后。</summary>
    private IEnumerable<ScenePartId> SceneParts => !SceneActive || _scene == null ? Array.Empty<ScenePartId>()
        : _scene.Parts.Where(p => p.Kind == ScenePartKind.Light).Concat(_scene.Layers.Where(p => p.Kind != ScenePartKind.None));

    /// <summary>部件变了才换列表，免得每次改动都重置滚动位置。</summary>
    private void RebuildStructure()
    {
        if (_structure == null) return;
        IReadOnlyList<StructureItem> next = BuildStructure();
        int box = SceneActive && _scene != null ? _scene.Layers.TakeWhile(p => p.Kind != ScenePartKind.None).Count() : 0;
        if (box == _boxRow && next.Select(Key).SequenceEqual(_structure.Select(Key))) return;
        _boxRow = box;
        _structure = next;
        _sceneRows = null;
        _elementNames = null;
        RefreshStructure();
        OnPropertyChanged(nameof(Structure));
        OnPropertyChanged(nameof(ElementNames));
        NotifySelection();

        static (CanvasElement, ScenePartId, string) Key(StructureItem i) => (i.Role, i.Part, i.Name);
    }

    private IReadOnlyList<StructureItem> BuildStructure()
    {
        var items = new List<StructureItem>
        {
            new(CanvasElement.Overall, "候选框", "\uE737", isGroup: true),
            new(CanvasElement.Panel, "背景", "\uE739"),
            new(CanvasElement.Base, "边框", "\uE7A8"),
            new(CanvasElement.Preedit, "拼音串", "\uE765", setShown: v => ShowPreedit = v),
            new(CanvasElement.AiBadge, "AI 状态", "\uE945", setShown: v => ShowAiBadge = v),
            new(CanvasElement.Item, "候选词", "\uE8FD", isGroup: true),
            new(CanvasElement.Card, "底板", "\uE73B"),
            new(CanvasElement.Text, "候选文字", "\uE8D2"),
            new(CanvasElement.Label, "序号", "\uE8FD"),
            new(CanvasElement.Comment, "注释", "\uE90A", setShown: v => CommentShown = v),
            new(CanvasElement.Marker, "AI 标记", "\uE734", setShown: v => MarkerShown = v),
            new(CanvasElement.Pages, "翻页", "\uE8AB", isGroup: true, setShown: v => ShowPagination = v),
            new(CanvasElement.PagerPlate, "底板", "\uE73B"),
            new(CanvasElement.Pager, "箭头", "\uE76C"),
            new(CanvasElement.Scene, "场景", "\uE706", isGroup: true),
        };
        items.AddRange(SceneParts.Select(p => new StructureItem(CanvasElement.ScenePart, _scene!.NameOf(p), PartGlyph(p.Kind),
            setShown: v => SetPartShown(p, v)) { Part = p }));
        items.AddRange(new StructureItem[]
        {
            new(CanvasElement.Decor, "装饰", "\uE790", isGroup: true, setShown: v => DecorationsEnabled = v),
            new(CanvasElement.Background, "背景图片", "\uE8B9"),
            new(CanvasElement.Widget, "挂件", "\uE76E"),
        });
        return items;
    }

    private static string PartGlyph(ScenePartKind kind) => kind switch
    {
        ScenePartKind.Light => "\uEA80",
        ScenePartKind.Model => "\uE7B8",
        ScenePartKind.Ring => "\uEA3A",
        ScenePartKind.Sprite => "\uE91B",
        ScenePartKind.Particles => "\uF4A5",
        _ => "\uEA3B",
    };

    private void RefreshStructure()
    {
        foreach (StructureItem i in _structure!)
        {
            i.Shown = i.Element switch
            {
                CanvasElement.Comment => CommentShown,
                CanvasElement.Marker => MarkerShown,
                CanvasElement.Preedit => ShowPreedit,
                CanvasElement.AiBadge => ShowAiBadge,
                CanvasElement.Pages => ShowPagination,
                CanvasElement.Decor => DecorationsEnabled,
                CanvasElement.ScenePart => _scene?.IsHidden(i.Part) != true,
                _ => true,
            };
            i.Detail = i.Element switch
            {
                CanvasElement.Scene => SceneSummary,
                CanvasElement.ScenePart when !i.Name.StartsWith(SceneDocument.KindName(i.Part.Kind)) => SceneDocument.KindName(i.Part.Kind),
                CanvasElement.AiBadge when ShowAiBadge && !ShowPreedit => "随拼音串显示",
                CanvasElement.Background => BackgroundSummary,
                CanvasElement.Widget => WidgetSummary,
                _ => "",
            };
        }
    }

    /// <summary>面板右上角的加号：导入一张图片作为背景、挂件或边框。个性装饰关着时先打开，导入不成再关回去。</summary>
    public async Task AddImageAsync(CanvasElement element, string path)
    {
        if (!_loaded || SkinBusy) return;
        bool wasOff = !DecorationsEnabled;
        if (wasOff) DecorationsEnabled = true;
        string before = ImageOf(element);
        switch (element)
        {
            case CanvasElement.Background: await ImportBackgroundAsync(path); break;
            case CanvasElement.Widget: await ImportWidgetAsync(path); break;
            case CanvasElement.Frame:
                FrameModeIndex = 0;
                await ImportFrameAsync(path);
                break;
            default: throw new ArgumentOutOfRangeException(nameof(element));
        }
        if (ImageOf(element) != before) SelectedElement = element;
        else if (wasOff) DecorationsEnabled = false;
    }

    private string ImageOf(CanvasElement element) => element switch
    {
        CanvasElement.Background => T("background_image"),
        CanvasElement.Widget => T("widget_image"),
        _ => T("frame_image"),
    };

    /// <summary>动画标签里有东西可调。</summary>
    public bool HasMotionSettings => SceneMoves || HasBackground;
    public bool NoMotionSettings => !HasMotionSettings;
}
