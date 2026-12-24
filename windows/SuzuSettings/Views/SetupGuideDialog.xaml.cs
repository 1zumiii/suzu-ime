using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Models;
using SuzuSettings.ViewModels;
using Windows.System;
using Windows.UI.Text;

using SuzuSettings.Services;

namespace SuzuSettings.Views;

/// <summary>使用引导。见 SetupGuideViewModel；首次安装后由安装程序以 --page guide 打开。</summary>
public sealed partial class SetupGuideDialog : ContentDialog
{
    private readonly DispatcherTimer _timer = new() { Interval = TimeSpan.FromSeconds(1.5) };
    private bool _polling;

    public SetupGuideDialog(XamlRoot root, ModelsViewModel? models, DynamicSettingsViewModel? input, int? startStep = null)
    {
        ViewModel = new SetupGuideViewModel(models, startStep: startStep, input: input);
        InitializeComponent();
        XamlRoot = root;
        // 弹出层不继承窗口内容的主题：跟随左下角切换的浅色/深色
        if (root.Content is FrameworkElement host) RequestedTheme = host.ActualTheme;
        GuideBody.Width = Math.Clamp(root.Size.Width - 96, 0, 800);
        // 用户可能在系统设置里添加输入法，模型也可能在下载：开着时定时刷新
        _timer.Tick += OnTick;
        Opened += (_, _) => _timer.Start();
        Closed += (_, _) =>
        {
            _timer.Stop();
            ViewModel.Detach();
        };
    }

    public SetupGuideViewModel ViewModel { get; }

    /// <summary>用户点了“前往‘模型’页”。</summary>
    public bool OpenModels { get; private set; }

    private async void OnTick(object? sender, object e)
    {
        if (_polling) return;
        _polling = true;
        try
        {
            await ViewModel.PollAsync();
        }
        catch (Exception ex)
        {
            ErrorLog.Write(nameof(SetupGuideDialog), ex);
        }
        finally
        {
            _polling = false;
        }
    }

    private void OnPrimaryButtonClick(ContentDialog sender, ContentDialogButtonClickEventArgs args)
    {
        if (ViewModel.Advance()) args.Cancel = true;
    }

    private void OnSecondaryButtonClick(ContentDialog sender, ContentDialogButtonClickEventArgs args)
    {
        args.Cancel = true;
        ViewModel.Back();
    }

    private void OnFullPinyinChecked(object sender, RoutedEventArgs e) => ViewModel.SetPinyinMode(false);

    private void OnShuangpinChecked(object sender, RoutedEventArgs e) => ViewModel.SetPinyinMode(true);

    private void OnSingleModeChecked(object sender, RoutedEventArgs e) => ViewModel.UseSyzygy = false;

    private void OnSyzygyModeChecked(object sender, RoutedEventArgs e) => ViewModel.UseSyzygy = true;

    private async void OnOpenLanguageSettings(object sender, RoutedEventArgs e)
    {
        LanguageSettingsError.Visibility = Visibility.Collapsed;
        try
        {
            if (await Launcher.LaunchUriAsync(new Uri("ms-settings:regionlanguage"))) return;
        }
        catch (Exception ex)
        {
            ErrorLog.Write(nameof(SetupGuideDialog), ex);
        }
        LanguageSettingsError.Visibility = Visibility.Visible;
    }

    private void OnOpenModels(object sender, RoutedEventArgs e)
    {
        OpenModels = true;
        Hide();
    }
}

/// <summary>引导页 x:Bind 用的小函数：步骤圆点的填充、字重等。</summary>
public static class GuideVisuals
{
    /// <summary>当前步骤或已完成：实心强调色圆点。</summary>
    public static Visibility Filled(bool current, bool done) => current || done ? Visibility.Visible : Visibility.Collapsed;

    /// <summary>其余：空心圆圈和灰色编号。</summary>
    public static Visibility Hollow(bool current, bool done) => current || done ? Visibility.Collapsed : Visibility.Visible;

    /// <summary>当前但没完成：实心圆点上的编号。</summary>
    public static Visibility CurrentNumber(bool current, bool done) => current && !done ? Visibility.Visible : Visibility.Collapsed;

    public static FontWeight Weight(bool emphasized) => emphasized ? FontWeights.SemiBold : FontWeights.Normal;

    public static Brush SegmentForeground(bool selected) =>
        ThemeBrushes.Get(selected ? "PleromaModeSelectedTextBrush" : "TextFillColorSecondaryBrush");

}

/// <summary>一行说明：左边图标，右边文字。</summary>
public sealed class GuideFactLine : UserControl
{
    private readonly FontIcon _icon = new()
    {
        FontSize = 16,
        Width = 20,
        VerticalAlignment = VerticalAlignment.Top,
        Margin = new Thickness(0, 1, 0, 0),
    };

    private readonly TextBlock _text = new() { FontSize = 14, TextWrapping = TextWrapping.Wrap };

    public GuideFactLine()
    {
        IsTabStop = false;
        _icon.Foreground = ThemeBrushes.Get("TextFillColorSecondaryBrush");
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetAccessibilityView(_icon, Microsoft.UI.Xaml.Automation.Peers.AccessibilityView.Raw);
        var grid = new Grid { ColumnSpacing = 12 };
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        Grid.SetColumn(_text, 1);
        grid.Children.Add(_icon);
        grid.Children.Add(_text);
        Content = grid;
    }

    public string Glyph
    {
        get => _icon.Glyph;
        set => _icon.Glyph = value;
    }

    public string Text
    {
        get => _text.Text;
        set => _text.Text = value;
    }
}

/// <summary>编号步骤：灰色圆形编号加一句说明，同 Mac 的 NumberedSteps。</summary>
public sealed class GuideNumberedLine : UserControl
{
    private readonly TextBlock _number = new()
    {
        FontSize = 11,
        FontWeight = FontWeights.SemiBold,
        HorizontalAlignment = HorizontalAlignment.Center,
        VerticalAlignment = VerticalAlignment.Center,
    };

    private readonly TextBlock _text = new() { FontSize = 14, TextWrapping = TextWrapping.Wrap };

    public GuideNumberedLine()
    {
        IsTabStop = false;
        _number.Foreground = ThemeBrushes.Get("TextFillColorSecondaryBrush");
        var badge = new Grid
        {
            Width = 20,
            Height = 20,
            CornerRadius = new CornerRadius(10),
            VerticalAlignment = VerticalAlignment.Top,
            Background = ThemeBrushes.Get("ControlFillColorSecondaryBrush"),
            BorderBrush = ThemeBrushes.Get("CardStrokeColorDefaultBrush"),
            BorderThickness = new Thickness(1),
        };
        badge.Children.Add(_number);
        var grid = new Grid { ColumnSpacing = 10 };
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        Grid.SetColumn(_text, 1);
        grid.Children.Add(badge);
        grid.Children.Add(_text);
        Content = grid;
    }

    public string Number
    {
        get => _number.Text;
        set => _number.Text = value;
    }

    public string Text
    {
        get => _text.Text;
        set => _text.Text = value;
    }
}

/// <summary>“正在使用”标记：绿色对勾加文字（不只靠颜色表示状态）。</summary>
public sealed class GuideInUseMark : UserControl
{
    public GuideInUseMark()
    {
        IsTabStop = false;
        var success = ThemeBrushes.Get("SystemFillColorSuccessBrush");
        var panel = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6, VerticalAlignment = VerticalAlignment.Center };
        panel.Children.Add(new FontIcon { Glyph = "", FontSize = 14, Foreground = success });
        panel.Children.Add(new TextBlock { Text = "正在使用", FontSize = 13, Foreground = success, VerticalAlignment = VerticalAlignment.Center });
        Content = panel;
    }
}
