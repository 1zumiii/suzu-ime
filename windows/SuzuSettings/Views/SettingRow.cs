using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Markup;
using SuzuSettings.Models;
using SuzuSettings.Services;
using Windows.System;

namespace SuzuSettings.Views;

/// <summary>
/// 属性栏里的一项：标题（可带一行说明）和控件。下拉框、数值框和文本框放在标题下面、占满宽度，
/// 开关和按钮放在标题右边。
/// </summary>
[ContentProperty(Name = nameof(Control))]
public sealed class SettingRow : UserControl
{
    public static readonly DependencyProperty TitleProperty = DependencyProperty.Register(
        nameof(Title), typeof(string), typeof(SettingRow), new PropertyMetadata("", (d, _) => ((SettingRow)d).Refresh()));

    public static readonly DependencyProperty DescriptionProperty = DependencyProperty.Register(
        nameof(Description), typeof(string), typeof(SettingRow), new PropertyMetadata("", (d, _) => ((SettingRow)d).Refresh()));

    public static readonly DependencyProperty ControlProperty = DependencyProperty.Register(
        nameof(Control), typeof(object), typeof(SettingRow), new PropertyMetadata(null, (d, _) => ((SettingRow)d).PlaceControl()));

    private readonly TextBlock _title = new() { FontSize = 12.5, VerticalAlignment = VerticalAlignment.Center, TextWrapping = TextWrapping.Wrap };
    private readonly TextBlock _description = new() { FontSize = 11.5, Opacity = 0.85, TextWrapping = TextWrapping.Wrap };
    private readonly ContentPresenter _right = new() { VerticalAlignment = VerticalAlignment.Center };
    private readonly Grid _grid = new() { ColumnSpacing = 12 };

    public SettingRow()
    {
        var left = new StackPanel { VerticalAlignment = VerticalAlignment.Center, Spacing = 2 };
        left.Children.Add(_title);
        left.Children.Add(_description);
        _grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        _grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        _grid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        _grid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        _grid.Children.Add(left);
        _grid.Children.Add(_right);
        PlaceControl();
        Content = _grid;
        ApplyBrushes();
        ActualThemeChanged += (_, _) => ApplyBrushes();
        Refresh();
    }

    public string Title
    {
        get => (string)GetValue(TitleProperty);
        set => SetValue(TitleProperty, value);
    }

    public string Description
    {
        get => (string)GetValue(DescriptionProperty);
        set => SetValue(DescriptionProperty, value);
    }

    public object? Control
    {
        get => GetValue(ControlProperty);
        set => SetValue(ControlProperty, value);
    }

    private void PlaceControl()
    {
        bool below = Control is ComboBox or NumberBox or TextBox;
        if (below)
        {
            var field = (FrameworkElement)Control!;
            field.Width = double.NaN;
            field.HorizontalAlignment = HorizontalAlignment.Stretch;
        }
        _right.Content = Control;
        _right.HorizontalContentAlignment = HorizontalAlignment.Stretch;
        _grid.RowSpacing = below ? 5 : 0;
        _grid.MinHeight = below ? 0 : 32;
        Grid.SetRow(_right, below ? 1 : 0);
        Grid.SetColumn(_right, below ? 0 : 1);
        Grid.SetColumnSpan(_right, below ? 2 : 1);
        Refresh();
    }

    private void ApplyBrushes()
    {
        ElementTheme theme = ThemeBrushes.ThemeOf(this);
        _title.Foreground = ThemeBrushes.Get("TextFillColorSecondaryBrush", theme);
        _description.Foreground = ThemeBrushes.Get("TextFillColorTertiaryBrush", theme);
    }

    private void Refresh()
    {
        _title.Text = Title;
        _description.Text = Description;
        _description.Visibility = Description.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
        if (_right.Content is UIElement e) AutomationProperties.SetName(e, Title);
    }
}

/// <summary>
/// 一项滑块：上面是标题和当前值（带单位），下面是滑块。<see cref="Value"/> 可以 TwoWay 绑定到视图模型，
/// 视图模型按范围和步长收好后再回传。
/// </summary>
public sealed class SliderRow : UserControl
{
    public static readonly DependencyProperty TitleProperty = DependencyProperty.Register(
        nameof(Title), typeof(string), typeof(SliderRow), new PropertyMetadata("", (d, _) => ((SliderRow)d).Refresh()));

    public static readonly DependencyProperty ValueProperty = DependencyProperty.Register(
        nameof(Value), typeof(double), typeof(SliderRow), new PropertyMetadata(0.0, (d, _) => ((SliderRow)d).Refresh()));

    public static readonly DependencyProperty MinimumProperty = DependencyProperty.Register(
        nameof(Minimum), typeof(double), typeof(SliderRow), new PropertyMetadata(0.0, (d, _) => ((SliderRow)d).Refresh()));

    public static readonly DependencyProperty MaximumProperty = DependencyProperty.Register(
        nameof(Maximum), typeof(double), typeof(SliderRow), new PropertyMetadata(100.0, (d, _) => ((SliderRow)d).Refresh()));

    public static readonly DependencyProperty StepProperty = DependencyProperty.Register(
        nameof(Step), typeof(double), typeof(SliderRow), new PropertyMetadata(1.0, (d, _) => ((SliderRow)d).Refresh()));

    public static readonly DependencyProperty UnitProperty = DependencyProperty.Register(
        nameof(Unit), typeof(string), typeof(SliderRow), new PropertyMetadata("", (d, _) => ((SliderRow)d).Refresh()));

    private readonly TextBlock _title = new() { FontSize = 12.5, VerticalAlignment = VerticalAlignment.Center, TextWrapping = TextWrapping.Wrap };
    private readonly Slider _slider = new() { HorizontalAlignment = HorizontalAlignment.Stretch, Margin = new Thickness(0, -2, 0, -4) };
    private readonly TextBlock _value = new()
    {
        FontSize = 11.5,
        FontFamily = new Microsoft.UI.Xaml.Media.FontFamily("Consolas, Segoe UI Variable Text"),
        VerticalAlignment = VerticalAlignment.Center,
        TextAlignment = TextAlignment.Right,
    };
    private readonly Button _valueButton = new()
    {
        CornerRadius = new CornerRadius(4),
        Padding = new Thickness(6, 2, 6, 2),
        MinWidth = 0,
        MinHeight = 0,
        BorderThickness = new Thickness(0),
        VerticalAlignment = VerticalAlignment.Center,
    };
    private readonly TextBox _editor = new()
    {
        FontSize = 11.5,
        FontFamily = new Microsoft.UI.Xaml.Media.FontFamily("Consolas, Segoe UI Variable Text"),
        MinWidth = 62,
        MaxWidth = 84,
        MinHeight = 24,
        Padding = new Thickness(6, 2, 6, 2),
        TextAlignment = TextAlignment.Right,
        VerticalAlignment = VerticalAlignment.Center,
        Visibility = Visibility.Collapsed,
    };
    private readonly Button _reset;
    private bool _syncing, _editing;
    private string _editFrom = "";

    public SliderRow()
    {
        _reset = ResetGlyph.Create(() => ResetClick?.Invoke(this, EventArgs.Empty));
        _slider.ValueChanged += (_, e) =>
        {
            if (_syncing) return;
            Value = e.NewValue;
        };
        _valueButton.Content = _value;
        _valueButton.Click += (_, _) => BeginEdit();
        ToolTipService.SetToolTip(_valueButton, "点击输入数值");
        _editor.KeyDown += Editor_KeyDown;
        _editor.LostFocus += (_, _) => CommitEdit();
        var grid = new Grid { ColumnSpacing = 8 };
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        grid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        grid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        grid.Children.Add(_title);
        var right = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 4 };
        right.Children.Add(_reset);
        right.Children.Add(_valueButton);
        right.Children.Add(_editor);
        Grid.SetColumn(right, 1);
        grid.Children.Add(right);
        Grid.SetRow(_slider, 1);
        Grid.SetColumnSpan(_slider, 2);
        grid.Children.Add(_slider);
        Content = grid;
        ApplyBrushes();
        ActualThemeChanged += (_, _) => ApplyBrushes();
        Refresh();
    }

    private void BeginEdit()
    {
        if (_editing || !IsEnabled) return;
        _editing = true;
        _editor.Text = _editFrom = SliderValueFormat.FormatNumber(Value, Step);
        _valueButton.Visibility = Visibility.Collapsed;
        _editor.Visibility = Visibility.Visible;
        _editor.Focus(FocusState.Programmatic);
        _editor.SelectAll();
    }

    private void Editor_KeyDown(object sender, KeyRoutedEventArgs e)
    {
        if (e.Key == VirtualKey.Enter)
        {
            e.Handled = true;
            CommitEdit();
            _valueButton.Focus(FocusState.Programmatic);
        }
        else if (e.Key == VirtualKey.Escape)
        {
            e.Handled = true;
            CancelEdit();
            _valueButton.Focus(FocusState.Programmatic);
        }
    }

    private void CommitEdit()
    {
        if (!_editing) return;
        string text = _editor.Text;
        CancelEdit();
        // 只是点进来看了一眼，不能因为取整改掉原来的值
        if (text != _editFrom && SliderValueFormat.TryParse(text, Minimum, Maximum, out double parsed))
        {
            if (Math.Abs(parsed - Value) > 1e-9) Value = parsed;
            else Refresh();
        }
    }

    private void CancelEdit()
    {
        _editing = false;
        _editor.Visibility = Visibility.Collapsed;
        _valueButton.Visibility = Visibility.Visible;
    }

    private void ApplyBrushes()
    {
        ElementTheme theme = ThemeBrushes.ThemeOf(this);
        _title.Foreground = ThemeBrushes.Get("TextFillColorSecondaryBrush", theme);
        _value.Foreground = ThemeBrushes.Get("TextFillColorPrimaryBrush", theme);
        _valueButton.Background = ThemeBrushes.Get("StudioBadgeBrush", theme);
    }

    public string Title
    {
        get => (string)GetValue(TitleProperty);
        set => SetValue(TitleProperty, value);
    }

    public double Value
    {
        get => (double)GetValue(ValueProperty);
        set => SetValue(ValueProperty, value);
    }

    public double Minimum
    {
        get => (double)GetValue(MinimumProperty);
        set => SetValue(MinimumProperty, value);
    }

    public double Maximum
    {
        get => (double)GetValue(MaximumProperty);
        set => SetValue(MaximumProperty, value);
    }

    public double Step
    {
        get => (double)GetValue(StepProperty);
        set => SetValue(StepProperty, value);
    }

    /// <summary>没有单独设，用的是别处的值。</summary>
    public bool Following
    {
        get => _following;
        set
        {
            if (_following == value) return;
            _following = value;
            Refresh();
        }
    }
    private bool _following;

    public bool CanReset
    {
        set => _reset.Visibility = value ? Visibility.Visible : Visibility.Collapsed;
    }

    public bool ResetFollows
    {
        set => ResetGlyph.SetFollows(_reset, value);
    }

    public event EventHandler? ResetClick;

    /// <summary>单位，例如 px、%、×。</summary>
    public string Unit
    {
        get => (string)GetValue(UnitProperty);
        set => SetValue(UnitProperty, value);
    }

    private void Refresh()
    {
        _syncing = true;
        _slider.Minimum = Minimum;
        _slider.Maximum = Maximum;
        _slider.StepFrequency = Step;
        _slider.SmallChange = Step;
        _slider.Value = Math.Clamp(Value, Minimum, Math.Max(Minimum, Maximum));
        _syncing = false;
        _title.Text = Title;
        string formatted = SliderValueFormat.Format(Value, Step, Unit, Following);
        _value.Text = formatted;
        AutomationProperties.SetName(_slider, Title);
        AutomationProperties.SetName(_valueButton, $"{Title}，{formatted}，点击输入数值");
        AutomationProperties.SetName(_editor, $"{Title}数值");
    }
}

/// <summary>属性名后面的小重置按钮，只在单独设过时出现。</summary>
internal static class ResetGlyph
{
    /// <summary>重置后会跟着别处变的，提示写清楚。</summary>
    public static void SetFollows(Button b, bool follows)
    {
        string name = follows ? "恢复跟随" : "重置";
        ToolTipService.SetToolTip(b, name);
        AutomationProperties.SetName(b, name);
    }

    public static Button Create(Action click)
    {
        var b = new Button
        {
            Content = new FontIcon { Glyph = "\uE7A7", FontSize = 10 }, Padding = new Thickness(5, 3, 5, 3), MinWidth = 0, MinHeight = 0,
            BorderThickness = new Thickness(0), Background = new Microsoft.UI.Xaml.Media.SolidColorBrush(Microsoft.UI.Colors.Transparent),
            VerticalAlignment = VerticalAlignment.Center, Visibility = Visibility.Collapsed,
        };
        b.Click += (_, _) => click();
        SetFollows(b, false);
        return b;
    }
}
