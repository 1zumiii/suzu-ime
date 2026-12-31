using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Windows.UI;

namespace SuzuSettings.Views;

/// <summary>三种推理模式的配色，照 Mac 的 HenosisPalette。</summary>
public static class TierPalette
{
    public static readonly Color Purple = Rgb(0x8B, 0x6C, 0xFF), PurpleSoft = Rgb(0xC8, 0x9E, 0xFF),
        Gold = Rgb(0xF5, 0xCF, 0x87), GoldDeep = Rgb(0xE6, 0xB9, 0x6A), Ink = Rgb(0x0F, 0x14, 0x24);

    public static Color Accent(bool dark) => dark ? Rgb(0x9B, 0x7B, 0xF7) : Rgb(0x4F, 0x80, 0xCF);

    /// <summary>卡片标识和图标的颜色。</summary>
    public static Color Badge(int mode, bool dark) => mode == ModelsViewModel.HenosisMode
        ? dark ? Gold : Rgb(0xB8, 0x7D, 0x1F)
        : dark ? Rgb(0xC4, 0xB2, 0xFF) : Accent(false);

    internal static Color Rgb(byte r, byte g, byte b) => Color.FromArgb(255, r, g, b);

    internal static PleromaGlyph Glyph(int mode) => mode switch
    {
        ModelsViewModel.HenosisMode => new HenosisGlyph(),
        ModelsViewModel.SyzygyMode => new SyzygyRingsGlyph(),
        _ => new ArcheGlyph(),
    };
}

/// <summary>卡片左上角的标识：图标加“Henosis · 汇流”。</summary>
public sealed class TierBadge : UserControl
{
    public static readonly DependencyProperty ModeProperty = DependencyProperty.Register(
        nameof(Mode), typeof(int), typeof(TierBadge), new PropertyMetadata(-1, (d, _) => ((TierBadge)d).Refresh()));

    public static readonly DependencyProperty TextProperty = DependencyProperty.Register(
        nameof(Text), typeof(string), typeof(TierBadge), new PropertyMetadata("", (d, _) => ((TierBadge)d).Refresh()));

    public TierBadge()
    {
        IsTabStop = false;
        ActualThemeChanged += (_, _) => Refresh();
    }

    public int Mode
    {
        get => (int)GetValue(ModeProperty);
        set => SetValue(ModeProperty, value);
    }

    public string Text
    {
        get => (string)GetValue(TextProperty);
        set => SetValue(TextProperty, value);
    }

    private void Refresh()
    {
        if (Mode < 0) return;
        var brush = new SolidColorBrush(TierPalette.Badge(Mode, ThemeBrushes.IsDark(this)));
        PleromaGlyph glyph = TierPalette.Glyph(Mode);
        glyph.Foreground = brush;
        glyph.VerticalAlignment = VerticalAlignment.Center;
        var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6 };
        row.Children.Add(glyph);
        row.Children.Add(new TextBlock { Text = Text, FontSize = 13, FontWeight = FontWeights.Medium, Foreground = brush, VerticalAlignment = VerticalAlignment.Center });
        Content = row;
    }
}

/// <summary>原初、交织、汇流三档切换，模型页和使用引导共用。沿用分段切换条的外形。</summary>
public sealed class InferenceModeSwitch : UserControl
{
    private static readonly string[] Names = { "原初", "交织", "汇流" };

    public static readonly DependencyProperty ModeProperty = DependencyProperty.Register(
        nameof(Mode), typeof(int), typeof(InferenceModeSwitch), new PropertyMetadata(0, (d, _) => ((InferenceModeSwitch)d).Refresh()));

    private readonly RadioButton[] _buttons = new RadioButton[3];

    public InferenceModeSwitch()
    {
        IsTabStop = false;
        var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 2 };
        string group = "InferenceMode" + GetHashCode();
        for (int i = 0; i < Names.Length; i++)
        {
            int mode = i;
            var b = new RadioButton { GroupName = group, Style = (Style)Application.Current.Resources["InferenceSegmentStyle"] };
            AutomationProperties.SetName(b, Names[i]);
            b.Checked += (_, _) => Mode = mode;
            _buttons[i] = b;
            row.Children.Add(b);
        }
        var track = new Border { Style = (Style)Application.Current.Resources["SegmentTrackStyle"], Child = row };
        AutomationProperties.SetName(track, "推理模式");
        Content = track;
        ActualThemeChanged += (_, _) => Refresh();
        IsEnabledChanged += (_, _) => Opacity = IsEnabled ? 1 : 0.5;
        Refresh();
    }

    /// <summary>ModelsViewModel 的 SingleMode、SyzygyMode、HenosisMode。</summary>
    public int Mode
    {
        get => (int)GetValue(ModeProperty);
        set => SetValue(ModeProperty, value);
    }

    private void Refresh()
    {
        bool dark = ThemeBrushes.IsDark(this);
        for (int i = 0; i < _buttons.Length; i++)
        {
            bool on = i == Mode;
            Color fg = !on ? ((SolidColorBrush)ThemeBrushes.Get("TextFillColorSecondaryBrush", dark ? ElementTheme.Dark : ElementTheme.Light)).Color
                : i == ModelsViewModel.HenosisMode ? TierPalette.Ink
                : i == ModelsViewModel.SyzygyMode || dark ? Color.FromArgb(255, 255, 255, 255) : TierPalette.Ink;
            var brush = new SolidColorBrush(fg);
            PleromaGlyph glyph = TierPalette.Glyph(i);
            glyph.Width = glyph.Height = 14;
            glyph.Foreground = brush;
            glyph.VerticalAlignment = VerticalAlignment.Center;
            var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 5 };
            row.Children.Add(glyph);
            row.Children.Add(new TextBlock
            {
                Text = Names[i], FontSize = 13, Foreground = brush, VerticalAlignment = VerticalAlignment.Center,
                FontWeight = on ? FontWeights.SemiBold : FontWeights.Normal,
            });
            _buttons[i].Content = new Border
            {
                CornerRadius = new CornerRadius(4), Padding = new Thickness(12, 5, 12, 5), Child = row,
                Background = on ? Fill(i, dark) : new SolidColorBrush(Color.FromArgb(0, 0, 0, 0)),
            };
            _buttons[i].IsChecked = on;
        }
    }

    private static Brush Fill(int mode, bool dark)
    {
        if (mode == ModelsViewModel.SingleMode)
            return new SolidColorBrush(dark ? Color.FromArgb(0x30, 255, 255, 255) : Color.FromArgb(255, 255, 255, 255));
        bool henosis = mode == ModelsViewModel.HenosisMode;
        var g = new LinearGradientBrush
        {
            StartPoint = new Windows.Foundation.Point(0, 0),
            EndPoint = henosis ? new Windows.Foundation.Point(1, 0) : new Windows.Foundation.Point(0, 1),
        };
        g.GradientStops.Add(new GradientStop { Color = henosis ? TierPalette.Purple : TierPalette.Accent(dark), Offset = 0 });
        g.GradientStops.Add(new GradientStop { Color = henosis ? TierPalette.GoldDeep : SyzygyTheme.AccentDeep(dark), Offset = 1 });
        return g;
    }
}

/// <summary>“如何选择模式？”：三种模式各适合什么，大致的延迟和内存。</summary>
public sealed class InferenceModeGuide : UserControl
{
    // Ryzen 7 9700X 实测（CPU，100 ms 一键，8 个候选）；汇流按平时打字约四成按键会精排取平均
    private static readonly (int Mode, string Name, string Latin, string Detail, int Ms, int Mb)[] Tiers =
    {
        (ModelsViewModel.SingleMode, "原初", "Arche", "注重响应速度与资源占用，适合轻量使用。", 1, 110),
        (ModelsViewModel.SyzygyMode, "交织", "Syzygy", "兼顾准确率与运行效率，适合日常输入。", 3, 220),
        (ModelsViewModel.HenosisMode, "汇流", "Henosis", "更注重语义连贯与前文记忆，适合连续输入。", 4, 360),
    };

    public InferenceModeGuide()
    {
        IsTabStop = false;
        Width = 600;
        Loaded += (_, _) => Build();
    }

    private void Build()
    {
        bool dark = ThemeBrushes.IsDark(this);
        ElementTheme theme = dark ? ElementTheme.Dark : ElementTheme.Light;
        Brush secondary = ThemeBrushes.Get("TextFillColorSecondaryBrush", theme);
        var columns = new Grid { ColumnSpacing = 16 };
        for (int i = 0; i < Tiers.Length; i++)
        {
            var t = Tiers[i];
            if (i > 0)
            {
                columns.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
                var line = new Border { Width = 1, Background = ThemeBrushes.Get("DividerStrokeColorDefaultBrush", theme) };
                Grid.SetColumn(line, i * 2 - 1);
                columns.Children.Add(line);
            }
            columns.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            PleromaGlyph glyph = TierPalette.Glyph(t.Mode);
            glyph.Width = glyph.Height = t.Mode == ModelsViewModel.SyzygyMode ? 34 : 26;
            glyph.HorizontalAlignment = HorizontalAlignment.Left;
            glyph.Foreground = t.Mode == ModelsViewModel.SingleMode ? secondary : new SolidColorBrush(TierPalette.Badge(t.Mode, dark));
            var column = new StackPanel { Spacing = 6 };
            column.Children.Add(new Border { Height = 34, Child = glyph });
            column.Children.Add(new TextBlock { Text = t.Name, FontSize = 20, FontWeight = FontWeights.SemiBold });
            column.Children.Add(new TextBlock { Text = t.Latin, FontSize = 13, Foreground = secondary });
            column.Children.Add(new TextBlock { Text = t.Detail, FontSize = 13, TextWrapping = TextWrapping.Wrap, MinHeight = 56 });
            column.Children.Add(new TextBlock { Text = $"延迟 {t.Ms} ms · 内存 {t.Mb} MB", FontSize = 12, Foreground = secondary });
            Grid.SetColumn(column, i * 2);
            columns.Children.Add(column);
        }
        var title = new TextBlock { Text = "如何选择模式？", FontSize = 17, FontWeight = FontWeights.SemiBold };
        AutomationProperties.SetHeadingLevel(title, Microsoft.UI.Xaml.Automation.Peers.AutomationHeadingLevel.Level2);
        var root = new StackPanel { Spacing = 16, Padding = new Thickness(4) };
        root.Children.Add(title);
        root.Children.Add(columns);
        root.Children.Add(new TextBlock
        {
            Text = "以 Ryzen 7 9700X 为例，仅供参考。", FontSize = 12, Foreground = ThemeBrushes.Get("TextFillColorTertiaryBrush", theme),
        });
        Content = root;
    }
}
