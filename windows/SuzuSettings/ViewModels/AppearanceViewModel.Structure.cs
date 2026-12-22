using CommunityToolkit.Mvvm.ComponentModel;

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

    /// <summary>与 <see cref="CanvasElement"/> 一一对应，顺序相同，所以列表的选中行直接用 <see cref="SelectedElementIndex"/>。</summary>
    public IReadOnlyList<StructureItem> Structure => _structure ??= BuildStructure();

    private IReadOnlyList<StructureItem> BuildStructure()
    {
        var items = new StructureItem[]
        {
            new(CanvasElement.Overall, "候选窗", "\uE737", isGroup: true),
            new(CanvasElement.Panel, "底板", "\uE739"),
            new(CanvasElement.Highlight, "选中框", "\uE73B"),
            new(CanvasElement.Text, "候选文字", "\uE8D2"),
            new(CanvasElement.HighlightText, "高亮文字", "\uE8D3"),
            new(CanvasElement.Label, "候选序号", "\uE8FD"),
            new(CanvasElement.Comment, "注释与标识", "\uE90A", setShown: v => ShowComment = v),
            new(CanvasElement.Preedit, "输入码", "\uE765", setShown: v => ShowPreedit = v),
            new(CanvasElement.AiBadge, "AI 状态", "\uE945", setShown: v => ShowAiBadge = v),
            new(CanvasElement.Pager, "翻页箭头", "\uE8AB", setShown: v => ShowPagination = v),
            new(CanvasElement.Scene, "场景", "\uE706", isGroup: true),
            new(CanvasElement.Decor, "个性装饰", "\uE790", isGroup: true, setShown: v => DecorationsEnabled = v),
            new(CanvasElement.Background, "背景图片", "\uE8B9"),
            new(CanvasElement.Widget, "小挂件", "\uE76E"),
            new(CanvasElement.Frame, "边缘装饰", "\uE7A8"),
        };
        RefreshStructure(items);
        PropertyChanged += (_, e) =>
        {
            if (e.PropertyName is null or "" or nameof(ShowComment) or nameof(ShowPreedit) or nameof(ShowAiBadge)
                or nameof(ShowPagination) or nameof(DecorationsEnabled) or nameof(SceneSummary) or nameof(FrameSummary))
            {
                RefreshStructure(items);
            }
        };
        return items;
    }

    private void RefreshStructure(StructureItem[] items)
    {
        foreach (StructureItem i in items)
        {
            i.Shown = i.Element switch
            {
                CanvasElement.Comment => ShowComment,
                CanvasElement.Preedit => ShowPreedit,
                CanvasElement.AiBadge => ShowAiBadge,
                CanvasElement.Pager => ShowPagination,
                CanvasElement.Decor => DecorationsEnabled,
                _ => true,
            };
            i.Detail = i.Element switch
            {
                CanvasElement.Scene => SceneSummary,
                CanvasElement.AiBadge when ShowAiBadge && !ShowPreedit => "随输入码显示",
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
