using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Views;

/// <summary>选中元素的基础属性，按 <see cref="AppearanceViewModel.ElementFields"/> 生成控件。</summary>
public sealed class ElementEditor : UserControl
{
    private sealed record Row(ElementField Field, FrameworkElement View, Action Sync);

    private readonly ToggleSwitch _shown = new() { MinWidth = 0, OnContent = "", OffContent = "" };
    private readonly SettingRow _shownRow;
    private readonly TextBlock _note = new() { FontSize = 12, Opacity = 0.85, TextWrapping = TextWrapping.Wrap };
    private readonly StackPanel _body = new() { Spacing = 11 };
    /// <summary>重置整页，由属性栏放在最下面。</summary>
    public Button ResetButton => _reset;

    private readonly Button _reset = new() { Content = "全部重置", Padding = new Thickness(10, 4, 10, 4), FontSize = 12, HorizontalAlignment = HorizontalAlignment.Right };
    /// <summary>状态切换和“添加效果”，排在最上面一行。</summary>
    private readonly Grid _top = new() { ColumnSpacing = 8 };
    private readonly SelectorBar _states = new() { VerticalAlignment = VerticalAlignment.Center };
    private readonly MenuFlyout _addMenu = new();
    private readonly Button _add = new()
    {
        Content = new FontIcon { Glyph = "\uE710", FontSize = 12 }, Padding = new Thickness(8, 7, 8, 7), MinWidth = 0,
        HorizontalAlignment = HorizontalAlignment.Right, VerticalAlignment = VerticalAlignment.Center,
    };
    private IReadOnlyList<string> _stateNames = Array.Empty<string>();
    private readonly List<Row> _rows = new();
    private readonly List<Action> _syncs = new();
    private readonly List<(SettingGroup View, List<ElementField> Fields)> _groups = new();

    /// <summary>换选别的元素再回来，分组展开与否和选中的边保持不变。</summary>
    private readonly Dictionary<string, bool> _expanded = new();
    private readonly Dictionary<string, int> _selectedSide = new();
    private AppearanceViewModel? _vm;
    private IReadOnlyList<ElementField>? _fields;
    private bool _syncing, _queued;

    public ElementEditor()
    {
        _shownRow = new SettingRow { Title = "显示", Control = _shown };
        _shown.Toggled += (_, _) =>
        {
            if (!_syncing && _vm != null) _vm.SelectedShown = _shown.IsOn;
        };
        _reset.Click += (_, _) => _vm?.ResetElement();
        _states.SelectionChanged += (_, _) =>
        {
            if (!_syncing && _vm != null && _states.SelectedItem is { } item) _vm.StateIndex = _states.Items.IndexOf(item);
        };
        ToolTipService.SetToolTip(_add, "添加效果");
        AutomationProperties.SetName(_add, "添加效果");
        AutomationProperties.SetName(_states, "状态");
        _addMenu.Opening += (_, _) => FillAddMenu();
        _add.Flyout = _addMenu;
        _top.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        _top.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        _top.Children.Add(_states);
        Grid.SetColumn(_add, 1);
        _top.Children.Add(_add);
        var all = new StackPanel { Spacing = 11 };
        all.Children.Add(_shownRow);
        all.Children.Add(_note);
        all.Children.Add(_top);
        all.Children.Add(_body);
        Content = all;
    }

    public void Attach(AppearanceViewModel? vm)
    {
        Detach();
        _vm = vm;
        if (vm == null) return;
        vm.PropertyChanged += OnChanged;
        Sync();
    }

    public void Detach()
    {
        if (_vm != null) _vm.PropertyChanged -= OnChanged;
        _vm = null;
    }

    /// <summary>改一项会连着通知好几个属性，合成一次刷新。</summary>
    private void OnChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName == nameof(AppearanceViewModel.SelectedElement))
        {
            Sync();
            return;
        }
        if (_queued) return;
        _queued = DispatcherQueue.TryEnqueue(() =>
        {
            _queued = false;
            Sync();
        });
    }

    private void Sync()
    {
        if (_vm is not { } vm) return;
        _syncing = true;
        if (!ReferenceEquals(_fields, vm.ElementFields)) Build(_fields = vm.ElementFields);
        Visibility = Shown(_fields!.Count > 0);
        bool shown = !vm.SelectedCanHide || vm.SelectedShown;
        _shownRow.Visibility = Shown(vm.SelectedCanHide);
        _shown.IsOn = shown;
        _note.Text = vm.ElementNote;
        _note.Visibility = Shown(_note.Text.Length > 0);
        _body.Visibility = Shown(shown);
        SyncTop(vm, shown);
        _reset.Visibility = Shown(shown && vm.ElementChanged);
        foreach (Row r in _rows)
        {
            r.View.Visibility = Shown(Available(r.Field));
            r.Sync();
        }
        foreach (Action sync in _syncs) sync();
        foreach (var (view, fields) in _groups)
        {
            view.Visibility = Shown(fields.Any(Available));
            view.Summary = fields[0].Effect is { Length: > 0 } effect ? vm.EffectNote(effect) : fields.Any(f => f.Changed) ? "已修改" : "";
        }
        _syncing = false;
    }

    private void SyncTop(AppearanceViewModel vm, bool shown)
    {
        IReadOnlyList<string> names = vm.StateNames;
        _top.Visibility = Shown(shown && names.Count > 0);
        if (names.Count == 0) return;
        if (!names.SequenceEqual(_stateNames))
        {
            _stateNames = names;
            _states.Items.Clear();
            foreach (string name in names) _states.Items.Add(new SelectorBarItem { Text = name });
        }
        _states.SelectedItem = _states.Items[vm.StateIndex];
        _add.IsEnabled = vm.Effects.Any(e => vm.EffectOf(e) == EffectState.None);
    }

    private void FillAddMenu()
    {
        _addMenu.Items.Clear();
        if (_vm is not { } vm) return;
        foreach (string effect in vm.Effects.Where(e => vm.EffectOf(e) == EffectState.None))
        {
            var item = new MenuFlyoutItem { Text = AppearanceViewModel.EffectTitle(effect) };
            item.Click += (_, _) =>
            {
                _expanded[item.Text] = true;   // 加上就是要调
                foreach (var (view, _) in _groups.Where(g => g.View.Title == item.Text)) view.IsExpanded = true;
                vm.AddEffect(effect);
            };
            _addMenu.Items.Add(item);
        }
    }

    private static bool Available(ElementField f) => f.Available?.Invoke() != false;

    private static Visibility Shown(bool on) => on ? Visibility.Visible : Visibility.Collapsed;

    private void Build(IReadOnlyList<ElementField> fields)
    {
        foreach (var (view, _) in _groups) _expanded[view.Title] = view.IsExpanded;
        _rows.Clear();
        _syncs.Clear();
        _groups.Clear();
        _body.Children.Clear();
        foreach (IGrouping<string, ElementField> group in fields.GroupBy(f => f.Group))
        {
            List<ElementField> items = group.ToList();
            Panel into = _body;
            if (group.Key.Length > 0)
            {
                into = new StackPanel { Spacing = 11 };
                bool defaultExpanded = !items.All(f => f.Collapsed) || items.Any(f => f.Changed);
                var view = new SettingGroup { Title = group.Key, Body = into, IsExpanded = _expanded.GetValueOrDefault(group.Key, defaultExpanded) };
                _groups.Add((view, items));
                _body.Children.Add(view);
                if (items[0].Effect is { Length: > 0 } effect) AddEffectControls(view, effect);
            }
            if (items.Count > 1 && items.All(f => f.Side >= 0 && f.Kind == ElementFieldKind.Slider))
            {
                BuildSideGroup(into, group.Key, items);
                continue;
            }
            List<Row> rows = items.Select(MakeRow).ToList();
            _rows.AddRange(rows);
            foreach (Row r in rows) into.Children.Add(r.View);
            if (items[0].Effect is { Length: > 0 } id) AddFollowButton(into, id);
        }
    }

    /// <summary>效果标题上的“－”，以及明确关掉以后留下的一行。</summary>
    private void AddEffectControls(SettingGroup view, string effect)
    {
        view.CanRemove = true;
        view.RemoveClick += (_, _) => _vm?.RemoveEffect(effect);
        var follow = new Button { Content = "恢复跟随", Padding = new Thickness(10, 4, 10, 4), FontSize = 12 };
        follow.Click += (_, _) => _vm?.FollowEffect(effect);
        var off = new SettingRow { Title = view.Title, Description = "已关闭", Control = follow };
        _body.Children.Add(off);
        _syncs.Add(() => off.Visibility = Shown(_vm?.EffectOf(effect) == EffectState.Off));
    }

    private void AddFollowButton(Panel into, string effect)
    {
        var follow = new Button { Content = "恢复跟随", Padding = new Thickness(10, 4, 10, 4), FontSize = 12, HorizontalAlignment = HorizontalAlignment.Right };
        follow.Click += (_, _) => _vm?.FollowEffect(effect);
        into.Children.Add(follow);
        _syncs.Add(() => follow.Visibility = Shown(_vm is { } vm && vm.EffectOf(effect) == EffectState.Own && vm.EffectInherits(effect)));
    }

    /// <summary>分边滑块合为一行 Word 风格图标选择条 + 单条滑块，保留跟随、重置和点击输入。</summary>
    private void BuildSideGroup(Panel into, string groupKey, List<ElementField> items)
    {
        var bar = new SideSelectorBar();
        bar.SetItems(items.Select(f => new SideSelectorBar.Item(f.Side, f.Title)).ToList());
        bar.SelectedIndex = Math.Clamp(_selectedSide.GetValueOrDefault(groupKey, 0), 0, items.Count - 1);

        ElementField first = items[0];
        var slider = new SliderRow { Minimum = first.Minimum, Maximum = first.Maximum, Step = first.Step, Unit = first.Unit };

        void SyncGroup()
        {
            ElementField current = items[bar.SelectedIndex];
            slider.Title = current.Title;
            slider.Minimum = current.Minimum;
            slider.Maximum = current.Maximum;
            slider.Step = current.Step;
            slider.Unit = current.Unit;
            slider.Value = (double)current.Get();
            slider.Following = current.Following;
            slider.CanReset = current.Changed;
            bar.SyncStates(
                i => items[i].Changed,
                i => SliderValueFormat.Format((double)items[i].Get(), items[i].Step, items[i].Unit, items[i].Following));
        }

        bar.SelectedChanged += (_, idx) =>
        {
            _selectedSide[groupKey] = idx;
            _syncing = true;
            SyncGroup();
            _syncing = false;
        };
        slider.RegisterPropertyChangedCallback(SliderRow.ValueProperty, (_, _) =>
        {
            if (!_syncing) items[bar.SelectedIndex].Set(slider.Value);
        });
        slider.ResetClick += (_, _) => items[bar.SelectedIndex].Reset?.Invoke();

        _syncs.Add(SyncGroup);
        into.Children.Add(bar);
        into.Children.Add(slider);
    }

    private Row MakeRow(ElementField f)
    {
        void Push(object value)
        {
            if (!_syncing) f.Set(value);
        }
        switch (f.Kind)
        {
            case ElementFieldKind.Color:
            {
                var view = new ColorSwatchButton { Title = f.Title, ResetFollows = f.Follows };
                view.ColorPicked += (_, hex) => Push(hex);
                view.ResetClick += (_, _) => f.Reset?.Invoke();
                return new(f, view, () =>
                {
                    view.Hex = (string)f.Get();
                    view.Following = f.Following;
                    view.CanReset = f.Changed && f.Effect.Length == 0;   // 效果整组恢复或移除
                });
            }
            case ElementFieldKind.Toggle:
            {
                var view = new ToggleSwitch { MinWidth = 0, OnContent = "", OffContent = "" };
                view.Toggled += (_, _) => Push(view.IsOn);
                return new(f, new SettingRow { Title = f.Title, Control = view }, () => view.IsOn = (bool)f.Get());
            }
            case ElementFieldKind.Font or ElementFieldKind.Choice:
            {
                var box = new ComboBox();
                IReadOnlyList<(string Name, string Value)> choices = Array.Empty<(string, string)>();
                box.SelectionChanged += (_, _) =>
                {
                    if (box.SelectedIndex >= 0) Push(choices[box.SelectedIndex].Value);
                };
                return new(f, new SettingRow { Title = f.Title, Control = box }, () =>
                {
                    string now = (string)f.Get();
                    IReadOnlyList<(string Name, string Value)> next = f.Kind == ElementFieldKind.Choice ? f.Choices : _vm!.FontsFor(f);
                    if (!next.SequenceEqual(choices))
                    {
                        choices = next;
                        box.ItemsSource = next.Select(c => c.Name).ToList();
                    }
                    box.SelectedIndex = choices.ToList().FindIndex(c => c.Value.Equals(now, StringComparison.OrdinalIgnoreCase));
                });
            }
            default:
            {
                var view = new SliderRow { Title = f.Title, Minimum = f.Minimum, Maximum = f.Maximum, Step = f.Step, Unit = f.Unit, ResetFollows = f.Follows };
                view.RegisterPropertyChangedCallback(SliderRow.ValueProperty, (_, _) => Push(view.Value));
                view.ResetClick += (_, _) => f.Reset?.Invoke();
                return new(f, view, () =>
                {
                    view.Value = (double)f.Get();
                    view.Following = f.Following;
                    view.CanReset = f.Changed && f.Effect.Length == 0;   // 效果整组恢复或移除
                });
            }
        }
    }
}
