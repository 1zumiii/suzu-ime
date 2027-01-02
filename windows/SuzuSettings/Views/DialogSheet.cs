using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Services;

namespace SuzuSettings.Views;

/// <summary>
/// 方案 A（macOS 分组卡片弹窗）的通用外壳整形与表单积木：
/// <list type="bullet">
/// <item><see cref="ApplyChrome"/> 统一改造 <see cref="ContentDialog"/> 外壳、遮罩和底部按钮栏，
/// 告别默认灰板与 50/50 大按钮，支持底部左侧辅助槽位（如“测试连接”）；</item>
/// <item><see cref="Header"/> 顶部微光图标、标题、副标题与关闭按钮；</item>
/// <item><see cref="GroupCard"/> macOS 风格分组圆角容器，子项显隐变化时自动维护分隔线；</item>
/// <item><see cref="Row"/> 左标签、右控件对齐行；</item>
/// <item><see cref="InfoPill"/> 主题色微高亮信息胶囊条。</item>
/// </list>
/// </summary>
public static class DialogSheet
{
    private const string StyledTag = "SuzuDialogSheetStyled";
    private static readonly System.Runtime.CompilerServices.ConditionalWeakTable<ContentDialog, HookState> Hooks = new();

    private sealed class HookState
    {
        public UIElement? FooterLeft;
    }

    /// <summary>
    /// 给对话框挂上统一外壳：14px 圆角、暗紫/暖纸渐变材质、柔和描边、聚焦遮罩，
    /// 以及“左辅助槽 + 右紧凑按钮（取消在左、主操作在右）”的底部操作栏。
    /// 对自绘底部、无系统按钮的弹窗（如 UpdateDialog）保持其自定义布局不动。
    /// </summary>
    public static void ApplyChrome(ContentDialog dialog, UIElement? footerLeft = null)
    {
        ElementTheme theme = ResolveTheme(dialog);
        dialog.CornerRadius = new CornerRadius(14);
        dialog.Background = Brush("DialogSurfaceBrush", theme);
        dialog.BorderBrush = Brush("DialogBorderBrush", theme);
        dialog.BorderThickness = new Thickness(1);
        dialog.Resources["ContentDialogBackground"] = Brush("DialogSurfaceBrush", theme);
        dialog.Resources["ContentDialogBorderBrush"] = Brush("DialogBorderBrush", theme);
        dialog.Resources["ContentDialogSmokeFill"] = Brush("DialogSmokeBrush", theme);
        dialog.Resources["OverlayCornerRadius"] = new CornerRadius(14);

        if (Hooks.TryGetValue(dialog, out HookState? state))
        {
            state.FooterLeft = footerLeft;
            return;
        }
        state = new HookState { FooterLeft = footerLeft };
        dialog.Resources.MergedDictionaries.Add(new ResourceDictionary { Source = new Uri("ms-appx:///Views/ControlLook.xaml") });
        Hooks.Add(dialog, state);
        dialog.Opened += (_, _) => RestyleTemplate(dialog, state.FooterLeft);
        EditorFocus.Attach(dialog);
    }

    /// <summary>窗口太矮放不下时可以滚动。用模板自带的滚动区：另套一层的话，点空白处时它会把焦点还给里面的输入框。</summary>
    public static void ScrollWhenShort(ContentDialog dialog) => dialog.Opened += (_, _) =>
    {
        if (FindByName<ScrollViewer>(dialog, "ContentScrollViewer") is { } area) area.VerticalScrollBarVisibility = ScrollBarVisibility.Auto;
    };

    private static void RestyleTemplate(ContentDialog dialog, UIElement? footerLeft)
    {
        ElementTheme theme = ResolveTheme(dialog);

        if (FindByName<Border>(dialog, "BackgroundElement") is { } chrome)
        {
            chrome.CornerRadius = new CornerRadius(14);
            chrome.Background = Brush("DialogSurfaceBrush", theme);
            chrome.BorderBrush = Brush("DialogBorderBrush", theme);
            chrome.BorderThickness = new Thickness(1);
        }

        // 标题字体轻量化：17px SemiBold；支持自定义 Header 撑满宽度（右上角关闭按钮贴右）
        if (FindByName<ContentControl>(dialog, "Title") is { } titleHost)
        {
            titleHost.FontSize = 17;
            titleHost.FontWeight = FontWeights.SemiBold;
            titleHost.HorizontalAlignment = HorizontalAlignment.Stretch;
            titleHost.HorizontalContentAlignment = HorizontalAlignment.Stretch;
        }

        if (FindByName<Grid>(dialog, "CommandSpace") is not { } commandSpace) return;
        if (Equals(commandSpace.Tag, StyledTag))
        {
            // 复用的 XAML 对话框（如 ManagerDialog）再次打开时刷新主题画刷即可
            commandSpace.Background = Brush("DialogFooterBrush", theme);
            commandSpace.BorderBrush = Brush("DialogDividerBrush", theme);
            return;
        }

        Button? primary = FindByName<Button>(commandSpace, "PrimaryButton");
        Button? secondary = FindByName<Button>(commandSpace, "SecondaryButton");
        Button? close = FindByName<Button>(commandSpace, "CloseButton");

        bool hasSystemButtons =
            (primary != null && primary.Visibility == Visibility.Visible) ||
            (secondary != null && secondary.Visibility == Visibility.Visible) ||
            (close != null && close.Visibility == Visibility.Visible);

        if (!hasSystemButtons && footerLeft == null) return;

        commandSpace.Tag = StyledTag;
        commandSpace.FlowDirection = FlowDirection.LeftToRight;
        commandSpace.Background = Brush("DialogFooterBrush", theme);
        commandSpace.BorderBrush = Brush("DialogDividerBrush", theme);
        commandSpace.BorderThickness = new Thickness(0, 1, 0, 0);
        commandSpace.Padding = new Thickness(20, 13, 20, 13);

        // 按钮自己排一行：[Secondary] [Close] [Primary]，左边剩下的空间可选放 footerLeft。
        // 模板的视觉状态会随按钮增减改 Grid.Column，留在原来的网格里会有两个按钮叠在一起
        commandSpace.ColumnDefinitions.Clear();
        commandSpace.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        commandSpace.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        if (footerLeft is FrameworkElement leftEl)
        {
            if (leftEl.Parent is Panel oldParent) oldParent.Children.Remove(leftEl);
            leftEl.HorizontalAlignment = HorizontalAlignment.Stretch;
            leftEl.VerticalAlignment = VerticalAlignment.Center;
            Grid.SetColumn(leftEl, 0);
            commandSpace.Children.Add(leftEl);
        }

        var actions = new StackPanel { Orientation = Orientation.Horizontal, XYFocusKeyboardNavigation = Microsoft.UI.Xaml.Input.XYFocusKeyboardNavigationMode.Enabled };
        foreach (Button? button in new[] { secondary, close, primary })
        {
            if (button == null) continue;
            commandSpace.Children.Remove(button);
            StyleActionButton(button);
            actions.Children.Add(button);
        }
        Grid.SetColumn(actions, 1);
        commandSpace.Children.Add(actions);
    }

    private static void StyleActionButton(Button btn)
    {
        btn.FlowDirection = FlowDirection.LeftToRight;
        btn.HorizontalAlignment = HorizontalAlignment.Stretch;
        btn.VerticalAlignment = VerticalAlignment.Center;
        btn.MinWidth = 76;
        btn.Margin = new Thickness(8, 0, 0, 0);
        btn.Padding = new Thickness(16, 6, 16, 7);
        btn.CornerRadius = new CornerRadius(6);
    }

    // ------------------------------------------------------------------ 方案 A 表单积木

    /// <summary>弹窗顶部栏：柔和主题色微光图标 + 标题/副标题 + 右上角关闭按钮。</summary>
    public static Grid Header(string glyph, string title, string? subtitle, Action? onClose, ElementTheme theme)
    {
        var grid = new Grid { ColumnSpacing = 12, Tag = title };
        AutomationProperties.SetName(grid, title);
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        var badge = new Border
        {
            Width = 34,
            Height = 34,
            CornerRadius = new CornerRadius(9),
            Background = Brush("DialogIconBadgeBrush", theme),
            BorderBrush = Brush("DialogIconBadgeBorderBrush", theme),
            BorderThickness = new Thickness(1),
            VerticalAlignment = VerticalAlignment.Center,
            Child = new FontIcon
            {
                Glyph = glyph,
                FontSize = 16,
                Foreground = Brush("AccentTextFillColorPrimaryBrush", theme),
                HorizontalAlignment = HorizontalAlignment.Center,
                VerticalAlignment = VerticalAlignment.Center,
            },
        };
        grid.Children.Add(badge);

        var text = new StackPanel { Spacing = 2, VerticalAlignment = VerticalAlignment.Center };
        text.Children.Add(new TextBlock
        {
            Text = title,
            FontSize = 18,
            FontWeight = FontWeights.SemiBold,
            Foreground = Brush("TextFillColorPrimaryBrush", theme),
        });
        if (!string.IsNullOrEmpty(subtitle))
        {
            text.Children.Add(new TextBlock
            {
                Text = subtitle,
                FontSize = 13,
                FontWeight = FontWeights.Normal,
                Foreground = Brush("TextFillColorSecondaryBrush", theme),
                TextWrapping = TextWrapping.Wrap,
            });
        }
        Grid.SetColumn(text, 1);
        grid.Children.Add(text);

        if (onClose != null)
        {
            var close = new Button
            {
                Content = new FontIcon { Glyph = "\uE711", FontSize = 11 },
                Style = (Style)Application.Current.Resources["SubtleButtonStyle"],
                Padding = new Thickness(7, 6, 7, 6),
                MinWidth = 0,
                MinHeight = 0,
                CornerRadius = new CornerRadius(7),
                VerticalAlignment = VerticalAlignment.Top,
            };
            AutomationProperties.SetName(close, "关闭");
            ToolTipService.SetToolTip(close, "关闭");
            close.Click += (_, _) => onClose();
            Grid.SetColumn(close, 2);
            grid.Children.Add(close);
        }

        return grid;
    }

    /// <summary>左标签（可带副说明）、右控件对齐行，用于放进 <see cref="GroupCard"/>。</summary>
    public static Grid Row(string label, FrameworkElement control, ElementTheme theme, string? description = null,
                           double controlWidth = double.NaN)
    {
        var grid = new Grid { ColumnSpacing = 14, Padding = new Thickness(18, 14, 18, 14) };
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        var left = new StackPanel { Spacing = 2, VerticalAlignment = VerticalAlignment.Center };
        left.Children.Add(new TextBlock
        {
            Text = label,
            FontSize = 14,
            Foreground = Brush("TextFillColorPrimaryBrush", theme),
        });
        if (!string.IsNullOrEmpty(description))
        {
            left.Children.Add(new TextBlock
            {
                Text = description,
                FontSize = 12.5,
                Foreground = Brush("TextFillColorSecondaryBrush", theme),
                TextWrapping = TextWrapping.Wrap,
            });
        }
        grid.Children.Add(left);

        if (!double.IsNaN(controlWidth)) control.Width = controlWidth;
        control.VerticalAlignment = VerticalAlignment.Center;
        Grid.SetColumn(control, 1);
        grid.Children.Add(control);
        return grid;
    }

    /// <summary>主题色微高亮信息胶囊条（例如同步目录预览）。</summary>
    public static Border InfoPill(string glyph, UIElement content, ElementTheme theme)
    {
        var grid = new Grid { ColumnSpacing = 8 };
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });

        grid.Children.Add(new FontIcon
        {
            Glyph = glyph,
            FontSize = 13,
            Foreground = Brush("AccentTextFillColorPrimaryBrush", theme),
            VerticalAlignment = VerticalAlignment.Center,
        });
        Grid.SetColumn((FrameworkElement)content, 1);
        grid.Children.Add(content);

        return new Border
        {
            Background = Brush("DialogPreviewPillBrush", theme),
            BorderBrush = Brush("DialogPreviewPillBorderBrush", theme),
            BorderThickness = new Thickness(1),
            CornerRadius = new CornerRadius(10),
            Padding = new Thickness(12, 8, 12, 8),
            Child = grid,
        };
    }

    /// <summary>macOS 风格分组圆角卡片容器，按子项可见性自动维护行间 1px 分隔线。</summary>
    public sealed class GroupCard : UserControl
    {
        private readonly StackPanel _stack = new();
        private readonly List<(UIElement Item, Border? Divider)> _entries = new();
        private readonly ElementTheme _theme;

        public GroupCard(ElementTheme theme)
        {
            _theme = theme;
            IsTabStop = false;   // 否则点卡片空白处时，焦点又回到里面第一个输入框
            Content = new Border
            {
                Background = Brush("DialogGroupBrush", theme),
                BorderBrush = Brush("DialogGroupBorderBrush", theme),
                BorderThickness = new Thickness(1),
                CornerRadius = new CornerRadius(11),
                Child = _stack,
            };
        }

        public void AddRow(UIElement item)
        {
            Border? divider = null;
            if (_entries.Count > 0)
            {
                divider = new Border
                {
                    Height = 1,
                    Background = Brush("DialogDividerBrush", _theme),
                    Margin = new Thickness(18, 0, 18, 0),
                };
                _stack.Children.Add(divider);
            }
            _stack.Children.Add(item);
            _entries.Add((item, divider));
            RefreshDividers();
        }

        /// <summary>当内部行显隐变化时调用：仅在两个相邻可见行之间显示分隔线。</summary>
        public void RefreshDividers()
        {
            bool seenVisible = false;
            foreach (var (item, divider) in _entries)
            {
                bool visible = item.Visibility == Visibility.Visible;
                if (divider != null)
                {
                    divider.Visibility = visible && seenVisible ? Visibility.Visible : Visibility.Collapsed;
                }
                if (visible) seenVisible = true;
            }
            Visibility = seenVisible ? Visibility.Visible : Visibility.Collapsed;
        }
    }

    // ------------------------------------------------------------------ 内部工具

    private static ElementTheme ResolveTheme(ContentDialog dialog) =>
        dialog.RequestedTheme != ElementTheme.Default ? dialog.RequestedTheme : ThemeBrushes.Current;

    private static Brush Brush(string key, ElementTheme theme) =>
        ThemeBrushes.Lookup(key, theme) as Brush ?? new SolidColorBrush(Microsoft.UI.Colors.Transparent);

    internal static T? FindByName<T>(DependencyObject root, string name) where T : FrameworkElement
    {
        int count = VisualTreeHelper.GetChildrenCount(root);
        for (int i = 0; i < count; i++)
        {
            DependencyObject child = VisualTreeHelper.GetChild(root, i);
            if (child is T match && match.Name == name) return match;
            if (FindByName<T>(child, name) is { } nested) return nested;
        }
        return null;
    }
}
