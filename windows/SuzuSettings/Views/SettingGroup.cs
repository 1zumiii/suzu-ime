using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Markup;
using SuzuSettings.Services;

namespace SuzuSettings.Views;

/// <summary>
/// 属性栏里可折叠的一组细节，默认收起。标题右边写现在的状态，不展开也看得出这一组有没有在起作用。
/// 换选别的元素再回来，展开与否保持不变。
/// </summary>
[ContentProperty(Name = nameof(Body))]
public sealed class SettingGroup : UserControl
{
    public static readonly DependencyProperty TitleProperty = DependencyProperty.Register(
        nameof(Title), typeof(string), typeof(SettingGroup), new PropertyMetadata("", (d, _) => ((SettingGroup)d).Refresh()));

    public static readonly DependencyProperty SummaryProperty = DependencyProperty.Register(
        nameof(Summary), typeof(string), typeof(SettingGroup), new PropertyMetadata("", (d, _) => ((SettingGroup)d).Refresh()));

    public static readonly DependencyProperty BodyProperty = DependencyProperty.Register(
        nameof(Body), typeof(object), typeof(SettingGroup), new PropertyMetadata(null, (d, e) => ((SettingGroup)d)._expander.Content = e.NewValue));

    private readonly TextBlock _title = new() { FontSize = 12.5, VerticalAlignment = VerticalAlignment.Center };
    private readonly TextBlock _summary = new()
    {
        FontSize = 11.5,
        VerticalAlignment = VerticalAlignment.Center,
        TextAlignment = TextAlignment.Right,
        TextTrimming = TextTrimming.CharacterEllipsis,
    };
    private readonly Expander _expander = new()
    {
        HorizontalAlignment = HorizontalAlignment.Stretch,
        HorizontalContentAlignment = HorizontalAlignment.Stretch,
        MinWidth = 0,
        MinHeight = 38,
        Padding = new Thickness(12, 10, 12, 12),
    };

    public SettingGroup()
    {
        var header = new Grid { ColumnSpacing = 10 };
        header.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        header.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        header.Children.Add(_title);
        Grid.SetColumn(_summary, 1);
        header.Children.Add(_summary);
        _expander.Header = header;
        Content = _expander;
        ApplyBrushes();
        ActualThemeChanged += (_, _) => ApplyBrushes();
        Refresh();
    }

    public string Title
    {
        get => (string)GetValue(TitleProperty);
        set => SetValue(TitleProperty, value);
    }

    public string Summary
    {
        get => (string)GetValue(SummaryProperty);
        set => SetValue(SummaryProperty, value);
    }

    public object? Body
    {
        get => GetValue(BodyProperty);
        set => SetValue(BodyProperty, value);
    }

    public bool IsExpanded
    {
        get => _expander.IsExpanded;
        set => _expander.IsExpanded = value;
    }

    private void ApplyBrushes()
    {
        ElementTheme theme = ThemeBrushes.ThemeOf(this);
        _title.Foreground = ThemeBrushes.Get("TextFillColorPrimaryBrush", theme);
        _summary.Foreground = ThemeBrushes.Get("TextFillColorTertiaryBrush", theme);
    }

    private void Refresh()
    {
        _title.Text = Title;
        _summary.Text = Summary;
        AutomationProperties.SetName(_expander, Summary.Length > 0 ? $"{Title}，{Summary}" : Title);
    }
}
