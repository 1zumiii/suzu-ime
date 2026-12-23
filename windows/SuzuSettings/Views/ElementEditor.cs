using System.ComponentModel;
using Microsoft.UI.Xaml;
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
        var all = new StackPanel { Spacing = 11 };
        all.Children.Add(_shownRow);
        all.Children.Add(_note);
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
            view.Summary = fields.Any(f => f.Changed) ? "已修改" : "";
        }
        _syncing = false;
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
            }
            if (items.Count > 1 && items.All(f => f.Side >= 0 && f.Kind == ElementFieldKind.Slider))
            {
                BuildSideGroup(into, group.Key, items);
                continue;
            }
            List<Row> rows = items.Select(MakeRow).ToList();
            _rows.AddRange(rows);
            foreach (Row r in rows) into.Children.Add(r.View);
        }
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
                var view = new ColorSwatchButton { Title = f.Title };
                view.ColorPicked += (_, hex) => Push(hex);
                view.ResetClick += (_, _) => f.Reset?.Invoke();
                return new(f, view, () =>
                {
                    view.Hex = (string)f.Get();
                    view.Following = f.Following;
                    view.CanReset = f.Changed;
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
                var view = new SliderRow { Title = f.Title, Minimum = f.Minimum, Maximum = f.Maximum, Step = f.Step, Unit = f.Unit };
                view.RegisterPropertyChangedCallback(SliderRow.ValueProperty, (_, _) => Push(view.Value));
                view.ResetClick += (_, _) => f.Reset?.Invoke();
                return new(f, view, () =>
                {
                    view.Value = (double)f.Get();
                    view.Following = f.Following;
                    view.CanReset = f.Changed;
                });
            }
        }
    }
}
