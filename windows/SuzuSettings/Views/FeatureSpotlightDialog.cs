using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Views;

/// <summary>升级后给老用户看一次的新功能介绍。介绍下一个功能时改 <see cref="Current"/>，再把 SetupGuideState.Revision 加一。</summary>
public sealed record FeatureSpotlight(string Title, string Message, (string Glyph, string Text)[] Points, int ArtMode, string Confirm, string Page)
{
    public static FeatureSpotlight Current { get; } = new(
        "Henosis · 汇流",
        "在双模型协同的基础上，借助 Ennoia 进一步优化候选排序。",
        new[]
        {
            ("\uE8BD", "联系前文，同音词选得更准"),
            ("\uE72E", "模型在本机运行，前文只留在内存里"),
            ("\uE896", "用到时再下载模型，随时可以换回其他模式"),
        },
        ModelsViewModel.HenosisMode, "前往模型与推理", "models");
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

        Brush accent = ThemeBrushes.Get("PleromaAccentBrush", theme), secondary = ThemeBrushes.Get("TextFillColorSecondaryBrush", theme);
        var hero = new Grid
        {
            Height = 180, CornerRadius = new CornerRadius(12), BorderThickness = new Thickness(1),
            Background = ThemeBrushes.Get("HenosisCardBrush", theme), BorderBrush = ThemeBrushes.Get("HenosisCardStrokeBrush", theme),
        };
        hero.Children.Add(new CelestialArt { Mode = spotlight.ArtMode });
        var heading = new StackPanel { Spacing = 4, Margin = new Thickness(20), VerticalAlignment = VerticalAlignment.Bottom };
        heading.Children.Add(new TextBlock { Text = "新功能", FontSize = 13, FontWeight = FontWeights.SemiBold, Foreground = accent });
        heading.Children.Add(new TextBlock { Text = spotlight.Title, FontSize = 23, FontWeight = FontWeights.SemiBold });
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
