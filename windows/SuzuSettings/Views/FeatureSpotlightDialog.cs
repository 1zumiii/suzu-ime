using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Services;

namespace SuzuSettings.Views;

/// <summary>升级后给老用户看一次的新功能介绍。介绍下一个功能时改 <see cref="Current"/>，再把 SetupGuideState.Revision 加一。</summary>
public sealed record FeatureSpotlight(string Title, string Message, (string Glyph, string Text)[] Points, Func<UIElement> Art, string Confirm, string Page)
{
    public static FeatureSpotlight Current { get; } = new(
        "光线追踪，落于方寸",
        "渲染引擎 Phanes 全面升级，方寸绘境同步迎来全新编辑器。",
        new[]
        {
            ("\uE7B8", "光线追踪折射与色散，呈现宝石、玻璃与水滴的质感"),
            ("\uE706", "新增粒子与高动态范围，光影更具层次"),
            ("\uE8A9", "整窗编辑，大纲、画布与属性各归其位"),
        },
        () => new PhanesShowcase(Services.Offline.OfflineActions.DefaultUserDir), "打开方寸绘境", "appearance");
}

public sealed class FeatureSpotlightDialog : ContentDialog
{
    private const double BodyWidth = 460;

    public FeatureSpotlightDialog(XamlRoot root, FeatureSpotlight spotlight)
    {
        XamlRoot = root;
        ElementTheme theme = ThemeBrushes.Current;
        RequestedTheme = theme;
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(this, "新功能：" + spotlight.Title);
        PrimaryButtonText = spotlight.Confirm;
        CloseButtonText = "稍后";
        DefaultButton = ContentDialogButton.Primary;

        Brush accent = ThemeBrushes.Get("PleromaAccentBrush", theme), heroAccent = ThemeBrushes.Get("PleromaAccentBrush", ElementTheme.Dark), secondary = ThemeBrushes.Get("TextFillColorSecondaryBrush", theme);
        var hero = new Grid
        {
            Height = 230, RequestedTheme = ElementTheme.Dark, CornerRadius = new CornerRadius(12), BorderThickness = new Thickness(1),
            Background = ThemeBrushes.Get("HenosisCardBrush", theme), BorderBrush = ThemeBrushes.Get("HenosisCardStrokeBrush", theme),
        };
        hero.Children.Add(spotlight.Art());
        var heading = new StackPanel { Spacing = 4, Margin = new Thickness(20), VerticalAlignment = VerticalAlignment.Bottom };
        heading.Children.Add(new TextBlock { Text = "新功能", FontSize = 13, FontWeight = FontWeights.SemiBold, Foreground = heroAccent });
        heading.Children.Add(new TextBlock { Text = spotlight.Title, FontSize = 23, FontWeight = FontWeights.SemiBold, Foreground = new SolidColorBrush(Microsoft.UI.Colors.White) });
        hero.Children.Add(heading);

        var body = new StackPanel { Width = BodyWidth, Spacing = 16 };
        body.Children.Add(hero);
        body.Children.Add(new TextBlock { Text = spotlight.Message, FontSize = 14, TextWrapping = TextWrapping.Wrap });
        var points = new StackPanel { Spacing = 10 };
        foreach ((string glyph, string text) in spotlight.Points)
        {
            var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 10 };
            row.Children.Add(new FontIcon { Glyph = glyph, FontSize = 15, Width = 20, Foreground = accent });
            row.Children.Add(new TextBlock { Text = text, FontSize = 13, Foreground = secondary, VerticalAlignment = VerticalAlignment.Center });
            points.Children.Add(row);
        }
        body.Children.Add(points);
        Content = body;
    }
}
