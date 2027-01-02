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
        ? Windows.UI.Color.FromArgb(0xFF, 0x9B, 0x7B, 0xF7)
        : Windows.UI.Color.FromArgb(0xFF, 0x4F, 0x80, 0xCF));

    private SolidColorBrush TextPrimaryBrush => new(IsDark
        ? Windows.UI.Color.FromArgb(0xF2, 0xF4, 0xF4, 0xF8)
        : Windows.UI.Color.FromArgb(0xFF, 0x1C, 0x1C, 0x22));

    private SolidColorBrush TextSecondaryBrush => new(IsDark
        ? Windows.UI.Color.FromArgb(0xFF, 0xA8, 0xA8, 0xB8)
        : Windows.UI.Color.FromArgb(0xFF, 0x56, 0x56, 0x64));

    private static SolidColorBrush Tint(SolidColorBrush brush, byte alpha) =>
        new(Windows.UI.Color.FromArgb(alpha, brush.Color.R, brush.Color.G, brush.Color.B));

    /// <summary>卡片不透明，星图只从卡片之间露出来；鼠标移上去亮一点。</summary>
    private Brush CardFillBrush(bool hovered) => ThemeBrushes.Get(hovered ? "StudioCardHoverBrush" : "StudioCardBrush", ThemeBrushes.ThemeOf(this));

    private SolidColorBrush CardBorderBrush(bool isActive, bool hovered) => isActive
        ? Tint(AccentBrush, 0xBF)
        : new SolidColorBrush(IsDark
            ? Windows.UI.Color.FromArgb(hovered ? (byte)0x29 : (byte)0x17, 0xFF, 0xFF, 0xFF)
            : Windows.UI.Color.FromArgb(hovered ? (byte)0x38 : (byte)0x1E, 0x58, 0x52, 0x4A));

    private void TrackHover(Border card, bool isActive, Action<bool> changed)
    {
        void Set(bool on)
        {
            card.Background = CardFillBrush(on);
            card.BorderBrush = CardBorderBrush(isActive, on);
            changed(on);
        }
        card.PointerEntered += (_, _) => Set(true);
        card.PointerExited += (_, _) => Set(false);
        card.PointerCanceled += (_, _) => Set(false);
    }

    private void Toolbar_SizeChanged(object sender, SizeChangedEventArgs e)
    {
        bool narrow = e.NewSize.Width < 860;
        Grid.SetRow(ToolbarButtons, narrow ? 1 : 0);
        Grid.SetColumn(ToolbarButtons, narrow ? 0 : 1);
        Grid.SetColumnSpan(FilterBar, narrow ? 2 : 1);
    }

    /// <summary>卡片文字区的一行，左边占满，右边随内容。定高，下载前后卡片不变高。</summary>
    private static Grid MakeCardRow(FrameworkElement left, FrameworkElement right, double height)
    {
        var grid = new Grid { Height = height, ColumnSpacing = 6 };
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        Grid.SetColumn(right, 1);
        grid.Children.Add(left);
        grid.Children.Add(right);
        return grid;
    }

    /// <summary>名称后面跟作者胶囊：官方作者前是强调色的勾，其余是淡色人像。</summary>
    private Grid MakeNameLine(string name, string author, bool official)
    {
        var line = new Grid { ColumnSpacing = 6, HorizontalAlignment = HorizontalAlignment.Left };
        line.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        line.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        line.Children.Add(new TextBlock
        {
            Text = name,
            FontSize = 12.5,
            FontWeight = FontWeights.SemiBold,
            Foreground = TextPrimaryBrush,
            MaxWidth = 130,
            TextTrimming = TextTrimming.CharacterEllipsis,
            VerticalAlignment = VerticalAlignment.Center,
        });
        if (!official && author.Length == 0) return line;
        var who = new Grid { ColumnSpacing = 3 };
        who.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        who.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        who.Children.Add(new FontIcon { Glyph = official ? "\uE930" : "\uE77B", FontSize = 11.5, Foreground = official ? AccentBrush : TextSecondaryBrush });
        var text = new TextBlock
        {
            Text = author,
            FontSize = 11,
            Foreground = official ? TextPrimaryBrush : TextSecondaryBrush,
            TextTrimming = TextTrimming.CharacterEllipsis,
            VerticalAlignment = VerticalAlignment.Center,
        };
        Grid.SetColumn(text, 1);
        who.Children.Add(text);
        var pill = new Border
        {
            Child = who,
            Padding = new Thickness(5, 1, 6, 2),
            CornerRadius = new CornerRadius(9),
            HorizontalAlignment = HorizontalAlignment.Left,
            VerticalAlignment = VerticalAlignment.Center,
            Background = BadgeFillBrush(official),
        };
        ToolTipService.SetToolTip(pill, official ? "官方主题" : "未验证作者身份");
        Grid.SetColumn(pill, 1);
        line.Children.Add(pill);
        return line;
    }

    private Border MakePill(string text) => new()
    {
        Padding = new Thickness(6, 1, 6, 2),
        CornerRadius = new CornerRadius(9),
        VerticalAlignment = VerticalAlignment.Center,
        Background = BadgeFillBrush(false),
        Child = new TextBlock { Text = text, FontSize = 11, Foreground = TextSecondaryBrush },
    };

    private static SolidColorBrush WhiteBrush => new(Microsoft.UI.Colors.White);

    private SolidColorBrush BadgeFillBrush(bool official) => new(IsDark
        ? Windows.UI.Color.FromArgb(official ? (byte)0x1E : (byte)0x14, 0xFF, 0xFF, 0xFF)
        : Windows.UI.Color.FromArgb(official ? (byte)0x16 : (byte)0x0E, 0x00, 0x00, 0x00));

    private static CardActionButton MakePrimaryButton(string text, bool isEnabled) => new() { Content = text, IsEnabled = isEnabled };

    /// <summary>预览处的骨架：与迷你预览同大小的淡色块，盖住还没备好的预览。</summary>
    private Border MakeSkeleton() => new()
    {
        Height = GalleryMiniPreview.PreviewHeight,
        CornerRadius = new CornerRadius(GalleryMiniPreview.PreviewCornerRadius),
        Background = new SolidColorBrush(IsDark
            ? Windows.UI.Color.FromArgb(0xFF, 0x13, 0x13, 0x18)
            : Windows.UI.Color.FromArgb(0xFF, 0xE8, 0xE5, 0xDD)),
        Child = new ProgressRing { IsActive = true, Width = 18, Height = 18, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center },
    };

    /// <summary>预览左上角、右上角的小标记：图标 + 字，胶囊形，压在预览图上。没有图标时传空串。</summary>
    private static Border MakeBadge(string glyph, string text, Brush bg, Brush fg, HorizontalAlignment h)
    {
        var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 4 };
        if (glyph.Length > 0) row.Children.Add(new FontIcon { Glyph = glyph, FontSize = 10, Foreground = fg, VerticalAlignment = VerticalAlignment.Center });
        row.Children.Add(new TextBlock { Text = text, FontSize = 11, FontWeight = FontWeights.SemiBold, Foreground = fg, VerticalAlignment = VerticalAlignment.Center });
        return new Border
        {
            Background = bg,
            CornerRadius = new CornerRadius(9),
            Padding = new Thickness(7, 2, 7, 3),
            Margin = new Thickness(8),
            HorizontalAlignment = h,
            VerticalAlignment = VerticalAlignment.Top,
            IsHitTestVisible = false,
            Child = row,
        };
    }

    /// <summary>“动态”：外观里有动图或滚动背景。浅色白底深字，深色半透明黑底白字。</summary>
    private Border MakeMotionBadge() => MakeKindBadge("\uE768", "动态", "包含动图或滚动背景");

    /// <summary>“实时渲染”：底板、光影和动画由渲染引擎现画。用到光线追踪的改标“光线追踪”。</summary>
    private Border MakeSceneBadge(bool traced) => traced
        ? MakeKindBadge("\uE706", "光线追踪", "折射和阴影由光线追踪实时计算")
        : MakeKindBadge("\uE945", "实时渲染", "光影和动画由渲染引擎实时绘制");

    private Border MakeKindBadge(string glyph, string text, string tip)
    {
        Border b = MakeBadge(glyph, text,
            new SolidColorBrush(IsDark ? Windows.UI.Color.FromArgb(0x8C, 0x00, 0x00, 0x00) : Windows.UI.Color.FromArgb(0xD1, 0xFF, 0xFF, 0xFF)),
            new SolidColorBrush(IsDark ? Windows.UI.Color.FromArgb(0xE6, 0xFF, 0xFF, 0xFF) : Windows.UI.Color.FromArgb(0xD1, 0x2E, 0x2C, 0x32)), HorizontalAlignment.Right);
        ToolTipService.SetToolTip(b, tip);
        return b;
    }
}
