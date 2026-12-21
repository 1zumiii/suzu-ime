using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Markup;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;
using SuzuSettings.Services;

namespace SuzuSettings.Views;

/// <summary>
/// 可以折叠的设置分组（照 Mac 的 FoldSection）：收起时仍是一张卡片，只留标题行；展开后设置项接在标题行下面。
/// 标题行整行可点，收起时右侧显示摘要，最右是箭头。展开状态按 <see cref="FoldId"/> 记在 <see cref="FoldState"/>，
/// 没记过时用 <see cref="DefaultExpanded"/>。<see cref="Locked"/> 只锁住组内设置项，标题行仍可点。
/// 卡片下面可带一段说明（<see cref="Footer"/>），收起时也显示，与 Mac 表单分组的脚注相同。
/// </summary>
[ContentProperty(Name = nameof(Body))]
public sealed class FoldCard : UserControl
{
    public static readonly DependencyProperty TitleProperty = DependencyProperty.Register(
        nameof(Title), typeof(string), typeof(FoldCard), new PropertyMetadata("", (d, _) => ((FoldCard)d).Refresh()));

    public static readonly DependencyProperty SummaryProperty = DependencyProperty.Register(
        nameof(Summary), typeof(string), typeof(FoldCard), new PropertyMetadata("", (d, _) => ((FoldCard)d).Refresh()));

    public static readonly DependencyProperty FooterProperty = DependencyProperty.Register(
        nameof(Footer), typeof(string), typeof(FoldCard), new PropertyMetadata("", (d, _) => ((FoldCard)d).Refresh()));

    public static readonly DependencyProperty FoldIdProperty = DependencyProperty.Register(
        nameof(FoldId), typeof(string), typeof(FoldCard), new PropertyMetadata("", (d, _) => ((FoldCard)d).LoadState()));

    public static readonly DependencyProperty DefaultExpandedProperty = DependencyProperty.Register(
        nameof(DefaultExpanded), typeof(bool), typeof(FoldCard), new PropertyMetadata(false, (d, _) => ((FoldCard)d).LoadState()));

    public static readonly DependencyProperty LockedProperty = DependencyProperty.Register(
        nameof(Locked), typeof(bool), typeof(FoldCard), new PropertyMetadata(false, (d, _) => ((FoldCard)d).Refresh()));

    public static readonly DependencyProperty BodyProperty = DependencyProperty.Register(
        nameof(Body), typeof(object), typeof(FoldCard), new PropertyMetadata(null, (d, e) => ((FoldCard)d)._body.Content = e.NewValue));

    private readonly TextBlock _title = new()
    {
        FontSize = 14,
        FontWeight = Microsoft.UI.Text.FontWeights.SemiBold,
        VerticalAlignment = VerticalAlignment.Center,
        TextTrimming = TextTrimming.CharacterEllipsis,
    };
    private readonly TextBlock _summary = new()
    {
        VerticalAlignment = VerticalAlignment.Center,
        TextTrimming = TextTrimming.CharacterEllipsis,
        MaxLines = 1,
    };
    private readonly FontIcon _chevron = new()
    {
        Glyph = "\uE76C",   // ChevronRight，展开时转 90°
        FontSize = 12,
        RenderTransformOrigin = new Windows.Foundation.Point(0.5, 0.5),
    };
    private readonly RotateTransform _rotate = new();
    private readonly Button _header = new()
    {
        HorizontalAlignment = HorizontalAlignment.Stretch,
        HorizontalContentAlignment = HorizontalAlignment.Stretch,
        Padding = new Thickness(20, 15, 18, 15),
        BorderThickness = new Thickness(0),
        Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent),
        CornerRadius = new CornerRadius(8),
    };
    // ContentControl 的 IsEnabled 会传给里面所有控件，锁住时整组变灰、不能操作
    private readonly ContentControl _body = new()
    {
        Margin = new Thickness(20, 16, 20, 20),
        IsTabStop = false,
        HorizontalContentAlignment = HorizontalAlignment.Stretch,
    };
    private readonly Rectangle _divider = new()
    {
        Height = 1,
        Margin = new Thickness(20, 0, 20, 0),
        HorizontalAlignment = HorizontalAlignment.Stretch,
    };
    private readonly TextBlock _footer = new()
    {
        FontSize = 12,
        TextWrapping = TextWrapping.Wrap,
        Margin = new Thickness(6, 8, 6, 4),
    };
    private readonly Border _card = new()
    {
        BorderThickness = new Thickness(1),
        CornerRadius = new CornerRadius(8),
    };
    private bool _expanded;

    public FoldCard()
    {
        _chevron.RenderTransform = _rotate;

        var row = new Grid { ColumnSpacing = 10 };
        row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        row.Children.Add(_title);
        _summary.HorizontalAlignment = HorizontalAlignment.Right;
        Grid.SetColumn(_summary, 1);
        row.Children.Add(_summary);
        Grid.SetColumn(_chevron, 2);
        row.Children.Add(_chevron);
        _header.Content = row;
        _header.Click += (_, _) => Toggle();

        var inner = new StackPanel();
        inner.Children.Add(_header);
        inner.Children.Add(_divider);
        inner.Children.Add(_body);

        _card.Child = inner;

        var root = new StackPanel();
        root.Children.Add(_card);
        root.Children.Add(_footer);
        Content = root;
        ApplyBrushes();
        ActualThemeChanged += (_, _) => ApplyBrushes();
        Apply();
        Refresh();
    }

    /// <summary>代码里建的控件不会自己跟着深浅色换 ThemeResource，切换外观时重新取一次。</summary>
    private void ApplyBrushes()
    {
        ElementTheme theme = ThemeBrushes.ThemeOf(this);
        Brush secondary = ThemeBrushes.Get("TextFillColorSecondaryBrush", theme);
        _summary.Foreground = secondary;
        _chevron.Foreground = secondary;
        _footer.Foreground = secondary;
        _divider.Fill = ThemeBrushes.Get("DividerStrokeColorDefaultBrush", theme);
        _card.Background = ThemeBrushes.Get("CardBackgroundFillColorDefaultBrush", theme);
        _card.BorderBrush = ThemeBrushes.Get("CardStrokeColorDefaultBrush", theme);
    }

    public string Title
    {
        get => (string)GetValue(TitleProperty);
        set => SetValue(TitleProperty, value);
    }

    /// <summary>收起时标题行右侧的摘要，例如“已设置”“自定义，选中候选有阴影”。</summary>
    public string Summary
    {
        get => (string)GetValue(SummaryProperty);
        set => SetValue(SummaryProperty, value);
    }

    public string Footer
    {
        get => (string)GetValue(FooterProperty);
        set => SetValue(FooterProperty, value);
    }

    /// <summary>记展开状态用的键，例如 appearance.font（与 Mac 的 settings.fold.&lt;id&gt; 同名）。</summary>
    public string FoldId
    {
        get => (string)GetValue(FoldIdProperty);
        set => SetValue(FoldIdProperty, value);
    }

    public bool DefaultExpanded
    {
        get => (bool)GetValue(DefaultExpandedProperty);
        set => SetValue(DefaultExpandedProperty, value);
    }

    public bool Locked
    {
        get => (bool)GetValue(LockedProperty);
        set => SetValue(LockedProperty, value);
    }

    public object? Body
    {
        get => GetValue(BodyProperty);
        set => SetValue(BodyProperty, value);
    }

    public bool IsExpanded => _expanded;

    private void LoadState()
    {
        _expanded = FoldId.Length == 0 ? DefaultExpanded : FoldState.Shared.Get("settings.fold." + FoldId, DefaultExpanded);
        Apply();
    }

    private void Toggle()
    {
        _expanded = !_expanded;
        if (FoldId.Length > 0) FoldState.Shared.Set("settings.fold." + FoldId, _expanded);
        Apply();
    }

    private void Apply()
    {
        Visibility v = _expanded ? Visibility.Visible : Visibility.Collapsed;
        _body.Visibility = v;
        _divider.Visibility = v;
        _rotate.Angle = _expanded ? 90 : 0;
        // 展开后摘要就在下面的设置项里，不再重复
        _summary.Visibility = !_expanded && Summary.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
        AutomationProperties.SetName(_header, Title);
        AutomationProperties.SetHelpText(_header, _expanded ? "已展开" : "已收起");
    }

    private void Refresh()
    {
        _title.Text = Title;
        _summary.Text = Summary;
        _footer.Text = Footer;
        _footer.Visibility = Footer.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
        // 锁住时组内设置项变灰，标题行照常能点开查看
        _body.IsEnabled = !Locked;
        Apply();
    }
}
