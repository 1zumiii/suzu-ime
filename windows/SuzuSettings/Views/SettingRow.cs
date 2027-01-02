using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Markup;
using SuzuSettings.Services;

namespace SuzuSettings.Views;

/// <summary>属性栏里一行的尺寸和小号控件的样式，各种行共用。</summary>
internal static class RowLook
{
    /// <summary>标题占的宽度，五个字以内的都对得齐；再长就把右边往后推。</summary>
    public const double LabelWidth = 64, Height = 24, Gap = 8, Spacing = 7;

    public static TextBlock Label()
    {
        var text = new TextBlock { FontSize = 11.5, MinWidth = LabelWidth, MaxWidth = 140, VerticalAlignment = VerticalAlignment.Center, TextTrimming = TextTrimming.CharacterEllipsis };
        Paint(text, "TextFillColorSecondaryBrush");
        return text;
    }

    public static TextBlock Text(string key = "TextFillColorSecondaryBrush", double size = 11.5)
    {
        var text = new TextBlock { FontSize = size, TextWrapping = TextWrapping.Wrap, VerticalAlignment = VerticalAlignment.Center };
        Paint(text, key);
        return text;
    }

    private static void Paint(TextBlock text, string key)
    {
        void Apply() => text.Foreground = ThemeBrushes.Get(key, ThemeBrushes.ThemeOf(text));
        Apply();
        text.ActualThemeChanged += (_, _) => Apply();
    }

    /// <summary>标题在左，控件占满右边，后面还可以排几个定宽的。</summary>
    public static Grid Line(TextBlock title, FrameworkElement control, params FrameworkElement[] after)
    {
        var line = new Grid { MinHeight = Height };
        line.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        line.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        line.Children.Add(title);
        title.Margin = new Thickness(0, 0, Gap, 0);
        Grid.SetColumn(control, 1);
        line.Children.Add(control);
        foreach (FrameworkElement e in after)
        {
            Grid.SetColumn(e, line.ColumnDefinitions.Count);
            line.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            line.Children.Add(e);
        }
        return line;
    }

    /// <summary>换成小号的样子。一排按钮逐个换。</summary>
    public static void Shrink(object? control)
    {
        switch (control)
        {
            case ToggleSwitch: Use("StudioToggleStyle"); break;
            case ComboBox: Use("StudioComboBoxStyle"); break;
            case TextBox: Use("StudioFieldTextStyle"); break;
            case Button b:
                Use("StudioBarButtonStyle");
                b.Height = Height;
                b.FontSize = 11.5;
                break;
            case Panel p:
                foreach (UIElement child in p.Children) Shrink(child);
                break;
        }

        void Use(string key) => ((FrameworkElement)control!).Style = (Style)Application.Current.Resources[key];
    }

    /// <summary>输入框外面的格子。</summary>
    public static Border Field(FrameworkElement inside)
    {
        var box = new Border { Child = inside, Height = Height, CornerRadius = new CornerRadius(5), BorderThickness = new Thickness(1) };
        bool focused = false;
        void Apply()
        {
            ElementTheme theme = ThemeBrushes.ThemeOf(box);
            box.Background = ThemeBrushes.Get("StudioFieldBrush", theme);
            box.BorderBrush = ThemeBrushes.Get(focused ? "StudioAccentBrush" : "StudioDividerBrush", theme);
        }
        Apply();
        box.ActualThemeChanged += (_, _) => Apply();
        inside.GotFocus += (_, _) => { focused = true; Apply(); };
        inside.LostFocus += (_, _) => { focused = false; Apply(); };
        return box;
    }
}

/// <summary>
/// 属性栏里的一项：标题和控件排成一行，可以带一行说明。下拉框、输入框接在标题后面，开关靠右；
/// 按钮有标题时靠右，没有时靠左。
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

    private readonly TextBlock _title = RowLook.Text();
    private readonly TextBlock _description = RowLook.Text("TextFillColorTertiaryBrush", 10.5);
    private readonly ContentPresenter _right = new() { VerticalAlignment = VerticalAlignment.Center };
    private readonly StackPanel _left = new() { VerticalAlignment = VerticalAlignment.Center, Spacing = 1 };
    private readonly Grid _grid = new() { MinHeight = RowLook.Height };
    private bool _inline;

    public SettingRow()
    {
        _left.Children.Add(_title);
        _left.Children.Add(_description);
        _grid.ColumnDefinitions.Add(new ColumnDefinition());
        _grid.ColumnDefinitions.Add(new ColumnDefinition());
        Grid.SetColumn(_right, 1);
        _grid.Children.Add(_left);
        _grid.Children.Add(_right);
        PlaceControl();
        Content = _grid;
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
        RowLook.Shrink(Control);
        _inline = Control is not (null or ToggleSwitch or Button or StackPanel);
        _right.Content = Control is TextBox box ? RowLook.Field(Pad(box)) : Control;
        _right.HorizontalContentAlignment = HorizontalAlignment.Stretch;
        Refresh();

        static TextBox Pad(TextBox box)
        {
            box.Padding = new Thickness(7, 0, 7, 0);
            return box;
        }
    }

    private void Refresh()
    {
        bool inline = _inline || Title.Length == 0;
        _grid.ColumnDefinitions[0].Width = inline ? GridLength.Auto : new GridLength(1, GridUnitType.Star);
        _grid.ColumnDefinitions[1].Width = inline ? new GridLength(1, GridUnitType.Star) : GridLength.Auto;
        _title.MinWidth = _inline ? RowLook.LabelWidth : 0;
        _left.Visibility = Title.Length > 0 || Description.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
        _left.Margin = new Thickness(0, 0, RowLook.Gap, 0);
        _title.Text = Title;
        _description.Text = Description;
        _description.Visibility = Description.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
        if (Control is ToggleSwitch or ComboBox or TextBox or Segments) AutomationProperties.SetName((UIElement)Control, Title);
    }
}

/// <summary>
/// 标题、滑块和数字框排成一行。<see cref="Value"/> 可以 TwoWay 绑定到视图模型，视图模型按范围和步长收好后再回传。
/// 能往两边拉的从 0 开始填色，看得出往哪边偏。
/// </summary>
public sealed class SliderRow : UserControl
{
    public static readonly DependencyProperty TitleProperty = Register(nameof(Title), typeof(string), "");
    public static readonly DependencyProperty ValueProperty = Register(nameof(Value), typeof(double), 0.0);
    public static readonly DependencyProperty MinimumProperty = Register(nameof(Minimum), typeof(double), 0.0);
    public static readonly DependencyProperty MaximumProperty = Register(nameof(Maximum), typeof(double), 100.0);
    public static readonly DependencyProperty StepProperty = Register(nameof(Step), typeof(double), 1.0);
    public static readonly DependencyProperty UnitProperty = Register(nameof(Unit), typeof(string), "");

    private static DependencyProperty Register(string name, Type type, object standard) =>
        DependencyProperty.Register(name, type, typeof(SliderRow), new PropertyMetadata(standard, (d, _) => ((SliderRow)d).Refresh()));

    private const double ThumbWidth = 15;

    private readonly TextBlock _title = RowLook.Label();
    private readonly Slider _slider = new() { Style = (Style)Application.Current.Resources["StudioSliderStyle"], HorizontalAlignment = HorizontalAlignment.Stretch };
    private readonly Border _center = new() { Height = 4, HorizontalAlignment = HorizontalAlignment.Left, VerticalAlignment = VerticalAlignment.Center, IsHitTestVisible = false };
    private readonly Grid _track = new();
    private readonly NumberCell _number = new() { Width = 58, Margin = new Thickness(RowLook.Gap, 0, 0, 0) };
    private readonly Button _reset;
    private bool _syncing;

    public SliderRow()
    {
        _reset = ResetGlyph.Create(() => ResetClick?.Invoke(this, EventArgs.Empty));
        _slider.ValueChanged += (_, e) =>
        {
            if (!_syncing) Value = e.NewValue;
        };
        _number.Changed += v => Value = v;
        _track.Children.Add(_center);
        _track.Children.Add(_slider);
        _track.SizeChanged += (_, _) => FillFromZero();
        Content = RowLook.Line(_title, _track, _reset, _number);
        ApplyBrushes();
        ActualThemeChanged += (_, _) => ApplyBrushes();
        Refresh();
    }

    private void ApplyBrushes() => _center.Background = ThemeBrushes.Get("StudioTrackFillBrush", ThemeBrushes.ThemeOf(this));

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

    /// <summary>单位，例如 px、%、×。</summary>
    public string Unit
    {
        get => (string)GetValue(UnitProperty);
        set => SetValue(UnitProperty, value);
    }

    /// <summary>没有单独设，用的是别处的值。</summary>
    public bool Following { set => _number.Following = value; }

    public bool CanReset { set => _reset.Visibility = value ? Visibility.Visible : Visibility.Collapsed; }

    public bool ResetFollows { set => ResetGlyph.SetFollows(_reset, value); }

    public event EventHandler? ResetClick;

    private bool TwoWay => Minimum < 0 && Maximum > 0;

    private void Refresh()
    {
        _syncing = true;
        _slider.Minimum = Minimum;
        _slider.Maximum = Maximum;
        _slider.StepFrequency = Step;
        _slider.SmallChange = Step;
        _slider.Value = Math.Clamp(Value, Minimum, Math.Max(Minimum, Maximum));
        _syncing = false;
        if (TwoWay) _slider.Foreground = new Microsoft.UI.Xaml.Media.SolidColorBrush(Microsoft.UI.Colors.Transparent);
        else _slider.ClearValue(ForegroundProperty);
        FillFromZero();
        _title.Text = Title;
        _number.Minimum = Minimum;
        _number.Maximum = Maximum;
        _number.Step = Step;
        _number.Unit = Unit;
        _number.Label = Title + "数值";
        _number.Show(Value);
        AutomationProperties.SetName(_slider, Title);
    }

    private void FillFromZero()
    {
        _center.Visibility = TwoWay ? Visibility.Visible : Visibility.Collapsed;
        double room = _track.ActualWidth - ThumbWidth;
        if (!TwoWay || room <= 0) return;
        double At(double v) => ThumbWidth / 2 + (Math.Clamp(v, Minimum, Maximum) - Minimum) / (Maximum - Minimum) * room;
        double zero = At(0), now = At(Value);
        _center.Margin = new Thickness(Math.Min(zero, now), 0, 0, 0);
        _center.Width = Math.Abs(now - zero);
    }
}

/// <summary>小重置按钮，只在单独设过时出现。</summary>
internal static class ResetGlyph
{
    /// <summary>重置后会跟着别处变的，提示写清楚。</summary>
    public static void SetFollows(Button b, bool follows) => StudioCard.Tell(b, follows ? "恢复跟随" : "重置");

    public static Button Create(Action click)
    {
        Button b = StudioCard.Plain(new FontIcon { Glyph = "\uE7A7", FontSize = 9 });
        b.Width = 18;
        b.Height = 20;
        b.Padding = new Thickness(0);
        b.Margin = new Thickness(4, 0, -4, 0);
        b.Visibility = Visibility.Collapsed;
        b.Click += (_, _) => click();
        SetFollows(b, false);
        return b;
    }
}
