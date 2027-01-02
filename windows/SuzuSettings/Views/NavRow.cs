using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Windows.System;

namespace SuzuSettings.Views;

/// <summary>左侧导航的一行：图标、名称，有更新时右边一个黄点。样子在 SettingsStyles.xaml。</summary>
public sealed class NavRow : RadioButton
{
    public static readonly DependencyProperty GlyphProperty =
        DependencyProperty.Register(nameof(Glyph), typeof(string), typeof(NavRow), new PropertyMetadata(""));

    public static readonly DependencyProperty HintVisibilityProperty =
        DependencyProperty.Register(nameof(HintVisibility), typeof(Visibility), typeof(NavRow), new PropertyMetadata(Visibility.Collapsed));

    public static readonly DependencyProperty HintTextProperty =
        DependencyProperty.Register(nameof(HintText), typeof(string), typeof(NavRow), new PropertyMetadata(""));

    public string Glyph { get => (string)GetValue(GlyphProperty); set => SetValue(GlyphProperty, value); }
    public Visibility HintVisibility { get => (Visibility)GetValue(HintVisibilityProperty); set => SetValue(HintVisibilityProperty, value); }
    public string HintText { get => (string)GetValue(HintTextProperty); set => SetValue(HintTextProperty, value); }

    /// <summary>上下键只移动焦点，空格或回车才换页：单选按钮默认一按方向键就选中，路过“方寸绘境”会直接进去。</summary>
    protected override void OnKeyDown(KeyRoutedEventArgs e)
    {
        switch (e.Key)
        {
            case VirtualKey.Up or VirtualKey.Down:
                FocusManager.TryMoveFocus(e.Key == VirtualKey.Up ? FocusNavigationDirection.Previous : FocusNavigationDirection.Next,
                    new FindNextElementOptions { SearchRoot = XamlRoot.Content });
                e.Handled = true;
                break;
            case VirtualKey.Enter:
                IsChecked = true;
                e.Handled = true;
                break;
            case VirtualKey.Left or VirtualKey.Right:
                e.Handled = true;
                break;
            default:
                base.OnKeyDown(e);
                break;
        }
    }
}

/// <summary>列表里反复出现的主要按钮：平时只有描边，鼠标移到卡片上（<see cref="Lit"/>）才填满。</summary>
public sealed class CardActionButton : Button
{
    private bool _lit;

    public CardActionButton()
    {
        Style = (Style)Application.Current.Resources["CardActionStyle"];
        IsEnabledChanged += (_, _) => Update();
    }

    public bool Lit
    {
        get => _lit;
        set
        {
            _lit = value;
            Update();
        }
    }

    protected override void OnApplyTemplate()
    {
        base.OnApplyTemplate();
        Update();
    }

    private void Update() => VisualStateManager.GoToState(this, _lit && IsEnabled ? "Lit" : "Unlit", false);
}
