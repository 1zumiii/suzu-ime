using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using SuzuSettings.Services;

namespace SuzuSettings.Views;

/// <summary>
/// 一条分段按钮。Tabs 为真时是属性栏的页签，占满宽度、选中的填主题色，还可以带计数；否则是一行里的小分段。
/// 左右方向键切换。
/// </summary>
public sealed class Segments : UserControl
{
    private readonly Border _track = new() { Padding = new Thickness(1), BorderThickness = new Thickness(1), CornerRadius = new CornerRadius(5) };
    private readonly Grid _row = new() { ColumnSpacing = 2 };
    private readonly string _group = Guid.NewGuid().ToString();
    private readonly List<(RadioButton Button, TextBlock Count, Border Badge)> _items = new();
    private IReadOnlyList<string> _names = Array.Empty<string>();
    private readonly bool _tabs;
    private bool _syncing;

    public Segments() : this(false) { }

    public Segments(bool tabs)
    {
        _tabs = tabs;
        HorizontalAlignment = tabs ? HorizontalAlignment.Stretch : HorizontalAlignment.Left;
        if (tabs)
        {
            _track.Padding = new Thickness(2);
            _track.CornerRadius = new CornerRadius(7);
        }
        _track.Child = _row;
        Content = _track;
        IsTabStop = false;
        ApplyBrushes();
        ActualThemeChanged += (_, _) => ApplyBrushes();
    }

    /// <summary>用户选了第几段。</summary>
    public event Action<int>? Picked;

    public void Show(IReadOnlyList<string> names, int selected, params int[] counts)
    {
        _syncing = true;
        if (!names.SequenceEqual(_names)) Build(_names = names.ToList());
        for (int i = 0; i < _items.Count; i++)
        {
            var (button, count, badge) = _items[i];
            button.IsChecked = i == selected;
            int n = i < counts.Length ? counts[i] : 0;
            count.Text = n.ToString();
            badge.Visibility = n > 0 ? Visibility.Visible : Visibility.Collapsed;
            AutomationProperties.SetName(button, n > 0 ? $"{names[i]}，{n} 个效果" : names[i]);
        }
        _syncing = false;
    }

    private void Build(IReadOnlyList<string> names)
    {
        _items.Clear();
        _row.Children.Clear();
        _row.ColumnDefinitions.Clear();
        for (int i = 0; i < names.Count; i++)
        {
            int index = i;
            var count = new TextBlock { FontSize = 10 };
            var badge = new Border { Child = count, Padding = new Thickness(5, 0, 5, 1), CornerRadius = new CornerRadius(7), VerticalAlignment = VerticalAlignment.Center, Background = ThemeBrushes.Get("StudioSegmentBrush", ThemeBrushes.ThemeOf(this)) };
            var button = new RadioButton
            {
                GroupName = _group, Style = (Style)Application.Current.Resources[_tabs ? "StudioTabStyle" : "StudioSegmentStyle"],
                Content = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 5, HorizontalAlignment = HorizontalAlignment.Center, Children = { new TextBlock { Text = names[i], VerticalAlignment = VerticalAlignment.Center }, badge } },
            };
            button.Checked += (_, _) =>
            {
                if (!_syncing) Picked?.Invoke(index);
            };
            Grid.SetColumn(button, i);
            _row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            _row.Children.Add(button);
            _items.Add((button, count, badge));
        }
    }

    private void ApplyBrushes()
    {
        ElementTheme theme = ThemeBrushes.ThemeOf(this);
        _track.Background = ThemeBrushes.Get(_tabs ? "StudioFieldBrush" : "StudioControlBrush", theme);
        _track.BorderBrush = ThemeBrushes.Get("StudioDividerBrush", theme);
        foreach (var (_, _, badge) in _items) badge.Background = ThemeBrushes.Get("StudioSegmentBrush", theme);
    }
}
