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

    /// <summary>按比例分宽的列（比例条两段）。0 时给极小值，免得另一段独占时这段报错。</summary>
    public static GridLength Star(double value) => new(Math.Max(value, 0.0001), GridUnitType.Star);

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

    private static readonly SolidColorBrush TransparentBrush = new(Colors.Transparent);
    private static readonly SolidColorBrush DarkCardBg = new(Color.FromArgb(255, 30, 31, 36));
    private static readonly SolidColorBrush LightCardBg = new(Color.FromArgb(255, 252, 252, 253));
    private static readonly SolidColorBrush DarkCardBorder = new(Color.FromArgb(255, 66, 70, 82));
    private static readonly SolidColorBrush LightCardBorder = new(Color.FromArgb(255, 210, 214, 220));
    private static readonly SolidColorBrush DarkPreedit = new(Color.FromArgb(255, 165, 180, 252));
    private static readonly SolidColorBrush LightPreedit = new(Color.FromArgb(255, 55, 65, 81));
    private static readonly SolidColorBrush DarkBadge = new(Color.FromArgb(255, 192, 132, 252));
    private static readonly SolidColorBrush LightBadge = new(Color.FromArgb(255, 109, 40, 217));
    private static readonly SolidColorBrush DarkHlBg = new(Color.FromArgb(255, 59, 76, 118));
    private static readonly SolidColorBrush LightHlBg = new(Color.FromArgb(255, 224, 238, 255));
    private static readonly SolidColorBrush DarkHlFg = new(Color.FromArgb(255, 248, 250, 252));
    private static readonly SolidColorBrush LightHlFg = new(Color.FromArgb(255, 15, 76, 156));
    private static readonly SolidColorBrush DarkText = new(Color.FromArgb(255, 226, 232, 240));
    private static readonly SolidColorBrush LightText = new(Color.FromArgb(255, 31, 41, 55));
    private static readonly SolidColorBrush DarkComment = new(Color.FromArgb(255, 148, 163, 184));
    private static readonly SolidColorBrush LightComment = new(Color.FromArgb(255, 107, 114, 128));

    public static Brush PreviewCardBackground(string? theme) =>
        IsDarkPreview(theme) ? DarkCardBg : LightCardBg;

    public static Brush PreviewCardBorder(string? theme) =>
        IsDarkPreview(theme) ? DarkCardBorder : LightCardBorder;

    public static Brush PreviewPreeditBrush(string? theme) =>
        IsDarkPreview(theme) ? DarkPreedit : LightPreedit;

    public static Brush PreviewBadgeBrush(string? theme) =>
        IsDarkPreview(theme) ? DarkBadge : LightBadge;

    public static Brush PreviewItemBackground(bool isFirst, string? theme)
    {
        if (!isFirst) return TransparentBrush;
        return IsDarkPreview(theme) ? DarkHlBg : LightHlBg;
    }

    public static Brush PreviewItemForeground(bool isFirst, string? theme)
    {
        bool dark = IsDarkPreview(theme);
        if (isFirst) return dark ? DarkHlFg : LightHlFg;
        return dark ? DarkText : LightText;
    }

    public static Brush PreviewCommentForeground(bool isFirst, string? theme)
    {
        bool dark = IsDarkPreview(theme);
        if (isFirst) return dark ? DarkHlFg : LightHlFg;
        return dark ? DarkComment : LightComment;
    }

    public static Brush CandidateWordBrush(bool isFirst) =>
        Resource(isFirst ? "AccentTextFillColorPrimaryBrush" : "TextFillColorPrimaryBrush");

    public static FontWeight CandidateWordWeight(bool isFirst) =>
        isFirst ? Microsoft.UI.Text.FontWeights.Normal : Microsoft.UI.Text.FontWeights.Normal;

    public static Brush PleromaStatusForeground(bool success) =>
        Resource(success ? "SystemFillColorSuccessBrush" : "TextFillColorSecondaryBrush");

    /// <summary>行内提示的文字颜色：出错时红色，其余次要文字色。</summary>
    public static Brush MessageForeground(bool error) =>
        Resource(error ? "SystemFillColorCriticalBrush" : "TextFillColorSecondaryBrush");

    private static Brush Resource(string key) => (Brush)Application.Current.Resources[key];
}
