using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Views;

/// <summary>选中元素的属性，按 <see cref="AppearanceViewModel.ElementFields"/> 生成控件。</summary>
public sealed class ElementEditor : UserControl
{
    private sealed record Row(ElementField Field, FrameworkElement View, Control Input, Action Sync)
    {
        public Row(ElementField field, Control view, Action sync) : this(field, view, view, sync) { }
    }

    private readonly ToggleSwitch _shown = new() { MinWidth = 0, OnContent = "", OffContent = "" };
    private readonly SettingRow _shownRow;
    private readonly TextBlock _note = new() { FontSize = 12, Opacity = 0.85, TextWrapping = TextWrapping.Wrap };
    private readonly TextBlock _footnote = new() { FontSize = 12, Opacity = 0.85, TextWrapping = TextWrapping.Wrap };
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
    private readonly List<(SettingGroup View, List<ElementField> Fields, string Key)> _groups = new();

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
        all.Children.Add(_footnote);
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
        _footnote.Text = vm.ElementFootnote;
        _footnote.Visibility = Shown(_footnote.Text.Length > 0);
        _body.Visibility = Shown(shown);
        SyncTop(vm, shown);
        _reset.Visibility = Shown(shown && vm.ElementChanged);
        foreach (Row r in _rows)
        {
            r.View.Visibility = Shown(Available(r.Field));
            r.Input.IsEnabled = r.Field.Enabled?.Invoke() != false;
            r.Sync();
        }
        foreach (Action sync in _syncs) sync();
        foreach (var (view, fields, _) in _groups)
        {
            view.Visibility = Shown(fields.Any(Available));
            view.Summary = fields[0].Summary is { } summary ? summary() : fields[0].Effect is { Length: > 0 } effect ? vm.EffectNote(effect) : fields.Any(f => f.Changed) ? "已修改" : "";
        }
        _syncing = false;
    }

    private void SyncTop(AppearanceViewModel vm, bool shown)
    {
        IReadOnlyList<string> names = vm.StateNames;
        _top.Visibility = Shown(shown && (names.Count > 0 || vm.Effects.Count > 0));
        _add.Visibility = Shown(vm.Effects.Count > 0);
        _add.IsEnabled = vm.Effects.Any(e => vm.EffectOf(e) == EffectState.None);
        _states.Visibility = Shown(names.Count > 0);
        if (names.Count == 0) return;
        if (!names.SequenceEqual(_stateNames))
        {
            _stateNames = names;
            _states.Items.Clear();
            foreach (string name in names) _states.Items.Add(new SelectorBarItem { Text = name });
        }
        _states.SelectedItem = _states.Items[vm.StateIndex];
    }

    private void FillAddMenu()
    {
        _addMenu.Items.Clear();
        if (_vm is not { } vm) return;
        foreach (string effect in vm.Effects.Where(e => vm.EffectOf(e) == EffectState.None))
        {
            var item = new MenuFlyoutItem { Text = vm.EffectTitle(effect) };
            item.Click += (_, _) =>
            {
                _expanded[item.Text] = true;   // 加上就是要调
                foreach (var (view, _, _) in _groups.Where(g => g.View.Title == item.Text)) view.IsExpanded = true;
                vm.AddEffect(effect);
            };
            _addMenu.Items.Add(item);
        }
    }

    private static bool Available(ElementField f) => f.Available?.Invoke() != false;

    private static Visibility Shown(bool on) => on ? Visibility.Visible : Visibility.Collapsed;

    private void Build(IReadOnlyList<ElementField> fields)
    {
        foreach (var (view, _, key) in _groups) _expanded[key] = view.IsExpanded;
        _rows.Clear();
        _syncs.Clear();
        _groups.Clear();
        _body.Children.Clear();
        string section = "";
        foreach (List<ElementField> items in Blocks(fields, f => (f.Section, Box(f))))
        {
            ElementField first = items[0];
            if (first.Section != section && (section = first.Section).Length > 0)
                AddSectionTitle(first, fields.Where(f => f.Section == first.Section).ToList());
            if (first.Kind == ElementFieldKind.Mark)
            {
                AddMark(first);
                continue;
            }
            string box = Box(first);
            if (box.Length == 0)
            {
                AddRows(_body, items);
                continue;
            }
            bool advanced = box == Advanced;
            string key = advanced ? $"{_vm!.SelectedElement}/{box}" : box;
            var into = new StackPanel { Spacing = 11 };
            var view = new SettingGroup { Title = box, Body = into, IsExpanded = _expanded.GetValueOrDefault(key, !advanced) };
            _groups.Add((view, items, key));
            _body.Children.Add(view);
            if (first.Effect.Length == 0)
            {
                AddRows(into, items, captions: advanced);
                continue;
            }
            AddEffectControls(view, first.Effect);
            AddRows(into, items.Where(f => !f.Advanced).ToList());
            if (items.Where(f => f.Advanced).ToList() is { Count: > 0 } fine) AddFold(into, box, fine);
            AddFollowButton(into, first.Effect);
        }
    }

    private const string Advanced = "高级";

    /// <summary>放在哪个可折叠的框里，空的直接平铺。</summary>
    private static string Box(ElementField f) => f.Effect.Length == 0 && f.Advanced ? Advanced : f.Group;

    /// <summary>一组控件；captions 为真时，组名写成一行小标题。</summary>
    private void AddRows(Panel into, IReadOnlyList<ElementField> fields, bool captions = false)
    {
        string caption = "";
        foreach (List<ElementField> items in Blocks(fields, f => (f.Group, IsSide(f))))
        {
            ElementField first = items[0];
            if (captions && first.Group != caption && (caption = first.Group).Length > 0)
            {
                var title = new TextBlock { Text = caption, FontSize = 11.5, Opacity = 0.75, Margin = new Thickness(0, 4, 0, 0) };
                List<ElementField> under = fields.Where(f => f.Group == first.Group).ToList();
                into.Children.Add(title);
                _syncs.Add(() => title.Visibility = Shown(under.Any(Available)));
            }
            if (items.Count > 1 && IsSide(first))
            {
                BuildSideGroup(into, first.Group, items);
                continue;
            }
            foreach (Row r in items.Select(MakeRow))
            {
                _rows.Add(r);
                into.Children.Add(r.View);
            }
        }
    }

    /// <summary>效果里的“高级”：一行标题，点开才显示。</summary>
    private void AddFold(Panel into, string effect, List<ElementField> fields)
    {
        string key = $"{effect}/{Advanced}";
        var body = new StackPanel { Spacing = 11 };
        var arrow = new FontIcon { FontSize = 10 };
        var text = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6, Children = { new TextBlock { Text = Advanced, FontSize = 12 }, arrow } };
        var toggle = new Button
        {
            Content = text, Padding = new Thickness(6, 4, 6, 4), Margin = new Thickness(-6, 0, 0, 0), MinWidth = 0, BorderThickness = new Thickness(0),
            Background = new Microsoft.UI.Xaml.Media.SolidColorBrush(Microsoft.UI.Colors.Transparent),
        };
        void Refresh()
        {
            bool open = _expanded.GetValueOrDefault(key), any = fields.Any(Available);
            arrow.Glyph = open ? "\uE70E" : "\uE70D";
            AutomationProperties.SetName(toggle, $"{effect}高级，{(open ? "已展开" : "已收起")}");
            toggle.Visibility = Shown(any);
            body.Visibility = Shown(any && open);
        }
        toggle.Click += (_, _) =>
        {
            _expanded[key] = !_expanded.GetValueOrDefault(key);
            Refresh();
        };
        AddRows(body, fields);
        into.Children.Add(toggle);
        into.Children.Add(body);
        _syncs.Add(Refresh);
    }

    /// <summary>没有参数的效果：一行名字和“－”。</summary>
    private void AddMark(ElementField f)
    {
        var remove = new Button { Content = new FontIcon { Glyph = "\uE738", FontSize = 11 }, Padding = new Thickness(6, 5, 6, 5), MinWidth = 0 };
        AutomationProperties.SetName(remove, $"移除{f.Group}");
        ToolTipService.SetToolTip(remove, $"移除{f.Group}");
        remove.Click += (_, _) => _vm?.RemoveEffect(f.Effect);
        var row = new SettingRow { Title = f.Group, Control = remove };
        _body.Children.Add(row);
        _syncs.Add(() =>
        {
            row.Visibility = Shown(Available(f));
            remove.IsEnabled = f.Enabled?.Invoke() != false;
        });
    }

    private static bool IsSide(ElementField f) => f.Side >= 0 && f.Kind == ElementFieldKind.Slider;

    /// <summary>按表里的顺序，相邻的同一类放在一起。</summary>
    private static IEnumerable<List<ElementField>> Blocks<T>(IReadOnlyList<ElementField> fields, Func<ElementField, T> key)
    {
        var block = new List<ElementField>();
        foreach (ElementField f in fields)
        {
            if (block.Count > 0 && !Equals(key(f), key(block[0])))
            {
                yield return block;
                block = new();
            }
            block.Add(f);
        }
        if (block.Count > 0) yield return block;
    }

    /// <summary>一段的分隔线和标题，段里有东西可看时才显示。</summary>
    private void AddSectionTitle(ElementField first, List<ElementField> fields)
    {
        var title = new TextBlock { Style = (Style)Application.Current.Resources["InspectorSectionTitleStyle"], Margin = new Thickness(0, 8, 0, 0) };
        _body.Children.Add(title);
        _syncs.Add(() =>
        {
            title.Text = first.SectionNow?.Invoke() ?? first.Section;
            title.Visibility = Shown(fields.Any(Available));
        });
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

        var all = new StackPanel { Spacing = 11 };
        all.Children.Add(bar);
        all.Children.Add(slider);
        _syncs.Add(() =>
        {
            SyncGroup();
            all.Visibility = Shown(items.Any(Available));
        });
        into.Children.Add(all);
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
                var view = new ColorSwatchButton { Title = f.Title, ResetFollows = f.Follows, Opaque = f.Opaque };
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
                return WithTitle(f, view, () => view.IsOn = (bool)f.Get());
            }
            case ElementFieldKind.Font or ElementFieldKind.Choice:
            {
                var box = new ComboBox();
                IReadOnlyList<(string Name, string Value)> choices = Array.Empty<(string, string)>();
                box.SelectionChanged += (_, _) =>
                {
                    if (box.SelectedIndex >= 0) Push(choices[box.SelectedIndex].Value);
                };
                return WithTitle(f, box, () =>
                {
                    string now = (string)f.Get();
                    IReadOnlyList<(string Name, string Value)> next = f.Kind == ElementFieldKind.Font ? _vm!.FontsFor(f) : f.ChoicesNow?.Invoke() ?? f.Choices;
                    if (!next.SequenceEqual(choices))
                    {
                        choices = next;
                        box.ItemsSource = next.Select(c => c.Name).ToList();
                    }
                    box.SelectedIndex = choices.ToList().FindIndex(c => c.Value.Equals(now, StringComparison.OrdinalIgnoreCase));
                });
            }
            case ElementFieldKind.Text:
            {
                var box = new TextBox { MaxLength = f.Longest };
                string shown = "";
                // 焦点离开的当下就提交，等 LostFocus 时可能已经选中了别的部件，名字会写错地方
                box.LosingFocus += (_, _) => Push(box.Text);
                box.KeyDown += (_, e) =>
                {
                    if (e.Key != Windows.System.VirtualKey.Enter) return;
                    e.Handled = true;
                    FocusManager.TryMoveFocus(FocusNavigationDirection.Next, new FindNextElementOptions { SearchRoot = XamlRoot.Content });
                };
                return WithTitle(f, box, () =>
                {
                    string now = (string)f.Get();
                    if (now != shown || box.FocusState == FocusState.Unfocused) box.Text = shown = now;   // 正在输入时不回填
                });
            }
            case ElementFieldKind.Buttons:
            {
                var panel = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
                foreach (ElementButton b in f.Buttons)
                {
                    var button = new Button { Content = b.Name, Padding = new Thickness(10, 4, 10, 4), FontSize = 12 };
                    button.Click += (_, _) => b.Run();
                    panel.Children.Add(button);
                }
                return WithTitle(f, panel, () =>
                {
                    for (int i = 0; i < f.Buttons.Count; i++) ((Button)panel.Children[i]).IsEnabled = f.Buttons[i].Enabled?.Invoke() != false;
                });
            }
            case ElementFieldKind.Ramp:
            {
                var view = new GradientBar { Title = f.Title };
                view.Changed += (_, stops) => Push(stops);
                return new(f, view, () => view.Stops = (IReadOnlyList<ColorStop>)f.Get());
            }
            case ElementFieldKind.Stroke or ElementFieldKind.StrokePresets:
                return new(f, new StrokeEditor(presets: f.Kind == ElementFieldKind.StrokePresets) { Model = f.Stroke }, () => { });
            default:
            {
                var view = new SliderRow { Title = f.Title, Minimum = f.Minimum, Maximum = f.Maximum, Step = f.Step, Unit = f.Unit, ResetFollows = f.Follows };
                view.RegisterPropertyChangedCallback(SliderRow.ValueProperty, (_, _) => Push(view.Value));
                view.ResetClick += (_, _) => f.Reset?.Invoke();
                var note = new TextBlock { FontSize = 11.5, Opacity = 0.85, TextWrapping = TextWrapping.Wrap };
                var all = new StackPanel();
                all.Children.Add(view);
                all.Children.Add(note);
                return new(f, all, view, () =>
                {
                    note.Text = f.Note?.Invoke() ?? "";
                    note.Visibility = Shown(note.Text.Length > 0);
                    view.Title = f.Label;
                    if (f.MaximumNow is { } most) view.Maximum = most();
                    view.Value = (double)f.Get();
                    view.Following = f.Following;
                    view.CanReset = f.Changed && f.Effect.Length == 0;   // 效果整组恢复或移除
                });
            }
        }
    }

    /// <summary>标题、说明和一个控件。</summary>
    private static Row WithTitle(ElementField f, FrameworkElement input, Action sync)
    {
        var row = new SettingRow { Control = input };
        return new(f, row, () =>
        {
            row.Title = f.Label;
            row.Description = f.Note?.Invoke() ?? "";
            sync();
        });
    }
}
