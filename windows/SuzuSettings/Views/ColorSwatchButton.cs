using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;

namespace SuzuSettings.Views;

/// <summary>外观页的一行颜色：左边名称，右边色块和 #RRGGBB，点开是取色器。改色时发出 <see cref="ColorPicked"/>。</summary>
public sealed class ColorSwatchButton : UserControl
{
    public static readonly DependencyProperty TitleProperty = DependencyProperty.Register(
        nameof(Title), typeof(string), typeof(ColorSwatchButton), new PropertyMetadata("", (d, _) => ((ColorSwatchButton)d).Refresh()));

    public static readonly DependencyProperty KeyProperty = DependencyProperty.Register(
        nameof(Key), typeof(string), typeof(ColorSwatchButton), new PropertyMetadata(""));

    public static readonly DependencyProperty HexProperty = DependencyProperty.Register(
        nameof(Hex), typeof(string), typeof(ColorSwatchButton), new PropertyMetadata("#000000", (d, _) => ((ColorSwatchButton)d).Refresh()));

    private readonly TextBlock _title = new() { VerticalAlignment = VerticalAlignment.Center };
    private readonly Border _swatch = new()
    {
        Width = 28,
        Height = 18,
        CornerRadius = new CornerRadius(4),
        BorderThickness = new Thickness(1),
    };
    private readonly TextBlock _hexText = new()
    {
        FontFamily = new Microsoft.UI.Xaml.Media.FontFamily("Consolas"),
        VerticalAlignment = VerticalAlignment.Center,
        Width = 64,
    };
    private readonly ColorPicker _picker = new()
    {
        IsAlphaEnabled = false,
        IsMoreButtonVisible = false,
        IsColorSliderVisible = true,
        IsHexInputVisible = true,
    };
    private bool _syncing;

    public ColorSwatchButton()
    {
        _swatch.BorderBrush = (Microsoft.UI.Xaml.Media.Brush)Application.Current.Resources["CardStrokeColorDefaultBrush"];
        var content = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
        content.Children.Add(_swatch);
        content.Children.Add(_hexText);
        var flyout = new Flyout { Content = _picker, Placement = FlyoutPlacementMode.Bottom };
        flyout.Opening += (_, _) =>
        {
            _syncing = true;
            _picker.Color = UiConverters.HexColor(Hex);
            _syncing = false;
        };
        _picker.ColorChanged += (_, e) =>
        {
            if (_syncing) return;
            ColorPicked?.Invoke(this, UiConverters.ColorToHex(e.NewColor));
        };
        var button = new Button { Content = content, Flyout = flyout, Padding = new Thickness(8, 4, 8, 4) };

        var grid = new Grid { ColumnSpacing = 12 };
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        grid.Children.Add(_title);
        Grid.SetColumn(button, 1);
        grid.Children.Add(button);
        Content = grid;
        Refresh();
    }

    public string Title
    {
        get => (string)GetValue(TitleProperty);
        set => SetValue(TitleProperty, value);
    }

    /// <summary>颜色键（panel_bg、highlight_bg、text、highlight_text、label、comment）。</summary>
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

    public event EventHandler<string>? ColorPicked;

    private void Refresh()
    {
        _title.Text = Title;
        _swatch.Background = UiConverters.HexBrush(Hex);
        _hexText.Text = Hex;
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(this, Title);
    }
}
