using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Models;
using Windows.UI.Text;

namespace SuzuSettings.Views;

/// <summary>供 x:Bind 函数绑定使用的静态转换，把视图模型里的纯数据转成 WinUI 类型。</summary>
public static class UiConverters
{
    private static readonly StackLayout HorizontalPreviewLayout = new() { Orientation = Orientation.Horizontal, Spacing = 14 };
    private static readonly StackLayout VerticalPreviewLayout = new() { Orientation = Orientation.Vertical, Spacing = 6 };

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

    public static Layout PreviewLayout(bool vertical) => vertical ? VerticalPreviewLayout : HorizontalPreviewLayout;

    public static Brush CandidateWordBrush(bool isFirst) =>
        Resource(isFirst ? "AccentTextFillColorPrimaryBrush" : "TextFillColorPrimaryBrush");

    public static FontWeight CandidateWordWeight(bool isFirst) =>
        isFirst ? Microsoft.UI.Text.FontWeights.SemiBold : Microsoft.UI.Text.FontWeights.Normal;

    public static Brush BadgeForeground(bool active) =>
        Resource(active ? "AccentTextFillColorPrimaryBrush" : "TextFillColorSecondaryBrush");

    private static Brush Resource(string key) => (Brush)Application.Current.Resources[key];
}
