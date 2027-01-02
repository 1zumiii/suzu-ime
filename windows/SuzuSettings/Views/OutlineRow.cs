using CommunityToolkit.Mvvm.ComponentModel;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Views;

public enum OutlineRowKind { Section, Layer, Divider, Hint }

/// <summary>场景大纲里的一行：段标题、图层、候选框分界线，或者一句提示。</summary>
public sealed partial class OutlineRow : ObservableObject
{
    public OutlineRow(OutlineRowKind kind, string name, string trailing = "")
    {
        Kind = kind;
        Name = name;
        Trailing = trailing;
    }

    public OutlineRow(StructureItem item, bool hasKids)
    {
        Kind = item.IsDivider ? OutlineRowKind.Divider : OutlineRowKind.Layer;
        Item = item;
        Name = item.Name;
        HasKids = hasKids;
    }

    public OutlineRowKind Kind { get; }
    public string Name { get; }

    /// <summary>段标题右边的小字。</summary>
    public string Trailing { get; } = "";

    /// <summary>图层才有。部件变了会换成新的一份，行还是这一行。</summary>
    public StructureItem? Item { get; set; }

    /// <summary>候选框、候选词这样能展开的。场景在大纲里单独成段，不算。</summary>
    public bool HasKids { get; }

    /// <summary>认出两次列出来的是不是同一行。</summary>
    public object Key => (Kind, Name, Item?.Role, Item?.Part, Item?.IsGroup);

    public string Glyph => Item?.Glyph ?? "";
    public bool CanHide => Item?.CanHide == true;
    public bool IsGroup => Item?.IsGroup == true;

    /// <summary>候选框的子元素往里缩。</summary>
    public double Indent { get; init; }

    [ObservableProperty]
    private bool _expanded;

    [ObservableProperty]
    private string _badge = "";

    [ObservableProperty]
    private bool _shown = true;

    [ObservableProperty]
    private string _eyeName = "";

    /// <summary>选中，或鼠标、键盘焦点在这一行：眼睛显示得清楚些。</summary>
    [ObservableProperty]
    private bool _selected;

    [ObservableProperty]
    private bool _hovered;

    [ObservableProperty]
    private Brush? _iconBrush;

    public override string ToString() => Name;
}
