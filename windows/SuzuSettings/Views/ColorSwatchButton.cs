using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;

namespace SuzuSettings.Views;

/// <summary>
/// 外观页的一项颜色：左边名称，右边一格写着 #RRGGBB（带透明度时 #RRGGBBAA）和色块，点开是取色器。
/// 改色时发出 <see cref="ColorPicked"/>。
/// </summary>
public sealed class ColorSwatchButton : UserControl
{
    public static readonly DependencyProperty TitleProperty = DependencyProperty.Register(
        nameof(Title), typeof(string), typeof(ColorSwatchButton), new PropertyMetadata("", (d, _) => ((ColorSwatchButton)d).Refresh()));

    public static readonly DependencyProperty KeyProperty = DependencyProperty.Register(
        nameof(Key), typeof(string), typeof(ColorSwatchButton), new PropertyMetadata(""));

    public static readonly DependencyProperty HexProperty = DependencyProperty.Register(
        nameof(Hex), typeof(string), typeof(ColorSwatchButton), new PropertyMetadata("#000000", (d, _) => ((ColorSwatchButton)d).Refresh()));

    private readonly TextBlock _title = RowLook.Label();
    private readonly Button _button;
    private readonly Border _swatch = new()
    {
        Width = 14,
        Height = 14,
        CornerRadius = new CornerRadius(4),
        BorderThickness = new Thickness(1),
    };
    private readonly TextBlock _hexText = new()
    {
        FontSize = 11,
        FontFamily = new Microsoft.UI.Xaml.Media.FontFamily("Consolas"),
        VerticalAlignment = VerticalAlignment.Center,
    };
    private readonly ColorPicker _picker = new()
    {
        // 与 Mac 的 #RRGGBBAA 相同；透明度另有滑块或用不上的，见 Opaque
        IsAlphaEnabled = true,
        IsAlphaTextInputVisible = true,
        IsMoreButtonVisible = false,
        IsColorSliderVisible = true,
        IsHexInputVisible = true,
    };
    private readonly TextBlock _heading = new() { FontSize = 13, VerticalAlignment = VerticalAlignment.Center };
    private readonly Button _reset;
    private bool _syncing;

    public ColorSwatchButton()
    {
        _reset = ResetGlyph.Create(() => ResetClick?.Invoke(this, EventArgs.Empty));
        _swatch.BorderBrush = SuzuSettings.Services.ThemeBrushes.Get("CardStrokeColorDefaultBrush");
        var content = new Grid();
        _swatch.HorizontalAlignment = HorizontalAlignment.Right;
        content.Children.Add(_swatch);
        content.Children.Add(_hexText);
        var grip = new FontIcon { Glyph = "\uE76F", FontSize = 14, HorizontalAlignment = HorizontalAlignment.Right };
        var head = new Grid { MinHeight = 28, Background = new Microsoft.UI.Xaml.Media.SolidColorBrush(Microsoft.UI.Colors.Transparent) };
        head.Children.Add(_heading);
        head.Children.Add(grip);
        ToolTipService.SetToolTip(head, "拖动可移开");
        var box = new StackPanel { Spacing = 6 };
        box.Children.Add(head);
        box.Children.Add(_picker);
        var flyout = new Flyout { Content = box, Placement = FlyoutPlacementMode.Bottom };
        _ = new FlyoutDrag(flyout, head);
        flyout.Opening += (_, _) =>
        {
            _syncing = true;
            _picker.Color = UiConverters.HexColor(Hex);
            _syncing = false;
        };
        _picker.ColorChanged += (_, e) =>
        {
            if (_syncing) return;
            string hex = UiConverters.ColorToHex(e.NewColor);
            ColorPicked?.Invoke(this, Opaque ? hex[..7] : hex);
        };
        var button = new Button
        {
            Content = content, Flyout = flyout, Style = (Style)Application.Current.Resources["StudioPlainButtonStyle"], Height = 22, Padding = new Thickness(7, 0, 4, 0),
            CornerRadius = new CornerRadius(4), HorizontalAlignment = HorizontalAlignment.Stretch, HorizontalContentAlignment = HorizontalAlignment.Stretch,
        };
        _button = button;
        Content = RowLook.Line(_title, RowLook.Field(button), _reset);
        ApplyBrushes();
        ActualThemeChanged += (_, _) => ApplyBrushes();
        Refresh();
    }

    private void ApplyBrushes()
    {
        ElementTheme theme = SuzuSettings.Services.ThemeBrushes.ThemeOf(this);
        _hexText.Foreground = SuzuSettings.Services.ThemeBrushes.Get(Following ? "TextFillColorTertiaryBrush" : "TextFillColorSecondaryBrush", theme);
        _swatch.BorderBrush = SuzuSettings.Services.ThemeBrushes.Get("StudioHudStrokeBrush", theme);
    }

    public string Title
    {
        get => (string)GetValue(TitleProperty);
        set => SetValue(TitleProperty, value);
    }

    /// <summary>颜色键：六种候选栏颜色用短键（panel_bg 等），描边、阴影、蒙版用外观文件的键名。</summary>
    public string Key
    {
        get => (string)GetValue(KeyProperty);
        set => SetValue(KeyProperty, value);
    }

    public string Hex
    {
        get => (string)GetValue(HexProperty);
        set => SetValue(HexProperty, value);
    }

    /// <summary>只选颜色，不带透明度。</summary>
    public bool Opaque
    {
        get => !_picker.IsAlphaEnabled;
        set => _picker.IsAlphaEnabled = _picker.IsAlphaTextInputVisible = !value;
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

    public event EventHandler<string>? ColorPicked;

    private void Refresh()
    {
        _title.Text = _heading.Text = Title;
        _swatch.Background = UiConverters.HexBrush(Hex);
        _hexText.Text = Hex.ToUpperInvariant();
        ToolTipService.SetToolTip(_button, Following ? "跟随" : null);
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(_button, $"{Title}，{Hex}{(Following ? "，跟随" : "")}");
        ApplyBrushes();
    }
}
