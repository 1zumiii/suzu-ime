using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Views;

/// <summary>选中元素的属性，按 <see cref="AppearanceViewModel.InspectorCards"/> 生成卡片。只建正在看的那一页，收起的到展开时才建。</summary>
public sealed class ElementEditor : UserControl
{
    /// <summary>一组行。展开过才有控件。</summary>
    private sealed class Rows
    {
        public required Action<List<Action>> Make { get; init; }
        public List<Action> Syncs { get; } = new();
        public bool Built { get; set; }
    }

    private sealed record Section(InspectorCard Card, StudioCard View, Rows Main, FoldGroup? Fold, Rows? Folded);

    private readonly ToggleSwitch _shown = new();
    private readonly StudioCard _shownCard, _noteCard, _hintCard;
    private readonly TextBlock _note = RowLook.Text(), _hint = RowLook.Text(), _footnote = RowLook.Text(size: 10.5);
    private readonly StackPanel _body = new() { Spacing = 8 };
    private readonly Button _add;
    private readonly TextBlock _addText = new() { FontSize = 12, FontWeight = Microsoft.UI.Text.FontWeights.Medium };
    private readonly MenuFlyout _addMenu = new();
    private readonly List<Section> _sections = new();

    /// <summary>换选别的元素再回来，选中的边保持不变。</summary>
    private readonly Dictionary<string, int> _selectedSide = new();
    private AppearanceViewModel? _vm;
    private IReadOnlyList<InspectorCard>? _cards;
    private UIElement? _beforeLast;
    private int _page;
    private bool _syncing, _queued;

    public ElementEditor()
    {
        _shownCard = new StudioCard { Body = new SettingRow { Title = "显示", Control = _shown } };
        _noteCard = new StudioCard { Body = _note };
        _hintCard = new StudioCard { Body = _hint };
        _footnote.Margin = new Thickness(4, 0, 4, 0);
        _shown.Toggled += (_, _) =>
        {
            if (!_syncing && _vm != null) _vm.SelectedShown = _shown.IsOn;
        };
        _add = AddButton();
        Content = new StackPanel { Spacing = 8, Children = { _shownCard, _noteCard, _body, _hintCard, _add, _footnote } };
    }

    /// <summary>排在“移除场景”这类最后一张卡片前面的内容。</summary>
    public UIElement? BeforeLast
    {
        get => _beforeLast;
        set
        {
            _beforeLast = value;
            _cards = null;
        }
    }

    /// <summary>虚线框的按钮，点开是还能加的效果。</summary>
    private Button AddButton()
    {
        var plus = new FontIcon { Glyph = "\uE710", FontSize = 10 };
        var dash = new Microsoft.UI.Xaml.Shapes.Rectangle { RadiusX = 8, RadiusY = 8, StrokeThickness = 1, StrokeDashArray = new DoubleCollection { 4, 3 } };
        var label = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center, Children = { plus, _addText } };
        Button b = StudioCard.Plain(new Grid { Height = 30, Children = { dash, label } });
        b.Height = 30;
        b.Padding = new Thickness(0);
        b.CornerRadius = new CornerRadius(8);
        b.HorizontalAlignment = HorizontalAlignment.Stretch;
        b.HorizontalContentAlignment = HorizontalAlignment.Stretch;
        void Apply()
        {
            ElementTheme theme = ThemeBrushes.ThemeOf(this);
            plus.Foreground = _addText.Foreground = ThemeBrushes.Get("StudioAccentBrush", theme);
            dash.Stroke = ThemeBrushes.Get("StudioAccentLineBrush", theme);
        }
        Apply();
        ActualThemeChanged += (_, _) => Apply();
        _addMenu.Opening += (_, _) => FillAddMenu();
        b.Flyout = _addMenu;
        return b;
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
        if (e.PropertyName is nameof(AppearanceViewModel.SelectedElement) or nameof(AppearanceViewModel.InspectorPage))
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
        IReadOnlyList<InspectorCard> cards = vm.InspectorCards;
        if (!ReferenceEquals(_cards, cards) || _page != vm.InspectorPage) Build(cards, _page = vm.InspectorPage);
        Visibility = Shown(cards.Count > 0);
        bool shown = !vm.SelectedCanHide || vm.SelectedShown;
        _shownCard.Visibility = Shown(vm.SelectedCanHide && _page == 0);
        _shown.IsOn = shown;
        _note.Text = vm.ElementNote;
        _noteCard.Visibility = Shown(_note.Text.Length > 0);
        _footnote.Text = vm.ElementFootnote;
        _footnote.Visibility = Shown(_footnote.Text.Length > 0 && _page == 0);
        _body.Visibility = Shown(shown);
        _hint.Text = vm.NoEffectHint;
        _hintCard.Visibility = Shown(shown && _hint.Text.Length > 0);
        _addText.Text = vm.AddEffectTitle;
        _add.Visibility = Shown(shown && vm.EffectsToAdd.Count > 0);
        foreach (Section s in _sections) Sync(vm, s);
        _syncing = false;
    }

    private static void Sync(AppearanceViewModel vm, Section s)
    {
        InspectorCard card = s.Card;
        StudioCard view = s.View;
        EffectState state = card.Effect.Length > 0 ? vm.EffectOf(card.Effect) : EffectState.Own;
        bool rows = card.Rows.Any(Available), fold = card.Fold.Any(Available);
        view.Visibility = Shown(rows || fold || state == EffectState.Off);
        if (view.Visibility == Visibility.Collapsed) return;
        if (card.TitleNow is { } title) view.Title = title();
        if (card.Effect.Length > 0)
        {
            view.Note = state == EffectState.Off ? "已关闭" : vm.EffectNote(card.Effect);
            view.CanRemove = state != EffectState.Off;
            view.RemoveEnabled = card.All.First().Enabled?.Invoke() != false;
        }
        if (!view.IsOpen) return;
        Fill(s.Main);
        if (s.Fold is not { } group) return;
        group.Visibility = Shown(fold);
        group.HasLine = rows;
        group.Note = vm.FoldNote(card);
        if (fold && group.IsOpen) Fill(s.Folded!);
    }

    private static void Fill(Rows rows)
    {
        if (!rows.Built)
        {
            rows.Built = true;
            rows.Make(rows.Syncs);
        }
        foreach (Action sync in rows.Syncs) sync();
    }

    private void FillAddMenu()
    {
        _addMenu.Items.Clear();
        if (_vm is not { } vm) return;
        foreach (EffectMenuGroup group in vm.EffectsToAdd)
        {
            if (_addMenu.Items.Count > 0) _addMenu.Items.Add(new MenuFlyoutSeparator());
            _addMenu.Items.Add(new MenuFlyoutItem { Text = group.Title, IsEnabled = false, FontSize = 11 });
            foreach (string effect in group.Effects)
            {
                string title = vm.EffectTitle(effect);
                var item = new MenuFlyoutItem { Text = title };
                item.Click += (_, _) =>
                {
                    StudioLayout.Shared.Groups.Remove("-" + title);   // 加上就是要调
                    vm.AddEffect(effect);
                };
                _addMenu.Items.Add(item);
            }
        }
    }

    private static bool Available(ElementField f) => f.Available?.Invoke() != false;

    private static Visibility Shown(bool on) => on ? Visibility.Visible : Visibility.Collapsed;

    // ---------------------------------------------------------------- 卡片

    private void Build(IReadOnlyList<InspectorCard> cards, int page)
    {
        _cards = cards;
        _sections.Clear();
        _body.Children.Clear();
        foreach (InspectorCard card in cards.Where(c => _vm!.PageOf(c) == page))
        {
            if (card.Rows.Any(f => f.Last)) AddBeforeLast();
            Section s = MakeSection(card);
            _sections.Add(s);
            _body.Children.Add(s.View);
        }
        if (page == 0) AddBeforeLast();
    }

    private void AddBeforeLast()
    {
        if (_beforeLast != null && !_body.Children.Contains(_beforeLast)) _body.Children.Add(_beforeLast);
    }

    private Section MakeSection(InspectorCard card)
    {
        var stack = new StackPanel { Spacing = RowLook.Spacing };
        var main = new StackPanel { Spacing = RowLook.Spacing };
        stack.Children.Add(main);
        var view = new StudioCard { Title = card.Title, Glyph = card.Glyph, Tone = card.Tone, Body = stack, Bare = card.Bare, CanPlay = card.Action >= 0 };
        view.PlayClick += (_, _) => _vm?.PlayAction(card.Action);
        view.RemoveClick += (_, _) => _vm?.RemoveEffect(card.Effect);
        view.Opened += (_, _) => Sync();
        var rows = new Rows
        {
            Make = syncs =>
            {
                AddRows(main, card.Rows.Where(f => f.Kind != ElementFieldKind.Mark).ToList(), syncs);
                if (card.Effect.Length > 0) AddFollowButton(main, card.Effect, syncs);
                syncs.Add(() => main.Visibility = Shown(main.Children.Any(c => c.Visibility == Visibility.Visible)));
            },
        };
        if (card.Fold.Count == 0) return new(card, view, rows, null, null);

        var inside = new StackPanel { Spacing = RowLook.Spacing };
        var fold = new FoldGroup { Title = card.FoldTitle, Key = card.FoldKey, Body = inside };
        fold.Opened += (_, _) => Sync();
        stack.Children.Add(fold);
        var folded = new Rows { Make = syncs => AddRows(inside, card.Fold, syncs) };
        return new(card, view, rows, fold, folded);
    }

    /// <summary>明确关掉以后，或者自己设过、去掉后会跟随别处时，可以恢复跟随。</summary>
    private void AddFollowButton(Panel into, string effect, List<Action> syncs)
    {
        var follow = new Button { Content = "恢复跟随" };
        follow.Click += (_, _) => _vm?.FollowEffect(effect);
        var row = new SettingRow { Control = follow };
        into.Children.Add(row);
        syncs.Add(() => row.Visibility = Shown(_vm is { } vm && vm.EffectOf(effect) is var now && (now == EffectState.Off || (now == EffectState.Own && vm.EffectInherits(effect)))));
    }

    // ---------------------------------------------------------------- 行

    private void AddRows(Panel into, IReadOnlyList<ElementField> fields, List<Action> syncs)
    {
        foreach (List<ElementField> items in Blocks(fields, f => f.Axis != null ? ("axis", f.Axis.Row) : f.Side >= 0 ? ("side", f.Group) : ("", "")))
        {
            ElementField first = items[0];
            if (first.Axis != null)
            {
                var row = new VectorRow(items);
                into.Children.Add(row);
                syncs.Add(row.Sync);
            }
            else if (first.Side >= 0 && items.Count > 1) AddSides(into, items, syncs);
            else
            {
                foreach (ElementField f in items)
                {
                    var (view, sync) = MakeRow(f);
                    into.Children.Add(view);
                    syncs.Add(() =>
                    {
                        bool on = Available(f);
                        view.Visibility = Shown(on);
                        if (!on) return;
                        if (view is Control c) c.IsEnabled = f.Enabled?.Invoke() != false;
                        sync();
                    });
                }
            }
        }
    }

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

    /// <summary>分边、分角的几项合为一行图标加一条滑块，单独设过的带小圆点。</summary>
    private void AddSides(Panel into, List<ElementField> items, List<Action> syncs)
    {
        ElementField first = items[0];
        string key = $"{_vm!.InspectorKey}/{first.Group}";
        var bar = new SideSelectorBar();
        bar.SetItems(items.Select(f => new SideSelectorBar.Item(f.Side, SideName(f))).ToList());
        bar.SelectedIndex = Math.Clamp(_selectedSide.GetValueOrDefault(key), 0, items.Count - 1);
        var slider = new SliderRow();

        void SyncGroup()
        {
            ElementField now = items[bar.SelectedIndex];
            slider.Title = SideName(now);
            slider.Minimum = now.Minimum;
            slider.Maximum = now.Maximum;
            slider.Step = now.Step;
            slider.Unit = now.Unit;
            slider.Value = (double)now.Get();
            slider.Following = now.Following;
            slider.CanReset = now.Changed && now.Reset != null;
            slider.ResetFollows = now.Follows;
            bar.SyncStates(i => items[i].IsSet != null ? items[i].Changed : (double)items[i].Get() > 0,
                i => SliderValueFormat.Format((double)items[i].Get(), items[i].Step, items[i].Unit, items[i].Following));
        }

        bar.SelectedChanged += (_, index) =>
        {
            _selectedSide[key] = index;
            _syncing = true;
            SyncGroup();
            _syncing = false;
        };
        slider.RegisterPropertyChangedCallback(SliderRow.ValueProperty, (_, _) =>
        {
            if (!_syncing) items[bar.SelectedIndex].Set(slider.Value);
        });
        slider.ResetClick += (_, _) => items[bar.SelectedIndex].Reset?.Invoke();

        var all = new StackPanel { Spacing = RowLook.Spacing };
        if (first.Group.StartsWith("单独", StringComparison.Ordinal))
        {
            TextBlock caption = RowLook.Text(size: 10.5);
            caption.Text = first.Group;
            all.Children.Add(caption);
        }
        all.Children.Add(bar);
        all.Children.Add(slider);
        into.Children.Add(all);
        syncs.Add(() =>
        {
            bool on = items.Any(Available);
            all.Visibility = Shown(on);
            if (!on) return;
            bar.IsEnabled = slider.IsEnabled = first.Enabled?.Invoke() != false;
            SyncGroup();
        });

        static string SideName(ElementField f) => f.SideTitle.Length > 0 ? f.SideTitle : f.Title;
    }

    private (FrameworkElement View, Action Sync) MakeRow(ElementField f)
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
                return (view, () =>
                {
                    view.Title = f.Label;
                    view.Hex = (string)f.Get();
                    view.Following = f.Following;
                    view.CanReset = f.Changed && f.Effect.Length == 0;   // 效果整组恢复或移除
                });
            }
            case ElementFieldKind.Toggle:
            {
                var view = new ToggleSwitch();
                view.Toggled += (_, _) => Push(view.IsOn);
                return WithTitle(f, view, () => view.IsOn = (bool)f.Get());
            }
            case ElementFieldKind.Choice when f.Segmented:
            {
                var view = new Segments();
                if (f.Title.Length == 0) view.HorizontalAlignment = HorizontalAlignment.Stretch;   // 没有标题，占满一行
                string[] names = f.Choices.Select(c => c.Name).ToArray();
                view.Picked += i => Push(f.Choices[i].Value);
                return WithTitle(f, view, () =>
                {
                    string now = (string)f.Get();
                    view.Show(names, f.Choices.ToList().FindIndex(c => c.Value == now));
                });
            }
            case ElementFieldKind.Font or ElementFieldKind.Choice:
                return MakeChoice(f, Push);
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
                    Push(box.Text);
                    box.SelectAll();
                };
                return WithTitle(f, box, () =>
                {
                    string now = (string)f.Get();
                    if (now != shown || box.FocusState == FocusState.Unfocused) box.Text = shown = now;   // 正在输入时不回填
                });
            }
            case ElementFieldKind.Buttons when f.Buttons.Count == 0:
            {
                TextBlock text = RowLook.Text();
                return (text, () => text.Text = f.Label);
            }
            case ElementFieldKind.Buttons:
            {
                var panel = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6 };
                foreach (ElementButton b in f.Buttons)
                {
                    var button = new Button { Content = b.Name };
                    if (b.Menu is { } menu) AddMenu(button, menu);
                    else button.Click += (_, _) => b.Run();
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
                return (view, () => view.Stops = (IReadOnlyList<ColorStop>)f.Get());
            }
            case ElementFieldKind.Stroke or ElementFieldKind.StrokePresets:
                return (new StrokeEditor(presets: f.Kind == ElementFieldKind.StrokePresets) { Model = f.Stroke }, () => { });
            default:
                return MakeSlider(f, Push);
        }
    }

    private static void AddMenu(Button button, IReadOnlyList<ElementButton> items)
    {
        var flyout = new MenuFlyout();
        foreach (ElementButton i in items)
        {
            var item = new MenuFlyoutItem { Text = i.Name };
            item.Click += (_, _) => i.Run();
            flyout.Items.Add(item);
        }
        string name = (string)button.Content;
        button.Flyout = flyout;
        button.Content = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6, Children = { new TextBlock { Text = name }, new FontIcon { Glyph = "\uE70D", FontSize = 8 } } };
        AutomationProperties.SetName(button, name);
    }

    private (FrameworkElement, Action) MakeChoice(ElementField f, Action<object> push)
    {
        bool font = f.Kind == ElementFieldKind.Font;
        var box = new ComboBox { HorizontalAlignment = font ? HorizontalAlignment.Stretch : HorizontalAlignment.Left };
        IReadOnlyList<(string Name, string Value)> choices = Array.Empty<(string, string)>();
        box.SelectionChanged += (_, _) =>
        {
            if (box.SelectedIndex >= 0) push(choices[box.SelectedIndex].Value);
        };
        FrameworkElement input = box;
        if (f.Buttons.Count > 0)
        {
            RowLook.Shrink(box);
            AutomationProperties.SetName(box, f.Title);
            var line = new Grid { ColumnSpacing = 6 };
            line.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            line.Children.Add(box);
            foreach (ElementButton b in f.Buttons)
            {
                Button button = CenterButton(b);
                Grid.SetColumn(button, line.ColumnDefinitions.Count);
                line.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
                line.Children.Add(button);
            }
            input = new ContentControl { Content = line, IsTabStop = false, HorizontalContentAlignment = HorizontalAlignment.Stretch };
        }
        return WithTitle(f, input, () =>
        {
            string now = (string)f.Get();
            IReadOnlyList<(string Name, string Value)> next = font ? _vm!.FontsFor(f) : f.ChoicesNow?.Invoke() ?? f.Choices;
            if (!next.SequenceEqual(choices))
            {
                choices = next;
                box.ItemsSource = next.Select(c => c.Name).ToList();
            }
            box.SelectedIndex = choices.ToList().FindIndex(c => c.Value.Equals(now, StringComparison.OrdinalIgnoreCase));
        });
    }

    /// <summary>居中的图标：一条中线，穿过一长一短两块。</summary>
    private static Button CenterButton(ElementButton b)
    {
        bool upright = b.CenterAxis == 0;
        Microsoft.UI.Xaml.Shapes.Rectangle Bar(double along, double across, double at)
        {
            var bar = new Microsoft.UI.Xaml.Shapes.Rectangle
            {
                Width = upright ? along : across, Height = upright ? across : along, RadiusX = 1, RadiusY = 1,
                Margin = upright ? new Thickness(0, at, 0, -at) : new Thickness(at, 0, -at, 0),
            };
            void Apply() => bar.Fill = ThemeBrushes.Get("TextFillColorSecondaryBrush", ThemeBrushes.ThemeOf(bar));
            Apply();
            bar.ActualThemeChanged += (_, _) => Apply();
            return bar;
        }
        var button = new Button { Content = new Grid { Width = 14, Height = 14, Children = { Bar(1, 14, 0), Bar(12, 3, -3), Bar(7, 3, 3) } } };
        RowLook.Shrink(button);
        button.Width = 26;
        button.Padding = new Thickness(0);
        StudioCard.Tell(button, b.Name);
        button.Click += (_, _) => b.Run();
        return button;
    }

    private static (FrameworkElement, Action) MakeSlider(ElementField f, Action<object> push)
    {
        var view = new SliderRow { Title = f.Title, Minimum = f.Minimum, Maximum = f.Maximum, Step = f.Step, Unit = f.Unit, ResetFollows = f.Follows };
        view.RegisterPropertyChangedCallback(SliderRow.ValueProperty, (_, _) => push(view.Value));
        view.ResetClick += (_, _) => f.Reset?.Invoke();
        TextBlock note = RowLook.Text(size: 10.5);
        note.Visibility = Visibility.Collapsed;
        var all = new ContentControl
        {
            IsTabStop = false, HorizontalContentAlignment = HorizontalAlignment.Stretch,
            Content = f.Note == null ? view : new StackPanel { Spacing = 2, Children = { view, note } },
        };
        return (all, () =>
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

    /// <summary>标题、说明和一个控件。</summary>
    private static (FrameworkElement, Action) WithTitle(ElementField f, FrameworkElement input, Action sync)
    {
        var row = new SettingRow { Control = input };
        return (row, () =>
        {
            row.Title = f.Label;
            row.Description = f.Note?.Invoke() ?? "";
            sync();
        });
    }
}
