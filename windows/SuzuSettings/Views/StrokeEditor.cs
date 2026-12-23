using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Views;

/// <summary>分别设置描边的边和角：开关、九宫格、选中位置的粗细和长度。内容见 <see cref="StrokeModel"/>。</summary>
public sealed class StrokeEditor : UserControl
{
    public static readonly DependencyProperty ModelProperty = DependencyProperty.Register(
        nameof(Model), typeof(StrokeModel), typeof(StrokeEditor), new PropertyMetadata(null, (d, e) => ((StrokeEditor)d).Attach((StrokeModel?)e.OldValue)));

    private readonly ToggleSwitch _segmented = new() { MinWidth = 0, OnContent = "", OffContent = "" };
    private readonly ToggleSwitch _round = new() { MinWidth = 0, OnContent = "", OffContent = "" };
    private readonly Button[] _cells = new Button[StrokeModel.Cells.Count];
    private readonly SliderRow _width = new() { Minimum = 0, Maximum = 8, Step = 0.25, Unit = "px" };
    private readonly SliderRow _span = new() { Title = "长度", Minimum = 0, Maximum = 100, Step = 5, Unit = "%" };
    private readonly StackPanel _details = new() { Spacing = 11 };
    private bool _syncing;

    public StrokeEditor()
    {
        var grid = new Grid { ColumnSpacing = 4, RowSpacing = 4 };
        for (int i = 0; i < 3; i++)
        {
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            grid.RowDefinitions.Add(new RowDefinition { Height = new GridLength(34) });
        }
        for (int i = 0; i < _cells.Length; i++)
        {
            int cell = i;
            var button = new Button
            {
                HorizontalAlignment = HorizontalAlignment.Stretch, VerticalAlignment = VerticalAlignment.Stretch,
                Padding = new Thickness(2), FontSize = 11.5,
            };
            button.Click += (_, _) =>
            {
                if (Model is { } m) m.Selected = cell;
            };
            Grid.SetRow(button, i / 3);
            Grid.SetColumn(button, i % 3);
            grid.Children.Add(button);
            _cells[i] = button;
        }
        var bar = new Button { Content = "左侧强调条", Padding = new Thickness(10, 4, 10, 4), FontSize = 12, HorizontalAlignment = HorizontalAlignment.Right };
        bar.Click += (_, _) => Model?.LeftBar();

        _details.Children.Add(grid);
        _details.Children.Add(_width);
        _details.Children.Add(_span);
        _details.Children.Add(new SettingRow { Title = "圆头端点", Control = _round });
        var all = new StackPanel { Spacing = 11 };
        all.Children.Add(new SettingRow { Title = "独立设置边角", Control = _segmented });
        all.Children.Add(_details);
        all.Children.Add(bar);
        Content = all;

        _segmented.Toggled += (_, _) => Push(m => m.Segmented = _segmented.IsOn);
        _round.Toggled += (_, _) => Push(m => m.Round = _round.IsOn);
        _width.RegisterPropertyChangedCallback(SliderRow.ValueProperty, (_, _) => Push(m => m.Width = _width.Value));
        _span.RegisterPropertyChangedCallback(SliderRow.ValueProperty, (_, _) => Push(m => m.Span = _span.Value));
        Loaded += (_, _) => Sync();
        ActualThemeChanged += (_, _) => Sync();
    }

    public StrokeModel? Model
    {
        get => (StrokeModel?)GetValue(ModelProperty);
        set => SetValue(ModelProperty, value);
    }

    private void Attach(StrokeModel? old)
    {
        if (old != null) old.PropertyChanged -= OnModelChanged;
        if (Model != null) Model.PropertyChanged += OnModelChanged;
        Sync();
    }

    private void OnModelChanged(object? sender, PropertyChangedEventArgs e) => Sync();

    private void Push(Action<StrokeModel> change)
    {
        if (!_syncing && Model is { } m) change(m);
    }

    private void Sync()
    {
        if (Model is not { } m) return;
        _syncing = true;
        _segmented.IsOn = m.Segmented;
        _details.Visibility = m.Segmented ? Visibility.Visible : Visibility.Collapsed;
        _round.IsOn = m.Round;
        _width.Title = m.SelectedName + "粗细";
        _width.Value = m.Width;
        _span.Visibility = m.HasSpan ? Visibility.Visible : Visibility.Collapsed;
        _span.Value = m.Span;
        for (int i = 0; i < _cells.Length; i++)
        {
            string name = StrokeModel.Cells[i].Name;
            bool on = m.WidthOf(i) > 0, selected = i == m.Selected;
            _cells[i].Content = name;
            _cells[i].Opacity = on ? 1 : 0.55;
            _cells[i].BorderThickness = new Thickness(selected ? 2 : 1);
            _cells[i].BorderBrush = ThemeBrushes.Get(selected ? "AccentFillColorDefaultBrush" : "StudioDividerBrush", ThemeBrushes.ThemeOf(this));
            AutomationProperties.SetName(_cells[i], $"{name}，{(on ? $"{m.WidthOf(i):0.##} px" : "不画")}{(selected ? "，已选中" : "")}");
        }
        _syncing = false;
    }
}
