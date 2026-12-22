using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Services;
using SuzuSettings.Views;

namespace SuzuSettings.Pages;

public sealed partial class GalleryPage
{
    private bool IsDark => ThemeBrushes.IsDark(this);

    private SolidColorBrush AccentBrush => new(IsDark
        ? (SyzygyTheme.Active ? Windows.UI.Color.FromArgb(0xFF, 0x9B, 0x7B, 0xF7) : Windows.UI.Color.FromArgb(0xFF, 0x88, 0x64, 0xF0))
        : Windows.UI.Color.FromArgb(0xFF, 0x4F, 0x80, 0xCF));

    private SolidColorBrush TextPrimaryBrush => new(IsDark
        ? Windows.UI.Color.FromArgb(0xF2, 0xF4, 0xF4, 0xF8)
        : Windows.UI.Color.FromArgb(0xFF, 0x1C, 0x1C, 0x22));

    private SolidColorBrush TextSecondaryBrush => new(IsDark
        ? Windows.UI.Color.FromArgb(0xFF, 0xA8, 0xA8, 0xB8)
        : Windows.UI.Color.FromArgb(0xFF, 0x56, 0x56, 0x64));

    private SolidColorBrush SubtleFillBrush => new(IsDark
        ? Windows.UI.Color.FromArgb(0x18, 0xFF, 0xFF, 0xFF)
        : Windows.UI.Color.FromArgb(0x12, 0x00, 0x00, 0x00));

    private SolidColorBrush CardFillBrush => new(IsDark
        ? Windows.UI.Color.FromArgb(0x0E, 0xFF, 0xFF, 0xFF)
        : Windows.UI.Color.FromArgb(0xD6, 0xFF, 0xFE, 0xFB));

    private SolidColorBrush CardBorderBrush(bool isActive) => isActive
        ? new SolidColorBrush(Windows.UI.Color.FromArgb(0xBF, AccentBrush.Color.R, AccentBrush.Color.G, AccentBrush.Color.B))
        : new SolidColorBrush(IsDark
            ? Windows.UI.Color.FromArgb(0x1C, 0xFF, 0xFF, 0xFF)
            : Windows.UI.Color.FromArgb(0x1E, 0x58, 0x52, 0x4A));

    private static SolidColorBrush WhiteBrush => new(Microsoft.UI.Colors.White);

    private SolidColorBrush BadgeFillBrush(bool official) => new(IsDark
        ? Windows.UI.Color.FromArgb(official ? (byte)0x1E : (byte)0x14, 0xFF, 0xFF, 0xFF)
        : Windows.UI.Color.FromArgb(official ? (byte)0x16 : (byte)0x0E, 0x00, 0x00, 0x00));

    // 主按钮一律用 AccentButtonStyle：只设 Background/Foreground 的话，悬停和按下时模板会换回默认的灰底黑字
    private static Style AccentButtonStyle => (Style)Application.Current.Resources["AccentButtonStyle"];

    private Button MakePrimaryButton(string text, bool isEnabled) => SmallButton(new Button
    {
        Content = text,
        Style = AccentButtonStyle,
        BorderThickness = new Thickness(0),
        IsEnabled = isEnabled,
    });

    /// <summary>预览处的骨架：与迷你预览同大小的淡色块，盖住还没备好的预览。</summary>
    private Border MakeSkeleton() => new()
    {
        Height = GalleryMiniPreview.PreviewHeight,
        CornerRadius = new CornerRadius(GalleryMiniPreview.PreviewCornerRadius),
        Background = new SolidColorBrush(IsDark
            ? Windows.UI.Color.FromArgb(0xFF, 0x2A, 0x2A, 0x31)
            : Windows.UI.Color.FromArgb(0xFF, 0xE8, 0xE5, 0xDD)),
        Child = new ProgressRing { IsActive = true, Width = 18, Height = 18, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center },
    };

    /// <summary>预览左上角、右上角的小标记：图标 + 字，圆角与按钮一致（4），压在预览图上。</summary>
    private static Border MakeBadge(string glyph, string text, Brush bg, Brush fg, HorizontalAlignment h)
    {
        var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 4 };
        row.Children.Add(new FontIcon { Glyph = glyph, FontSize = 10, Foreground = fg, VerticalAlignment = VerticalAlignment.Center });
        row.Children.Add(new TextBlock { Text = text, FontSize = 11, FontWeight = FontWeights.SemiBold, Foreground = fg, VerticalAlignment = VerticalAlignment.Center });
        return new Border
        {
            Background = bg,
            CornerRadius = new CornerRadius(4),
            Padding = new Thickness(6, 2, 7, 3),
            Margin = new Thickness(8),
            HorizontalAlignment = h,
            VerticalAlignment = VerticalAlignment.Top,
            IsHitTestVisible = false,
            Child = row,
        };
    }

    /// <summary>“动态”：外观里有动图或滚动背景。浅色白底深字，深色半透明黑底白字。</summary>
    private Border MakeMotionBadge() => MakeKindBadge("\uE768", "动态", "包含动图或滚动背景");

    /// <summary>“实时渲染”：底板、光影和动画由渲染引擎现画。</summary>
    private Border MakeSceneBadge() => MakeKindBadge("\uE945", "实时渲染", "光影和动画由渲染引擎实时绘制");

    private Border MakeKindBadge(string glyph, string text, string tip)
    {
        Border b = MakeBadge(glyph, text,
            new SolidColorBrush(IsDark ? Windows.UI.Color.FromArgb(0x8C, 0x00, 0x00, 0x00) : Windows.UI.Color.FromArgb(0xD1, 0xFF, 0xFF, 0xFF)),
            new SolidColorBrush(IsDark ? Windows.UI.Color.FromArgb(0xE6, 0xFF, 0xFF, 0xFF) : Windows.UI.Color.FromArgb(0xD1, 0x2E, 0x2C, 0x32)), HorizontalAlignment.Right);
        ToolTipService.SetToolTip(b, tip);
        return b;
    }
}
