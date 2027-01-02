using System.Collections.ObjectModel;
using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using SuzuSettings.Views;
using Windows.System;
using Windows.UI;

namespace SuzuSettings.Pages;

/// <summary>按行的种类挑样子。</summary>
public sealed class OutlineTemplates : DataTemplateSelector
{
    public DataTemplate? Section { get; set; }
    public DataTemplate? Divider { get; set; }
    public DataTemplate? Hint { get; set; }
    public DataTemplate? Layer { get; set; }

    protected override DataTemplate? SelectTemplateCore(object item) => (item as OutlineRow)?.Kind switch
    {
        OutlineRowKind.Section => Section,
        OutlineRowKind.Divider => Divider,
        OutlineRowKind.Hint => Hint,
        _ => Layer,
    };

    protected override DataTemplate? SelectTemplateCore(object item, DependencyObject container) => SelectTemplateCore(item);
}

/// <summary>绘境左侧的场景大纲，由 <see cref="AppearancePage"/> 放置。与 Mac 的 StudioOutliner.swift 对应。</summary>
public sealed partial class AppearanceOutliner : UserControl
{
    // 每次切到绘境都会新建页面，收起了哪几组留到设置程序关闭
    private static readonly HashSet<CanvasElement> Collapsed = new() { CanvasElement.Decor };

    private readonly ObservableCollection<OutlineRow> _rows = new();
    private AppearanceViewModel? _vm;
    private bool _queued, _syncing, _dragging;
    private CanvasTarget? _shown, _pressed;

    public AppearanceOutliner()
    {
        InitializeComponent();
        List.ItemsSource = _rows;
        List.AddHandler(PointerPressedEvent, new PointerEventHandler((_, _) => _pressed = _vm?.Selected), handledEventsToo: true);
        ActualThemeChanged += (_, _) => Queue();
    }

    // ---------------------------------------------------------------- 模板里用的换算

    public static string Chevron(bool expanded) => expanded ? "\uE70D" : "\uE76C";
    public static string ExpandName(bool expanded) => expanded ? "收起" : "展开";
    public static string Eye(bool shown) => shown ? "\uE7B3" : "\uED1A";
    public static double EyeOpacity(bool shown, bool selected, bool hovered) => !shown ? 0.95 : selected || hovered ? 0.85 : 0.25;
    public static double Dim(bool shown) => shown ? 1 : 0.5;
    public static Visibility HasText(string text) => text.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
    public static Thickness IconMargin(double indent, bool hasKids) => new(hasKids ? 2 : 9 + indent, 0, 0, 0);
    public static Windows.UI.Text.FontWeight Weight(bool group, bool selected) =>
        group || selected ? Microsoft.UI.Text.FontWeights.Medium : Microsoft.UI.Text.FontWeights.Normal;

    // ---------------------------------------------------------------- 和视图模型同步

    public void Attach(AppearanceViewModel? vm)
    {
        _vm = vm;
        if (vm != null) vm.PropertyChanged += OnChanged;
        Sync();
    }

    public void Detach()
    {
        if (_vm != null) _vm.PropertyChanged -= OnChanged;
        _vm = null;
    }

    private void OnChanged(object? sender, PropertyChangedEventArgs e) => Queue();

    private void Queue()
    {
        if (_queued) return;
        _queued = DispatcherQueue.TryEnqueue(() =>
        {
            _queued = false;
            Sync();
        });
    }

    private string Query => Search.Text.Trim();

    private bool Matches(StructureItem item) => Query.Length == 0 || item.Name.Contains(Query, StringComparison.CurrentCultureIgnoreCase);

    private void Sync()
    {
        if (_vm is not { } vm || _dragging) return;   // 拖动途中列表归界面管
        CanvasTarget now = vm.Selected;
        if (_shown != now) Reveal(vm, now);
        Arrange(Wanted(vm));
        ElementTheme theme = ThemeBrushes.ThemeOf(this);
        foreach (OutlineRow row in _rows) Refresh(vm, row, now, theme);

        int parts = vm.SceneRows.Count(i => !i.IsDivider);
        AddButton.IsEnabled = vm.CanChangeTheme;
        List.CanDragItems = List.CanReorderItems = List.AllowDrop = Query.Length == 0 && vm.CanReorderLayers;
        FootNote.Text = vm.SceneActive ? "上下拖动可调整前后" : "添加部件后自动创建场景";
        FootCount.Text = parts > 0 ? $"{parts} 个部件" : "";
        ShowSelection();
        if (_shown == now) return;
        _shown = now;
        if (_rows.FirstOrDefault(r => r.Item is { IsDivider: false } i && i.Target == now) is { } at) List.ScrollIntoView(at);
    }

    /// <summary>在画布上选中收起来的图层时展开它所在的组。选中组本身不算，不然收不起来。</summary>
    private static void Reveal(AppearanceViewModel vm, CanvasTarget target)
    {
        CanvasElement? group = null;
        foreach (StructureItem item in vm.Structure)
        {
            if (item.IsGroup) group = item.Role;
            else if (item.Target == target && group is { } g) Collapsed.Remove(g);
        }
    }

    private List<OutlineRow> Wanted(AppearanceViewModel vm)
    {
        var rows = new List<OutlineRow>();
        bool searching = Query.Length > 0;
        StructureItem scene = vm.Structure.First(i => i.Role == CanvasElement.Scene);
        if (Matches(scene))
        {
            rows.Add(new(OutlineRowKind.Section, "环境与后期", "全局"));
            rows.Add(new(scene, false));
        }

        List<StructureItem> parts = vm.SceneRows.Where(i => !searching || (!i.IsDivider && Matches(i))).ToList();
        if (parts.Count > 0 || !searching) rows.Add(new(OutlineRowKind.Section, "场景部件", "前后顺序"));
        if (parts.Count == 0 && !searching) rows.Add(new(OutlineRowKind.Hint, "点击右上角「+ 添加」加入灯光、光环、贴图或 3D 模型。"));
        rows.AddRange(parts.Select(i => new OutlineRow(i, false)));

        var elements = new List<OutlineRow>();
        foreach (StructureItem head in vm.Structure.Where(i => i.IsGroup && i.Role != CanvasElement.Scene))
        {
            List<StructureItem> kids = vm.Structure.SkipWhile(i => i != head).Skip(1).TakeWhile(i => !i.IsGroup).ToList();
            List<StructureItem> found = kids.Where(Matches).ToList();
            if (!Matches(head) && found.Count == 0) continue;
            bool open = searching || !Collapsed.Contains(head.Role);
            elements.Add(new(head, kids.Count > 0) { Expanded = open });
            if (open) elements.AddRange(found.Select(i => new OutlineRow(i, false) { Indent = 25 }));
        }
        if (elements.Count > 0) rows.Add(new(OutlineRowKind.Section, "候选框元素"));
        rows.AddRange(elements);
        return rows;
    }

    /// <summary>只动有变化的行，免得每次改动都重置滚动位置和焦点。</summary>
    private void Arrange(List<OutlineRow> want)
    {
        _syncing = true;
        try
        {
            var keep = want.Select(r => r.Key).ToHashSet();
            for (int i = _rows.Count - 1; i >= 0; i--) if (!keep.Contains(_rows[i].Key)) _rows.RemoveAt(i);
            for (int i = 0; i < want.Count; i++)
            {
                int at = i;
                while (at < _rows.Count && !_rows[at].Key.Equals(want[i].Key)) at++;
                if (at == _rows.Count) _rows.Insert(i, want[i]);
                else
                {
                    if (at != i) _rows.Move(at, i);
                    (_rows[i].Item, _rows[i].Expanded) = (want[i].Item, want[i].Expanded);
                }
            }
            while (_rows.Count > want.Count) _rows.RemoveAt(_rows.Count - 1);
        }
        finally { _syncing = false; }
    }

    private static void Refresh(AppearanceViewModel vm, OutlineRow row, CanvasTarget now, ElementTheme theme)
    {
        if (row.Item is not { IsDivider: false } item) return;
        row.Shown = item.Shown;
        row.EyeName = item.EyeName;
        row.Selected = item.Target == now || (item.Role == CanvasElement.ScenePart && vm.SelectedParts.Contains(item.Part));
        row.Badge = item.Role switch
        {
            CanvasElement.Scene => vm.SceneActive ? "场景" : "未启用",
            CanvasElement.ScenePart => item.Part.Kind == ScenePartKind.Model ? "3D" : SceneDocument.KindName(item.Part.Kind),
            CanvasElement.Base => vm.BorderInUse switch { BorderKind.Line => "线条", BorderKind.Solid => "实体", BorderKind.Image => "贴图", _ => "" },
            _ => item is { IsGroup: true, Shown: false } ? "已隐藏" : "",
        };
        row.IconBrush = row.Selected ? ThemeBrushes.Get("StudioAccentBrush", theme) : Tint(item, theme);
    }

    private static Brush Tint(StructureItem item, ElementTheme theme)
    {
        uint color = item.Role == CanvasElement.Scene ? 0xFF9F0A : item.Part.Kind switch
        {
            ScenePartKind.Light => 0xF5BA63,
            ScenePartKind.Ring => 0xF0BF70,
            ScenePartKind.Halo => 0xC7A6FA,
            ScenePartKind.Sprite => 0x59D1E8,
            ScenePartKind.Particles => 0xFA9EB8,
            _ => 0u,
        };
        if (color != 0) return new SolidColorBrush(Color.FromArgb(0xFF, (byte)(color >> 16), (byte)(color >> 8), (byte)color));
        return ThemeBrushes.Get(item.Part.Kind == ScenePartKind.Model ? "StudioAccentBrush" : "TextFillColorSecondaryBrush", theme);
    }

    // ---------------------------------------------------------------- 选中

    /// <summary>让列表亮着的行和视图模型一致。</summary>
    private void ShowSelection()
    {
        if (_syncing) return;
        List<OutlineRow> want = _rows.Where(r => r is { Kind: OutlineRowKind.Layer, Selected: true }).ToList();
        if (want.Count == List.SelectedItems.Count && want.All(List.SelectedItems.Contains)) return;
        _syncing = true;
        try
        {
            List.SelectedItems.Clear();
            foreach (OutlineRow row in want) List.SelectedItems.Add(row);
        }
        finally { _syncing = false; }
    }

    /// <summary>单击选一个，按住 Shift 选一段，按住 Ctrl 逐个加减。</summary>
    private void List_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_syncing || _dragging || _vm is not { } vm) return;
        List<OutlineRow> rows = List.SelectedItems.OfType<OutlineRow>().Where(r => r.Kind == OutlineRowKind.Layer).ToList();
        if (rows.Count > 0)
        {
            OutlineRow latest = e.AddedItems.OfType<OutlineRow>().LastOrDefault(r => r.Kind == OutlineRowKind.Layer) ?? rows[^1];
            vm.SelectLayers(rows.Select(r => r.Item!.Target), latest.Item!.Target);
        }
        Queue();   // 列表报完这次变化才能再改它
    }

    /// <summary>再点一次已经选中的组，展开或收起。</summary>
    private void List_ItemClick(object sender, ItemClickEventArgs e)
    {
        if (e.ClickedItem is OutlineRow { HasKids: true, Item: { } item } row && _pressed == item.Target) Toggle(row);
        _pressed = null;
    }

    private void List_KeyDown(object sender, KeyRoutedEventArgs e)
    {
        if (e.Key is not (VirtualKey.Left or VirtualKey.Right) || (e.OriginalSource as ListViewItem)?.Content is not OutlineRow { HasKids: true } row) return;
        if (row.Expanded == (e.Key == VirtualKey.Left)) Toggle(row);
        e.Handled = true;
    }

    private void Expand_Click(object sender, RoutedEventArgs e)
    {
        if (sender is FrameworkElement { Tag: OutlineRow row }) Toggle(row);
    }

    private void Toggle(OutlineRow row)
    {
        if (Query.Length > 0 || row.Item is not { } item) return;
        if (!Collapsed.Remove(item.Role)) Collapsed.Add(item.Role);
        Queue();
    }

    private void Search_TextChanged(object sender, TextChangedEventArgs e) => Queue();

    private void Eye_Click(object sender, RoutedEventArgs e)
    {
        if (sender is FrameworkElement { Tag: OutlineRow { Item: { } item } } && (item.Role != CanvasElement.ScenePart || _vm?.SceneEditable == true)) item.Toggle();
    }

    private static void Hover(object sender, bool on)
    {
        if (sender is FrameworkElement { Tag: OutlineRow row }) row.Hovered = on;
    }

    private void Row_PointerEntered(object sender, PointerRoutedEventArgs e) => Hover(sender, true);
    private void Row_PointerExited(object sender, PointerRoutedEventArgs e) => Hover(sender, false);
    private void Row_GotFocus(object sender, RoutedEventArgs e) => Hover(sender, true);
    private void Row_LostFocus(object sender, RoutedEventArgs e) => Hover(sender, false);

    /// <summary>右键（或菜单键）先选中这一行，再弹出它的菜单；它在选中的几行里时，菜单对这几行都有效。</summary>
    private void List_ContextRequested(UIElement sender, ContextRequestedEventArgs e)
    {
        object? row = e.OriginalSource is ListViewItem container ? container.Content : (e.OriginalSource as FrameworkElement)?.DataContext;
        if (_vm is not { } vm || row is not OutlineRow { Kind: OutlineRowKind.Layer, Item: { } item }) return;
        e.Handled = true;
        if (vm.SelectedParts.Count < 2 || !vm.SelectedParts.Contains(item.Part)) vm.Select(item.Target);
        if (LayerMenu.Create(vm, item.Target) is not { } menu) return;
        if (e.TryGetPosition(sender, out Windows.Foundation.Point at)) menu.ShowAt(sender, at);
        else menu.ShowAt((FrameworkElement)e.OriginalSource);
    }

    /// <summary>段标题、提示和分界线不能选，也不响应点击。</summary>
    private void List_ContainerChanging(ListViewBase sender, ContainerContentChangingEventArgs args)
    {
        if (args.Item is OutlineRow row) args.ItemContainer.IsEnabled = row.Kind == OutlineRowKind.Layer;
    }

    // ---------------------------------------------------------------- 拖动改前后

    private void List_DragStarting(object sender, DragItemsStartingEventArgs e)
    {
        if (e.Items.Count != 1 || e.Items[0] is not OutlineRow { Item.CanDrag: true }) e.Cancel = true;   // 一次只挪一层
        else _dragging = true;
    }

    /// <summary>列表已经挪好了位置，等它收尾再改场景。拖到别的段里就算这一侧的尽头，不成也照场景排回去。</summary>
    private void List_DragCompleted(ListViewBase sender, DragItemsCompletedEventArgs e)
    {
        var row = e.Items.FirstOrDefault() as OutlineRow;
        DispatcherQueue.TryEnqueue(() =>
        {
            _dragging = false;
            if (_vm is { } vm && row is { Item: { } item })
                vm.PlaceLayer(item, _rows.TakeWhile(r => r != row).Count(r => r.Item is { CanDrag: true } or { IsDivider: true }));
            Sync();
        });
    }

    // ---------------------------------------------------------------- 添加

    private void AddPart_Click(object sender, RoutedEventArgs e)
    {
        if (sender is FrameworkElement { Tag: string kind }) _vm?.AddPart(Enum.Parse<ScenePartKind>(kind));
    }

    private void AddParticles_Click(object sender, RoutedEventArgs e)
    {
        if (sender is FrameworkElement { Tag: string preset }) _vm?.AddParticles(preset);
    }

    private void AddModel_Click(object sender, RoutedEventArgs e)
    {
        if (sender is MenuFlyoutItem { Tag: string file } item) _vm?.AddModel(file, item.Text);
    }

    private async void ImportSprite_Click(object sender, RoutedEventArgs e) => await RunAsync("贴图没有导入", async vm =>
    {
        if (await AppearanceDecorForm.PickImageAsync() is string path) await vm.ImportSpriteAsync(path);
    });

    private async void ImportModel_Click(object sender, RoutedEventArgs e) => await RunAsync("模型没有导入", async vm =>
    {
        if (WindowPickerService.Shared is { } pickers && await pickers.PickModelAsync() is string path) await vm.ImportModelAsync(path, NativePreviewRenderer.CheckModel);
    });

    private async void Add_Click(object sender, RoutedEventArgs e)
    {
        if (sender is not FrameworkElement { Tag: string tag }) return;
        await RunAsync("添加失败", async vm =>
        {
            if (await AppearanceDecorForm.PickImageAsync() is string path) await vm.AddImageAsync(Enum.Parse<CanvasElement>(tag), path);
        });
    }

    private async Task RunAsync(string failed, Func<AppearanceViewModel, Task> action)
    {
        if (_vm is not { } vm) return;
        try
        {
            await action(vm);
        }
        catch (Exception ex)
        {
            ErrorLog.Write(nameof(AppearanceOutliner), ex);
            vm.ReportError(failed, ex.Message);
        }
    }
}
