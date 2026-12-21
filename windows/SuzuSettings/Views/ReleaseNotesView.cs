using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Documents;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using SuzuSettings.Services;

namespace SuzuSettings.Views;

/// <summary>
/// 把 <see cref="ReleaseNotes"/> 解析出的块画成原生控件，排版对齐 macOS 的 ReleaseNotesView：
/// 标题分级加粗，列表带圆点或序号，引用左侧一条强调色竖线，代码块与表格带浅色底板，图片居中（GIF 自动播放）。
/// 文字都可选中复制。
/// </summary>
public static class ReleaseNotesView
{
    public static StackPanel Build(IReadOnlyList<ReleaseNotes.Block> blocks)
    {
        var panel = new StackPanel { Spacing = 10 };
        foreach (ReleaseNotes.Block block in blocks) panel.Children.Add(BuildBlock(block));
        return panel;
    }

    private static FrameworkElement BuildBlock(ReleaseNotes.Block block)
    {
        switch (block)
        {
            case ReleaseNotes.Heading h:
            {
                RichTextBlock text = Rich(h.Text);
                text.FontSize = h.Level <= 1 ? 22 : h.Level == 2 ? 18 : 15;
                text.FontWeight = FontWeights.SemiBold;
                text.LineHeight = 0;
                text.Margin = new Thickness(0, 6, 0, 0);
                return text;
            }
            case ReleaseNotes.Paragraph p:
                return Rich(p.Text);
            case ReleaseNotes.ListBlock list:
            {
                var grid = new Grid { ColumnSpacing = 8, RowSpacing = 6, Margin = new Thickness(4, 0, 0, 0) };
                grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
                grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
                for (int i = 0; i < list.Items.Count; i++)
                {
                    grid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
                    var marker = new TextBlock
                    {
                        Text = list.Ordered ? $"{i + 1}." : "•",
                        Foreground = Brush("TextFillColorSecondaryBrush"),
                        HorizontalAlignment = HorizontalAlignment.Right,
                    };
                    Grid.SetRow(marker, i);
                    grid.Children.Add(marker);
                    RichTextBlock item = Rich(list.Items[i]);
                    Grid.SetRow(item, i);
                    Grid.SetColumn(item, 1);
                    grid.Children.Add(item);
                }
                return grid;
            }
            case ReleaseNotes.Quote q:
            {
                StackPanel inner = Build(q.Inner);
                foreach (UIElement child in inner.Children)
                {
                    if (child is RichTextBlock r) r.Foreground = Brush("TextFillColorSecondaryBrush");
                }
                var bar = new Border
                {
                    Width = 3,
                    CornerRadius = new CornerRadius(1.5),
                    Background = Brush("AccentFillColorDefaultBrush"),
                    Opacity = 0.6,
                };
                var grid = new Grid { ColumnSpacing = 10 };
                grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
                grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
                grid.Children.Add(bar);
                Grid.SetColumn(inner, 1);
                grid.Children.Add(inner);
                return grid;
            }
            case ReleaseNotes.Alert a:
                return BuildAlert(a);
            case ReleaseNotes.Code c:
                return new Border
                {
                    Padding = new Thickness(10),
                    CornerRadius = new CornerRadius(6),
                    Background = Brush("SubtleFillColorSecondaryBrush"),
                    Child = new TextBlock
                    {
                        Text = c.Text,
                        FontFamily = new FontFamily("Cascadia Mono, Consolas"),
                        FontSize = 13,
                        TextWrapping = TextWrapping.Wrap,
                        IsTextSelectionEnabled = true,
                    },
                };
            case ReleaseNotes.Rule:
                return new Border
                {
                    Height = 1,
                    Margin = new Thickness(0, 4, 0, 4),
                    Background = Brush("DividerStrokeColorDefaultBrush"),
                };
            case ReleaseNotes.Table t:
                return BuildTable(t);
            case ReleaseNotes.Image img:
                return BuildImage(img);
            default:
                return new TextBlock();
        }
    }

    private static FrameworkElement BuildAlert(ReleaseNotes.Alert a)
    {
        (string title, string glyph, Windows.UI.Color tint) = a.Kind switch
        {
            ReleaseNotes.AlertKind.Note => ("说明", "\uE946", Windows.UI.Color.FromArgb(255, 59, 130, 246)),
            ReleaseNotes.AlertKind.Tip => ("提示", "\uEA80", Windows.UI.Color.FromArgb(255, 34, 165, 90)),
            ReleaseNotes.AlertKind.Important => ("重要", "\uE8F2", Windows.UI.Color.FromArgb(255, 139, 92, 246)),
            ReleaseNotes.AlertKind.Warning => ("注意", "\uE7BA", Windows.UI.Color.FromArgb(255, 217, 119, 6)),
            ReleaseNotes.AlertKind.Caution => ("警告", "\uEA39", Windows.UI.Color.FromArgb(255, 220, 38, 38)),
            _ => ("说明", "\uE946", Windows.UI.Color.FromArgb(255, 59, 130, 246)),
        };
        var tintBrush = new SolidColorBrush(tint);
        var bgBrush = new SolidColorBrush(Windows.UI.Color.FromArgb(18, tint.R, tint.G, tint.B));
        var header = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6 };
        header.Children.Add(new FontIcon { Glyph = glyph, FontSize = 13, Foreground = tintBrush });
        header.Children.Add(new TextBlock { Text = title, FontWeight = FontWeights.SemiBold, Foreground = tintBrush });
        var content = new StackPanel { Spacing = 6 };
        content.Children.Add(header);
        content.Children.Add(Build(a.Inner));
        var bar = new Border
        {
            Width = 3,
            CornerRadius = new CornerRadius(1.5),
            Background = tintBrush,
            Opacity = 0.85,
        };
        var grid = new Grid { ColumnSpacing = 10 };
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        grid.Children.Add(bar);
        Grid.SetColumn(content, 1);
        grid.Children.Add(content);
        return new Border
        {
            Padding = new Thickness(10),
            CornerRadius = new CornerRadius(8),
            Background = bgBrush,
            Child = grid,
        };
    }

    /// <summary>
    /// 远程图片：不超过可用宽度，按 width 属性限宽（百分比随弹窗宽度变化），居中。加载失败时换成说明文字。
    /// </summary>
    private static FrameworkElement BuildImage(ReleaseNotes.Image img)
    {
        var host = new Grid();
        var image = new Image
        {
            Source = new BitmapImage(new Uri(img.Url)),   // AutoPlay 默认开：GIF 自动循环播放
            Stretch = Stretch.Uniform,
            HorizontalAlignment = HorizontalAlignment.Center,
        };
        AutomationProperties.SetName(image, img.Alt);
        if (img.Width is double w)
        {
            if (img.WidthIsPercent) host.SizeChanged += (_, e) => image.MaxWidth = Math.Max(1, e.NewSize.Width * w / 100);
            else image.MaxWidth = w;
        }
        image.ImageFailed += (_, _) =>
        {
            host.Children.Clear();
            if (img.Alt.Trim().Length == 0) return;
            RichTextBlock alt = Rich(img.Alt.Trim());
            alt.Foreground = Brush("TextFillColorSecondaryBrush");
            alt.HorizontalAlignment = HorizontalAlignment.Center;
            host.Children.Add(alt);
        };
        host.Children.Add(image);
        return host;
    }

    private static FrameworkElement BuildTable(ReleaseNotes.Table t)
    {
        var grid = new Grid { ColumnSpacing = 16, RowSpacing = 8 };
        for (int c = 0; c < t.Header.Count; c++)
        {
            grid.ColumnDefinitions.Add(new ColumnDefinition
            {
                Width = c == t.Header.Count - 1 ? new GridLength(1, GridUnitType.Star) : GridLength.Auto,
            });
        }
        grid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        grid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        for (int c = 0; c < t.Header.Count; c++)
        {
            RichTextBlock cell = Rich(t.Header[c]);
            cell.FontWeight = FontWeights.SemiBold;
            Grid.SetColumn(cell, c);
            grid.Children.Add(cell);
        }
        var divider = new Border { Height = 1, Background = Brush("DividerStrokeColorDefaultBrush") };
        Grid.SetRow(divider, 1);
        Grid.SetColumnSpan(divider, Math.Max(1, t.Header.Count));
        grid.Children.Add(divider);
        for (int r = 0; r < t.Rows.Count; r++)
        {
            grid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
            for (int c = 0; c < t.Rows[r].Count; c++)
            {
                RichTextBlock cell = Rich(t.Rows[r][c]);
                Grid.SetRow(cell, r + 2);
                Grid.SetColumn(cell, c);
                grid.Children.Add(cell);
            }
        }
        return new Border
        {
            Padding = new Thickness(12),
            CornerRadius = new CornerRadius(8),
            Background = Brush("SubtleFillColorTertiaryBrush"),
            Child = grid,
        };
    }

    /// <summary>一段带行内格式的文字。链接用 Hyperlink（系统浏览器打开），行内代码用等宽字体。</summary>
    private static RichTextBlock Rich(string markdown)
    {
        var para = new Paragraph();
        foreach (ReleaseNotes.Span span in ReleaseNotes.Inline(markdown))
        {
            Inline run = MakeRun(span);
            if (span.Link is { } link && Uri.TryCreate(link, UriKind.Absolute, out Uri? uri))
            {
                var hyper = new Hyperlink { NavigateUri = uri };
                ToolTipService.SetToolTip(hyper, link);
                hyper.Inlines.Add(run);
                para.Inlines.Add(hyper);
            }
            else
            {
                para.Inlines.Add(run);
            }
        }
        var block = new RichTextBlock
        {
            TextWrapping = TextWrapping.Wrap,
            IsTextSelectionEnabled = true,
            LineHeight = 22,
        };
        block.Blocks.Add(para);
        return block;
    }

    private static Inline MakeRun(ReleaseNotes.Span span)
    {
        var run = new Run { Text = span.Text };
        if (span.Bold) run.FontWeight = FontWeights.SemiBold;
        if (span.Italic) run.FontStyle = Windows.UI.Text.FontStyle.Italic;
        if (span.Code)
        {
            run.FontFamily = new FontFamily("Cascadia Mono, Consolas");
            run.Foreground = Brush("AccentTextFillColorPrimaryBrush");
        }
        return run;
    }

    private static Brush Brush(string key) => ThemeBrushes.Get(key);
}
