using Microsoft.UI;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Models;
using Windows.UI;
using Windows.UI.Text;

namespace SuzuSettings.Views;

/// <summary>供 x:Bind 函数绑定使用的静态转换，把视图模型里的纯数据转成 WinUI 类型。</summary>
public static class UiConverters
{
    public static Visibility ToVisibility(bool visible) => visible ? Visibility.Visible : Visibility.Collapsed;

    public static Visibility ToCollapsedWhen(bool hidden) => hidden ? Visibility.Collapsed : Visibility.Visible;

    public static bool Not(bool value) => !value;

    public static InfoBarSeverity ToInfoBarSeverity(FeedbackSeverity severity) => severity switch
    {
        FeedbackSeverity.Success => InfoBarSeverity.Success,
        FeedbackSeverity.Warning => InfoBarSeverity.Warning,
        FeedbackSeverity.Error => InfoBarSeverity.Error,
        _ => InfoBarSeverity.Informational,
    };

    public static Orientation PreviewOrientation(bool vertical) =>
        vertical ? Orientation.Vertical : Orientation.Horizontal;

    private static bool IsDarkPreview(string? theme) => theme switch
    {
        "dark" => true,
        "light" => false,
        _ => Application.Current.RequestedTheme == ApplicationTheme.Dark,
    };

    private static SolidColorBrush Solid(byte r, byte g, byte b) =>
        new(Color.FromArgb(255, r, g, b));

    public static Brush PreviewCardBackground(string? theme) =>
        IsDarkPreview(theme) ? Solid(30, 31, 36) : Solid(252, 252, 253);

    public static Brush PreviewCardBorder(string? theme) =>
        IsDarkPreview(theme) ? Solid(66, 70, 82) : Solid(210, 214, 220);

    public static Brush PreviewPreeditBrush(string? theme) =>
        IsDarkPreview(theme) ? Solid(165, 180, 252) : Solid(55, 65, 81);

    public static Brush PreviewBadgeBrush(string? theme) =>
        IsDarkPreview(theme) ? Solid(192, 132, 252) : Solid(109, 40, 217);

    public static Brush PreviewItemBackground(bool isFirst, string? theme)
    {
        if (!isFirst) return new SolidColorBrush(Colors.Transparent);
        return IsDarkPreview(theme) ? Solid(59, 76, 118) : Solid(224, 238, 255);
    }

    public static Brush PreviewItemForeground(bool isFirst, string? theme)
    {
        bool dark = IsDarkPreview(theme);
        if (isFirst) return dark ? Solid(248, 250, 252) : Solid(15, 76, 156);
        return dark ? Solid(226, 232, 240) : Solid(31, 41, 55);
    }

    public static Brush PreviewCommentForeground(bool isFirst, string? theme)
    {
        bool dark = IsDarkPreview(theme);
        if (isFirst) return dark ? Solid(248, 250, 252) : Solid(15, 76, 156);
        return dark ? Solid(148, 163, 184) : Solid(107, 114, 128);
    }

    public static Brush CandidateWordBrush(bool isFirst) =>
        Resource(isFirst ? "AccentTextFillColorPrimaryBrush" : "TextFillColorPrimaryBrush");

    public static FontWeight CandidateWordWeight(bool isFirst) =>
        isFirst ? Microsoft.UI.Text.FontWeights.Normal : Microsoft.UI.Text.FontWeights.Normal;

    public static Brush BadgeForeground(bool active) =>
        Resource(active ? "AccentTextFillColorPrimaryBrush" : "TextFillColorSecondaryBrush");

    private static Brush Resource(string key) => (Brush)Application.Current.Resources[key];
}
