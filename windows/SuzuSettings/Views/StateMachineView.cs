using System.ComponentModel;
using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Views;

/// <summary>
/// 画布下面的“状态机”：左边选部件，右边上面是它的几种状态，下面一行一条过渡。状态的样子在属性栏里改。
/// 内容只在行数、名字这类结构变了时重建，其余就地更新，免得正在操作的控件丢掉焦点。
/// </summary>
public sealed class StateMachineView : UserControl
{
    private const double Side = 172, SideLeast = 480, WideRow = 430;
    private const string Rest = "自动运行";

    private readonly Grid _all = new();
    private readonly StackPanel _parts = new() { Spacing = 3, Padding = new Thickness(6) };
    private readonly ScrollViewer _partsHost;
    private readonly Border _line = new() { Width = 1, HorizontalAlignment = HorizontalAlignment.Right };
    private readonly ComboBox _partBox = new() { HorizontalAlignment = HorizontalAlignment.Stretch, Margin = new Thickness(12, 8, 12, 0) };
    private readonly ContentControl _machine = new() { IsTabStop = false, HorizontalContentAlignment = HorizontalAlignment.Stretch, VerticalContentAlignment = VerticalAlignment.Stretch };
    private readonly StackPanel _none;
    private readonly List<Action> _partSyncs = new(), _syncs = new();
    private string _partsKey = "", _machineKey = "";
    private IReadOnlyList<(StructureItem Item, int States)> _rows = Array.Empty<(StructureItem, int)>();
    private AppearanceViewModel? _vm;
    private bool _syncing, _queued, _open;

    public StateMachineView()
    {
        _partsHost = new ScrollViewer { Content = _parts, Width = Side, HorizontalAlignment = HorizontalAlignment.Left };
        _all.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        _all.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        _all.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        _all.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });
        Grid.SetRowSpan(_partsHost, 2);
        Grid.SetRowSpan(_line, 2);
        Grid.SetColumn(_partBox, 1);
        Grid.SetColumn(_machine, 1);
        Grid.SetRow(_machine, 1);
        AutomationProperties.SetName(_partBox, "部件");
        _partBox.SelectionChanged += (_, _) =>
        {
            if (!_syncing && _partBox.SelectedIndex >= 0 && _partBox.SelectedIndex < _rows.Count) _vm?.Select(_rows[_partBox.SelectedIndex].Item.Target);
        };
        foreach (UIElement e in new UIElement[] { _partsHost, _line, _partBox, _machine }) _all.Children.Add(e);
        _none = new StackPanel
        {
            Spacing = 6, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center,
            Children =
            {
                new TextBlock { Text = "没有可用的部件", FontWeight = FontWeights.SemiBold, HorizontalAlignment = HorizontalAlignment.Center },
                new TextBlock { Text = "可添加贴图、3D 模型或光晕，再为其设置状态。", FontSize = 12, Opacity = 0.75, TextWrapping = TextWrapping.Wrap, HorizontalAlignment = HorizontalAlignment.Center },
            },
        };
        var root = new Grid();
        root.Children.Add(_all);
        root.Children.Add(_none);
        Content = root;
        SizeChanged += (_, _) => Queue();
        ActualThemeChanged += (_, _) =>
        {
            _partsKey = _machineKey = "";
            Queue();
        };
    }

    /// <summary>这个标签页正显示着。没显示时不更新。</summary>
    public bool IsOpen
    {
        get => _open;
        set
        {
            _open = value;
            if (value) Sync();
        }
    }

    public void Attach(AppearanceViewModel? vm)
    {
        Detach();
        _vm = vm;
        if (vm != null) vm.PropertyChanged += OnChanged;
        Queue();
    }

    public void Detach()
    {
        if (_vm != null) _vm.PropertyChanged -= OnChanged;
        _vm = null;
    }

    private void OnChanged(object? sender, PropertyChangedEventArgs e) => Queue();

    private void Queue()
    {
        if (_queued || !_open) return;
        _queued = DispatcherQueue.TryEnqueue(() =>
        {
            _queued = false;
            Sync();
        });
    }

    private void Sync()
    {
        if (_vm is not { } vm || !_open) return;
        _syncing = true;
        try
        {
            _rows = vm.StateParts;
            _none.Visibility = Shown(_rows.Count == 0);
            _all.Visibility = Shown(_rows.Count > 0);
            if (_rows.Count == 0) return;
            bool side = ActualWidth >= SideLeast;   // 窄的时候部件列表收成一个下拉框
            _partsHost.Visibility = _line.Visibility = Shown(side);
            _partBox.Visibility = Shown(!side);
            _line.Background = Brush("StudioDividerBrush");
            string key = string.Join("|", _rows.Select(r => $"{r.Item.Part}/{r.Item.Name}/{r.States}"));
            if (key != _partsKey)
            {
                _partsKey = key;
                BuildParts(vm);
            }
            int now = _rows.ToList().FindIndex(r => r.Item.Target == vm.Selected);
            _partBox.SelectedIndex = now;
            foreach (Action sync in _partSyncs) sync();

            bool wide = ActualWidth - (side ? Side : 0) >= WideRow;
            key = now < 0 ? "" : $"{_rows[now].Item.Part}/{_rows[now].Item.Name}/{wide}/{vm.StateMoveCount}/{string.Join("|", vm.StateMachineNames)}/{string.Join("|", vm.StateCues.Select(c => c.Value))}";
            if (key != _machineKey || _machine.Content == null)
            {
                _machineKey = key;
                _syncs.Clear();
                _machine.Content = now < 0 ? Say("请选择一个部件。") : _rows[now].States == 0 ? Empty(vm, _rows[now].Item.Name) : Machine(vm, wide);
            }
            _machine.IsEnabled = vm.SceneEditable;
            foreach (Action sync in _syncs) sync();
        }
        finally { _syncing = false; }
    }

    private static Visibility Shown(bool on) => on ? Visibility.Visible : Visibility.Collapsed;
    private Brush Brush(string key) => ThemeBrushes.Get(key, ThemeBrushes.ThemeOf(this));

    // ---------------------------------------------------------------- 部件

    private void BuildParts(AppearanceViewModel vm)
    {
        _parts.Children.Clear();
        _partSyncs.Clear();
        _partBox.ItemsSource = _rows.Select(r => r.Item.Name).ToList();
        foreach (var (item, states) in _rows)
        {
            var row = new Grid { ColumnSpacing = 8 };
            row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            var name = new TextBlock { Text = item.Name, FontSize = 13, TextTrimming = TextTrimming.CharacterEllipsis };
            Grid.SetColumn(name, 1);
            row.Children.Add(new FontIcon { Glyph = item.Glyph, FontSize = 13 });
            row.Children.Add(name);
            if (states > 0)
            {
                var badge = new Border
                {
                    CornerRadius = new CornerRadius(8), Padding = new Thickness(7, 0, 7, 1), Background = Brush("StudioBadgeBrush"),
                    Child = new TextBlock { Text = states.ToString(), FontSize = 11.5 },
                };
                Grid.SetColumn(badge, 2);
                row.Children.Add(badge);
            }
            Button button = Chip(row, () => vm.Selected == item.Target, () => vm.Select(item.Target), _partSyncs);
            button.HorizontalContentAlignment = HorizontalAlignment.Stretch;
            AutomationProperties.SetName(button, states > 0 ? $"{item.Name}，{states} 个状态" : item.Name);
            _parts.Children.Add(button);
        }
    }

    /// <summary>选中时描边加底色的按钮。</summary>
    private Button Chip(UIElement content, Func<bool> on, Action act, List<Action> syncs)
    {
        var button = new Button
        {
            Content = content, HorizontalAlignment = HorizontalAlignment.Stretch, Padding = new Thickness(8, 4, 8, 4), MinHeight = 30,
            BorderThickness = new Thickness(1), CornerRadius = new CornerRadius(6),
        };
        Brush plain = new SolidColorBrush(Microsoft.UI.Colors.Transparent), quiet = Brush("StudioBadgeBrush"), accent = Brush("AccentFillColorDefaultBrush");
        button.Click += (_, _) => act();
        syncs.Add(() =>
        {
            button.BorderBrush = on() ? accent : plain;
            button.Background = on() ? quiet : plain;
            AutomationProperties.SetItemStatus(button, on() ? "已选中" : "");
        });
        return button;
    }

    private static TextBlock Say(string text) => new()
    {
        Text = text, FontSize = 12, Opacity = 0.75, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center, TextWrapping = TextWrapping.Wrap,
    };

    private static Button Small(string text, Action act)
    {
        var button = new Button { Content = text, Padding = new Thickness(10, 4, 10, 4), FontSize = 12 };
        button.Click += (_, _) => act();
        return button;
    }

    private static StackPanel Empty(AppearanceViewModel vm, string part)
    {
        Button add = Small("添加状态机", () => vm.SetStates(true));
        add.HorizontalAlignment = HorizontalAlignment.Center;
        return new() { Spacing = 10, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center, Children = { Say($"“{part}”尚未设置状态机。"), add } };
    }

    // ---------------------------------------------------------------- 状态和过渡

    private ScrollViewer Machine(AppearanceViewModel vm, bool wide)
    {
        IReadOnlyList<string> names = vm.StateMachineNames;
        var all = new StackPanel { Spacing = 8, Padding = new Thickness(12) };

        var trigger = new DropDownButton { Content = "模拟触发", Padding = new Thickness(10, 4, 10, 4), FontSize = 12 };
        var events = new MenuFlyout();
        foreach (var (text, action) in new[] { ("输入", 3), ("切换候选", 1), ("翻页", 2), ("出现", 0) })
        {
            var item = new MenuFlyoutItem { Text = text };
            item.Click += (_, _) =>
            {
                vm.ShownState = null;
                vm.PlayAction(action);
            };
            events.Items.Add(item);
        }
        trigger.Flyout = events;
        Button add = Small("添加状态", vm.AddState);
        add.IsEnabled = names.Count < AppearanceViewModel.MaxStates;
        var remove = new MenuFlyoutItem { Text = "移除状态机", Icon = new FontIcon { Glyph = "\uE74D" } };
        remove.Click += (_, _) => vm.SetStates(false);
        var more = new Button { Content = new FontIcon { Glyph = "\uE712", FontSize = 13 }, Padding = new Thickness(7, 5, 7, 5), MinWidth = 0, Flyout = new MenuFlyout { Items = { remove } } };
        AutomationProperties.SetName(more, "更多");
        all.Children.Add(Header("状态", "", trigger, add, more));

        var chips = new VariableSizedWrapGrid { Orientation = Orientation.Horizontal, ItemWidth = 126, ItemHeight = 36 };
        chips.Children.Add(StateChip(vm, Rest, "\uE768", null));
        for (int i = 0; i < names.Count; i++) chips.Children.Add(StateChip(vm, names[i], i == 0 ? "\uE7C1" : "", i));
        all.Children.Add(chips);
        all.Children.Add(new Border { Height = 1, Background = Brush("StudioDividerBrush"), Margin = new Thickness(0, 2, 0, 2) });

        Button addMove = Small("添加过渡", vm.AddStateMove);
        addMove.IsEnabled = vm.StateMoveCount < AppearanceViewModel.MaxStateMoves;
        all.Children.Add(Header("过渡", vm.StateMoveCount > 1 && wide ? "多个过渡同时满足时，按列表顺序优先执行。" : "", addMove));
        for (int i = 0; i < vm.StateMoveCount; i++) all.Children.Add(MoveRow(vm, i, names, wide));
        return new() { Content = all, HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled };
    }

    private static Grid Header(string title, string note, params UIElement[] tools)
    {
        var row = new Grid { ColumnSpacing = 8 };
        row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        row.Children.Add(new TextBlock { Text = title, FontSize = 13, FontWeight = FontWeights.SemiBold, VerticalAlignment = VerticalAlignment.Center });
        var text = new TextBlock { Text = note, FontSize = 11.5, Opacity = 0.75, TextTrimming = TextTrimming.CharacterEllipsis, VerticalAlignment = VerticalAlignment.Center };
        Grid.SetColumn(text, 1);
        row.Children.Add(text);
        var right = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6 };
        foreach (UIElement tool in tools) right.Children.Add(tool);
        Grid.SetColumn(right, 2);
        row.Children.Add(right);
        return row;
    }

    private Button StateChip(AppearanceViewModel vm, string name, string glyph, int? state)
    {
        var text = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6, HorizontalAlignment = HorizontalAlignment.Center };
        if (glyph.Length > 0) text.Children.Add(new FontIcon { Glyph = glyph, FontSize = 11 });
        text.Children.Add(new TextBlock { Text = name, FontSize = 12.5, MaxWidth = 84, TextTrimming = TextTrimming.CharacterEllipsis });
        Button chip = Chip(text, () => vm.ShownState == state, () => vm.ShownState = state, _syncs);
        chip.Margin = new Thickness(0, 0, 6, 6);
        AutomationProperties.SetName(chip, state == 0 ? $"{name}，默认" : name);
        if (state is not { } i) return chip;
        ToolTipService.SetToolTip(chip, i == 0 ? "默认状态，候选框出现时由此进入" : "在画布中预览此状态，并在属性栏中编辑");
        var menu = new MenuFlyout();
        void Add(string title, string icon, bool enabled, Action act)
        {
            var item = new MenuFlyoutItem { Text = title, Icon = new FontIcon { Glyph = icon }, IsEnabled = enabled };
            item.Click += (_, _) => act();
            menu.Items.Add(item);
        }
        Add("重命名…", "\uE8AC", true, async () =>
        {
            ScenePartId part = vm.SelectedPart;
            if (await SceneMenu.AskNameAsync(this, "重命名状态", name, "确定") is { } next && vm.SelectedPart == part) vm.RenameState(i, next);
        });
        Add("设为默认状态", "\uE7C1", i > 0, () => vm.StartWithState(i));
        menu.Items.Add(new MenuFlyoutSeparator());
        Add("删除", "\uE74D", vm.StateMachineNames.Count > 1, () => vm.RemoveState(i));
        chip.ContextFlyout = menu;
        return chip;
    }

    /// <summary>从哪个状态、什么时候、换到哪个。</summary>
    private Border MoveRow(AppearanceViewModel vm, int i, IReadOnlyList<string> names, bool wide)
    {
        ComboBox Pick(string title, IReadOnlyList<(string Name, string Value)> choices, Func<string> get, Action<string> set)
        {
            var box = new ComboBox { ItemsSource = choices.Select(c => c.Name).ToList(), HorizontalAlignment = HorizontalAlignment.Stretch, FontSize = 12.5, MinWidth = 0 };
            AutomationProperties.SetName(box, title);
            box.SelectionChanged += (_, _) =>
            {
                if (!_syncing && box.SelectedIndex >= 0) set(choices[box.SelectedIndex].Value);
            };
            _syncs.Add(() => box.SelectedIndex = choices.ToList().FindIndex(c => c.Value == get()));
            return box;
        }
        List<(string, string)> ends = names.Select(n => (n, n)).ToList();
        ComboBox from = Pick("源状态", ends.Prepend(("任意状态", "")).ToList(), () => vm.MoveEnd(i, "from"), v => vm.SetMoveEnd(i, "from", v));
        ComboBox cue = Pick("触发条件", vm.StateCues, () => vm.MoveCue(i), v => vm.SetMoveCue(i, v));
        ComboBox to = Pick("目标状态", ends, () => vm.MoveEnd(i, "to"), v => vm.SetMoveEnd(i, "to", v));

        var seconds = new NumberBox { Minimum = 0.05, Maximum = 600, SmallChange = 0.5, FontSize = 12.5, Width = 64, SpinButtonPlacementMode = NumberBoxSpinButtonPlacementMode.Hidden };
        AutomationProperties.SetName(seconds, "延时，秒");
        seconds.ValueChanged += (_, e) =>
        {
            if (_syncing) return;
            if (double.IsNaN(e.NewValue)) seconds.Value = vm.MoveDelay(i);
            else vm.SetMoveDelay(i, e.NewValue);
        };
        var delay = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 4, Children = { seconds, new TextBlock { Text = "s", Opacity = 0.75, VerticalAlignment = VerticalAlignment.Center } } };
        _syncs.Add(() =>
        {
            delay.Visibility = Shown(vm.MoveCue(i) == "after");
            seconds.Value = vm.MoveDelay(i);
        });

        Button Tool(string glyph, string name, Action act)
        {
            var button = new Button { Content = new FontIcon { Glyph = glyph, FontSize = 12 }, Style = (Style)Application.Current.Resources["SubtleButtonStyle"], Padding = new Thickness(6, 5, 6, 5), MinWidth = 0, MinHeight = 0 };
            AutomationProperties.SetName(button, name);
            ToolTipService.SetToolTip(button, name);
            button.Click += (_, _) => act();
            return button;
        }
        Button up = Tool("\uE74A", "上移", () => vm.RaiseStateMove(i));
        up.IsEnabled = i > 0;
        var tools = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center, Children = { up, Tool("\uE74D", "删除", () => vm.RemoveStateMove(i)) } };
        var arrow = new FontIcon { Glyph = "\uE72A", FontSize = 12, Opacity = 0.7 };

        var row = new Grid { ColumnSpacing = 6, RowSpacing = 6 };
        void Place(FrameworkElement e, int column, int line = 0)
        {
            Grid.SetColumn(e, column);
            Grid.SetRow(e, line);
            row.Children.Add(e);
        }
        // 秒数和触发条件同在一格，有没有延时各行都对得齐
        GridLength fill = new(1, GridUnitType.Star);
        var when = new Grid { ColumnSpacing = 6, ColumnDefinitions = { new ColumnDefinition { Width = fill }, new ColumnDefinition { Width = GridLength.Auto } }, Children = { cue, delay } };
        Grid.SetColumn(delay, 1);
        foreach (GridLength w in wide ? new[] { fill, new(1.5, GridUnitType.Star), GridLength.Auto, fill, GridLength.Auto } : new[] { fill, GridLength.Auto, fill, GridLength.Auto })
            row.ColumnDefinitions.Add(new ColumnDefinition { Width = w });
        Place(from, 0);
        if (wide)
        {
            Place(when, 1);
            Place(arrow, 2);
            Place(to, 3);
            Place(tools, 4);
        }
        else
        {
            // 很窄时触发条件放到第二行
            row.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
            row.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
            Place(arrow, 1);
            Place(to, 2);
            Place(tools, 3);
            Place(when, 0, 1);
            Grid.SetColumnSpan(when, 3);
        }
        return new() { Child = row, Padding = new Thickness(8, 6, 8, 6), CornerRadius = new CornerRadius(6), Background = Brush("StudioHeaderBrush") };
    }
}
