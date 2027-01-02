using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Markup;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Views;

/// <summary>
/// 属性栏里的一张卡片：标题栏有收起箭头、图标和名称，效果的右边还有试播和移除。没有标题的只是一块底。
/// 收起与否记在 <see cref="StudioLayout.Groups"/>，同名的卡片共用。
/// </summary>
[ContentProperty(Name = nameof(Body))]
public sealed class StudioCard : UserControl
{
    private readonly Border _box = new() { CornerRadius = new CornerRadius(9), BorderThickness = new Thickness(1) };
    private readonly Grid _header = new() { Height = 32, Visibility = Visibility.Collapsed };
    private readonly Border _headerFill = new() { CornerRadius = new CornerRadius(8, 8, 0, 0), Opacity = 0.5 };
    private readonly Border _line = new() { Height = 1 };
    private readonly Border _inside = new() { Padding = new Thickness(12, 8, 12, 8) };
    private readonly Button _toggle;
    private readonly FontIcon _arrow = new() { FontSize = 8, Width = 10 }, _icon = new() { FontSize = 12, Width = 16 };
    private readonly TextBlock _title = new() { FontSize = 12, FontWeight = Microsoft.UI.Text.FontWeights.SemiBold, VerticalAlignment = VerticalAlignment.Center };
    private readonly TextBlock _note = new() { FontSize = 11, VerticalAlignment = VerticalAlignment.Center, TextTrimming = TextTrimming.CharacterEllipsis, TextAlignment = TextAlignment.Right };
    private readonly Button _play, _remove;
    private string _name = "", _remark = "";
    private CardTone _tone;
    private bool _bare;

    public StudioCard()
    {
        var label = new Grid { ColumnSpacing = 6 };
        foreach (GridLength w in new[] { GridLength.Auto, GridLength.Auto, GridLength.Auto, new GridLength(1, GridUnitType.Star) }) label.ColumnDefinitions.Add(new ColumnDefinition { Width = w });
        FrameworkElement[] parts = { _arrow, _icon, _title, _note };
        for (int i = 0; i < parts.Length; i++)
        {
            Grid.SetColumn(parts[i], i);
            label.Children.Add(parts[i]);
        }
        _toggle = Plain(label);
        _toggle.HorizontalAlignment = HorizontalAlignment.Stretch;
        _toggle.HorizontalContentAlignment = HorizontalAlignment.Stretch;
        _toggle.Height = 32;
        _toggle.Padding = new Thickness(12, 0, 4, 0);
        _toggle.Click += (_, _) => IsOpen = !IsOpen;
        _play = Mini("\uE768", () => PlayClick?.Invoke(this, EventArgs.Empty));
        _remove = Mini("\uE738", () => RemoveClick?.Invoke(this, EventArgs.Empty));
        var buttons = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 2, Margin = new Thickness(0, 0, 6, 0), Children = { _play, _remove } };
        _header.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        _header.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        Grid.SetColumnSpan(_headerFill, 2);
        Grid.SetColumn(buttons, 1);
        _header.Children.Add(_headerFill);
        _header.Children.Add(_toggle);
        _header.Children.Add(buttons);
        _box.Child = new StackPanel { Children = { _header, _line, _inside } };
        Content = _box;
        ApplyBrushes();
        ActualThemeChanged += (_, _) => ApplyBrushes();
        Refresh();
    }

    public string Title
    {
        get => _name;
        set
        {
            if (_name == value) return;
            _name = value;
            Refresh();
        }
    }

    public string Glyph { set => _icon.Glyph = value; }

    public CardTone Tone
    {
        set
        {
            _tone = value;
            ApplyBrushes();
        }
    }

    /// <summary>标题右边的小字，例如跟随谁。</summary>
    public string Note
    {
        get => _remark;
        set
        {
            if (_remark == value) return;
            _remark = value;
            Refresh();
        }
    }

    public UIElement? Body
    {
        get => _inside.Child;
        set => _inside.Child = value;
    }

    /// <summary>没有参数，只有标题栏。</summary>
    public bool Bare
    {
        set
        {
            _bare = value;
            Refresh();
        }
    }

    public bool CanPlay { set => _play.Visibility = value ? Visibility.Visible : Visibility.Collapsed; }
    public bool CanRemove { set => _remove.Visibility = value ? Visibility.Visible : Visibility.Collapsed; }
    public bool RemoveEnabled { set => _remove.IsEnabled = value; }

    public event EventHandler? PlayClick;
    public event EventHandler? RemoveClick;

    /// <summary>刚展开。里面的控件到这时才需要建。</summary>
    public event EventHandler? Opened;

    public bool IsOpen
    {
        get => _name.Length == 0 || !StudioLayout.Shared.Groups.Contains("-" + _name);
        set
        {
            if (_name.Length == 0 || value == IsOpen) return;
            if (value) StudioLayout.Shared.Groups.Remove("-" + _name);
            else StudioLayout.Shared.Groups.Add("-" + _name);
            StudioLayout.Shared.Save();
            Refresh();
            if (value) Opened?.Invoke(this, EventArgs.Empty);
        }
    }

    private void Refresh()
    {
        bool titled = _name.Length > 0, open = IsOpen && !_bare;
        _header.Visibility = titled ? Visibility.Visible : Visibility.Collapsed;
        _line.Visibility = titled && open ? Visibility.Visible : Visibility.Collapsed;
        _inside.Visibility = open ? Visibility.Visible : Visibility.Collapsed;
        _title.Text = _name;
        _note.Text = _remark;
        _arrow.Glyph = open ? "\uE70D" : "\uE76C";
        _arrow.Opacity = _bare ? 0 : 1;
        _toggle.IsHitTestVisible = _toggle.IsTabStop = !_bare;
        string state = _bare ? "" : open ? "，已展开" : "，已收起";
        AutomationProperties.SetName(_toggle, _name + state + (_remark.Length > 0 ? "，" + _remark : ""));
        Tell(_play, "预览" + _name);
        Tell(_remove, "移除" + _name);
    }

    private void ApplyBrushes()
    {
        ElementTheme theme = ThemeBrushes.ThemeOf(this);
        _box.Background = ThemeBrushes.Get("StudioCardBrush", theme);
        _box.BorderBrush = _line.Background = ThemeBrushes.Get("StudioDividerBrush", theme);
        _headerFill.Background = ThemeBrushes.Get("StudioHeaderBrush", theme);
        _arrow.Foreground = _remove.Foreground = ThemeBrushes.Get("TextFillColorSecondaryBrush", theme);
        _note.Foreground = ThemeBrushes.Get("TextFillColorTertiaryBrush", theme);
        _play.Foreground = ThemeBrushes.Get("StudioAccentBrush", theme);
        _icon.Foreground = ThemeBrushes.Get(_tone switch { CardTone.Warm => "StudioWarmBrush", CardTone.Cool => "StudioCoolBrush", _ => "StudioAccentBrush" }, theme);
    }

    internal static Button Plain(object content) => new() { Content = content, Style = (Style)Application.Current.Resources["StudioPlainButtonStyle"] };

    internal static void Tell(Button b, string name)
    {
        ToolTipService.SetToolTip(b, name);
        AutomationProperties.SetName(b, name);
    }

    private static Button Mini(string glyph, Action click)
    {
        Button b = Plain(new FontIcon { Glyph = glyph, FontSize = 10 });
        b.Width = 22;
        b.Height = 22;
        b.Padding = new Thickness(0);
        b.Visibility = Visibility.Collapsed;
        b.Click += (_, _) => click();
        return b;
    }
}

/// <summary>卡片里可以折叠的一组，默认收起，右边写现状。展开与否按 <see cref="Key"/> 记住。</summary>
[ContentProperty(Name = nameof(Body))]
public sealed class FoldGroup : UserControl
{
    private readonly Border _line = new() { Height = 1, Margin = new Thickness(0, 0, 0, 4) };
    private readonly FontIcon _arrow = new() { FontSize = 8, Width = 10 };
    private readonly TextBlock _title = new() { FontSize = 11.5, VerticalAlignment = VerticalAlignment.Center };
    private readonly TextBlock _note = new() { FontSize = 11.5, VerticalAlignment = VerticalAlignment.Center, TextTrimming = TextTrimming.CharacterEllipsis, TextAlignment = TextAlignment.Right };
    private readonly Button _toggle;
    private readonly Border _inside = new() { Margin = new Thickness(0, 7, 0, 0) };

    public FoldGroup()
    {
        var label = new Grid { ColumnSpacing = 4 };
        foreach (GridLength w in new[] { GridLength.Auto, GridLength.Auto, new GridLength(1, GridUnitType.Star) }) label.ColumnDefinitions.Add(new ColumnDefinition { Width = w });
        FrameworkElement[] parts = { _arrow, _title, _note };
        for (int i = 0; i < parts.Length; i++)
        {
            Grid.SetColumn(parts[i], i);
            label.Children.Add(parts[i]);
        }
        _toggle = StudioCard.Plain(label);
        _toggle.HorizontalAlignment = HorizontalAlignment.Stretch;
        _toggle.HorizontalContentAlignment = HorizontalAlignment.Stretch;
        _toggle.Padding = new Thickness(0);
        _toggle.Click += (_, _) => IsOpen = !IsOpen;
        Content = new StackPanel { Children = { _line, _toggle, _inside } };
        ApplyBrushes();
        ActualThemeChanged += (_, _) => ApplyBrushes();
        Refresh();
    }

    public string Title
    {
        get => _name;
        set
        {
            _name = value;
            Refresh();
        }
    }
    private string _name = "高级";

    public string Key
    {
        get => _key;
        set
        {
            _key = value;
            Refresh();
        }
    }
    private string _key = "";

    public string Note
    {
        get => _note.Text;
        set
        {
            if (_note.Text == value) return;
            _note.Text = value;
            Refresh();
        }
    }

    public UIElement? Body
    {
        get => _inside.Child;
        set => _inside.Child = value;
    }

    /// <summary>上面还有别的行时才画线。</summary>
    public bool HasLine { set => _line.Visibility = value ? Visibility.Visible : Visibility.Collapsed; }

    public event EventHandler? Opened;

    public bool IsOpen
    {
        get => _key.Length > 0 && StudioLayout.Shared.Groups.Contains(_key);
        set
        {
            if (_key.Length == 0 || value == IsOpen) return;
            if (value) StudioLayout.Shared.Groups.Add(_key);
            else StudioLayout.Shared.Groups.Remove(_key);
            StudioLayout.Shared.Save();
            Refresh();
            if (value) Opened?.Invoke(this, EventArgs.Empty);
        }
    }

    private void Refresh()
    {
        bool open = IsOpen;
        _title.Text = _name;
        _arrow.Glyph = open ? "\uE70D" : "\uE76C";
        _inside.Visibility = open ? Visibility.Visible : Visibility.Collapsed;
        AutomationProperties.SetName(_toggle, _name + (open ? "，已展开" : "，已收起") + (_note.Text.Length > 0 ? "，" + _note.Text : ""));
    }

    private void ApplyBrushes()
    {
        ElementTheme theme = ThemeBrushes.ThemeOf(this);
        _line.Background = ThemeBrushes.Get("StudioDividerBrush", theme);
        _arrow.Foreground = _title.Foreground = ThemeBrushes.Get("TextFillColorSecondaryBrush", theme);
        _note.Foreground = ThemeBrushes.Get("TextFillColorTertiaryBrush", theme);
    }
}
