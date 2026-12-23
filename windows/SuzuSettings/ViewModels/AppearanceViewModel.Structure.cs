using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>绘境“场景结构”里的一行。</summary>
public sealed partial class StructureItem : ObservableObject
{
    private readonly Action<bool>? _setShown;

    public StructureItem(CanvasElement element, string name, string glyph, bool isGroup = false, Action<bool>? setShown = null)
    {
        Element = element;
        Name = name;
        Glyph = glyph;
        IsGroup = isGroup;
        _setShown = setShown;
    }

    public CanvasElement Element { get; }

    /// <summary>场景里的部件是哪一个。</summary>
    public ScenePartId Part { get; init; }
    public CanvasTarget Target => new(Element, Part);

    /// <summary>缩进几级：组为 0，组里的元素为 1。</summary>
    public int Level => IsGroup ? 0 : 1;

    /// <summary>下面有可以收起的行。</summary>
    public bool CanExpand { get; init; }
    public bool Expanded { get; init; }
    public string ExpandName => (Expanded ? "收起" : "展开") + Name;
    public string Name { get; }
    public string Glyph { get; }

    /// <summary>候选窗、场景、个性装饰这一级；其余缩进在它们下面。</summary>
    public bool IsGroup { get; }

    /// <summary>可以单独隐藏。底板、选中框、候选文字和序号不能，所以没有眼睛。</summary>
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

/// <summary>绘境画布下面的面板：场景结构、资源库、动画。</summary>
public sealed partial class AppearanceViewModel
{
    private IReadOnlyList<StructureItem>? _structure;

    /// <summary>每行一个元素，顺序同 <see cref="CanvasElement"/>；场景下面接着列出它的部件。</summary>
    public IReadOnlyList<StructureItem> Structure
    {
        get
        {
            if (_structure != null) return _structure;
            _structure = BuildStructure();
            RefreshStructure();
            PropertyChanged += (_, e) =>
            {
                if (e.PropertyName is null or "" or nameof(ShowComment) or nameof(ShowCommentText) or nameof(ShowModelBadge) or nameof(ShowPreedit) or nameof(ShowAiBadge)
                    or nameof(ShowPagination) or nameof(DecorationsEnabled) or nameof(SceneSummary) or nameof(FrameSummary)
                    or nameof(PartShown))
                {
                    RefreshStructure();
                }
            };
            return _structure;
        }
    }

    /// <summary>场景的部件列在结构里；收起时只剩“场景”一行。只在界面里切换，不保存。</summary>
    [ObservableProperty]
    private bool _sceneExpanded = true;

    partial void OnSceneExpandedChanged(bool value)
    {
        if (!value && SelectedElement == CanvasElement.ScenePart) Select(new(CanvasElement.Scene));
        RebuildStructure();
    }

    private IReadOnlyList<ScenePartId> SceneParts => SceneActive && _scene != null ? _scene.Parts : Array.Empty<ScenePartId>();

    /// <summary>部件或展开状态变了才换列表，免得每次改动都重置滚动位置。</summary>
    private void RebuildStructure()
    {
        if (_structure == null) return;
        IReadOnlyList<StructureItem> next = BuildStructure();
        if (next.Select(Key).SequenceEqual(_structure.Select(Key))) return;
        _structure = next;
        _elementNames = null;
        RefreshStructure();
        OnPropertyChanged(nameof(Structure));
        OnPropertyChanged(nameof(ElementNames));
        OnPropertyChanged(nameof(SelectedElementIndex));

        static (CanvasTarget, string, bool, bool) Key(StructureItem i) => (i.Target, i.Name, i.CanExpand, i.Expanded);
    }

    private IReadOnlyList<StructureItem> BuildStructure()
    {
        var items = new List<StructureItem>
        {
            new(CanvasElement.Overall, "候选框", "\uE737", isGroup: true),
            new(CanvasElement.Panel, "背景", "\uE739"),
            new(CanvasElement.Highlight, "选中项", "\uE73B"),
            new(CanvasElement.Text, "候选文字", "\uE8D2"),
            new(CanvasElement.HighlightText, "选中文字", "\uE8D3"),
            new(CanvasElement.Label, "序号", "\uE8FD"),
            new(CanvasElement.Comment, "注释", "\uE90A", setShown: v => CommentShown = v),
            new(CanvasElement.Marker, "AI 标记", "\uE734", setShown: v => MarkerShown = v),
            new(CanvasElement.Preedit, "拼音串", "\uE765", setShown: v => ShowPreedit = v),
            new(CanvasElement.AiBadge, "AI 状态", "\uE945", setShown: v => ShowAiBadge = v),
            new(CanvasElement.Pager, "翻页箭头", "\uE8AB", setShown: v => ShowPagination = v),
            new(CanvasElement.Scene, "场景", "\uE706", isGroup: true) { CanExpand = SceneParts.Count > 0, Expanded = SceneExpanded },
        };
        if (SceneExpanded)
        {
            items.AddRange(SceneParts.Select(p => new StructureItem(CanvasElement.ScenePart, _scene!.NameOf(p), PartGlyph(p.Kind),
                setShown: v => SetPartShown(p, v)) { Part = p }));
        }
        items.AddRange(new StructureItem[]
        {
            new(CanvasElement.Decor, "装饰", "\uE790", isGroup: true, setShown: v => DecorationsEnabled = v),
            new(CanvasElement.Background, "背景图片", "\uE8B9"),
            new(CanvasElement.Widget, "挂件", "\uE76E"),
            new(CanvasElement.Frame, "边框贴图", "\uE7A8"),
        });
        return items;
    }

    private static string PartGlyph(ScenePartKind kind) => kind switch
    {
        ScenePartKind.Light => "\uEA80",
        ScenePartKind.Model => "\uE7B8",
        ScenePartKind.Ring => "\uEA3A",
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
                CanvasElement.Pager => ShowPagination,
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
                CanvasElement.Frame => FrameSummary,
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
