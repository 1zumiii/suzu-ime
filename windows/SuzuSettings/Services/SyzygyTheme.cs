using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Media;
using Windows.UI;

namespace SuzuSettings.Services;

/// <summary>
/// 主题色与卡片底色。照 Mac：平时用 Suzu 的淡紫；模型页选了 Syzygy（联合推理）时换成 Syzygy 紫
/// （浅色 #734FD9、深色 #9B7BF7），卡片改成半透明，透出内容区的星图底纹（<see cref="Views.SyzygyBackdrop"/>）。
/// 画刷在启动时放进程序的主题字典，控件经 ThemeResource 拿到的就是这些实例；切换时只改颜色，界面立刻跟着变，不用重建。
/// </summary>
public static class SyzygyTheme
{
    private sealed class Palette
    {
        public Color Accent, Hover, Pressed, OnAccent, Text1, Text2, Text3, Card, Window;
    }

    private sealed class Brushes
    {
        public readonly SolidColorBrush Accent = new(), Hover = new(), Pressed = new(), OnAccent = new(),
            Text1 = new(), Text2 = new(), Text3 = new(), Card = new(), Window = new();

        public void Set(Palette p)
        {
            Accent.Color = p.Accent;
            Hover.Color = p.Hover;
            Pressed.Color = p.Pressed;
            OnAccent.Color = p.OnAccent;
            Text1.Color = p.Text1;
            Text2.Color = p.Text2;
            Text3.Color = p.Text3;
            Card.Color = p.Card;
            Window.Color = p.Window;
        }
    }

    private static Color Rgb(byte r, byte g, byte b, byte a = 255) => Color.FromArgb(a, r, g, b);

    private static readonly Color WhiteOnAccent = Rgb(255, 255, 255);

    // 平时：Suzu 紫配纯白字，两种外观共用主题色；卡片用 WinUI 的默认值
    private static readonly Palette NormalLight = new()
    {
        Accent = Rgb(0x7B, 0x57, 0xD8), Hover = Rgb(0x8B, 0x69, 0xE2), Pressed = Rgb(0x6D, 0x4A, 0xC6), OnAccent = WhiteOnAccent,
        Text1 = Rgb(81, 76, 151), Text2 = Rgb(69, 63, 132), Text3 = Rgb(92, 87, 163), Card = Rgb(255, 255, 255, 0xB3), Window = Rgb(0, 0, 0, 0),
    };
    private static readonly Palette NormalDark = new()
    {
        Accent = Rgb(0x88, 0x64, 0xF0), Hover = Rgb(0x96, 0x76, 0xF4), Pressed = Rgb(0x78, 0x55, 0xDF), OnAccent = WhiteOnAccent,
        Text1 = Rgb(194, 191, 245), Text2 = Rgb(210, 208, 245), Text3 = Rgb(171, 168, 234), Card = Rgb(255, 255, 255, 0x0D), Window = Rgb(0, 0, 0, 0),
    };

    // Syzygy：Mac 的 SyzygyTheme.accent，浅色和深色按钮上均用纯白字；卡片约 64% 不透明，与 Mac 的 cardSurface 一致
    private static readonly Palette SyzygyLight = new()
    {
        Accent = Rgb(0x73, 0x4F, 0xD9), Hover = Rgb(0x81, 0x61, 0xDD), Pressed = Rgb(0x67, 0x47, 0xC4), OnAccent = WhiteOnAccent,
        Text1 = Rgb(0x6A, 0x45, 0xD6), Text2 = Rgb(0x5B, 0x3A, 0xC2), Text3 = Rgb(0x7C, 0x5B, 0xDC), Card = Rgb(255, 255, 255, 0xA3), Window = Rgb(0x73, 0x4F, 0xD9, 0x12),
    };
    private static readonly Palette SyzygyDark = new()
    {
        Accent = Rgb(0x88, 0x64, 0xF0), Hover = Rgb(0x96, 0x76, 0xF4), Pressed = Rgb(0x78, 0x55, 0xDF), OnAccent = WhiteOnAccent,
        Text1 = Rgb(0xB8, 0xA1, 0xFA), Text2 = Rgb(0xC9, 0xB8, 0xFB), Text3 = Rgb(0xA6, 0x8B, 0xF8), Card = Rgb(0x2B, 0x2B, 0x2B, 0xA3), Window = Rgb(0, 0, 0, 0),
    };

    private static readonly Brushes LightBrushes = new();
    private static readonly Brushes DarkBrushes = new();

    /// <summary>Syzygy 主题是否启用。</summary>
    public static bool Active { get; private set; }

    /// <summary>启用状态变化时触发（界面线程）。</summary>
    public static event Action? Changed;

    /// <summary>启动时调用一次：把画刷放进程序的浅色、深色主题字典。</summary>
    public static void Install(ResourceDictionary appResources)
    {
        LightBrushes.Set(NormalLight);
        DarkBrushes.Set(NormalDark);
        // WinUI 原生模板中有直接取控件资源的状态，同一套色值覆盖普通、悬停和按下。
        foreach ((string theme, Brushes b) in new[] { ("Light", LightBrushes), ("Dark", DarkBrushes) })
        {
            var palette = (ResourceDictionary)appResources.ThemeDictionaries[theme];
            palette["AccentFillColorDefaultBrush"] = b.Accent;
            palette["AccentFillColorSelectedTextBackgroundBrush"] = b.Accent;
            palette["AccentFillColorSecondaryBrush"] = b.Hover;
            palette["AccentFillColorTertiaryBrush"] = b.Pressed;
            palette["TextOnAccentFillColorPrimaryBrush"] = b.OnAccent;
            palette["TextOnAccentFillColorSecondaryBrush"] = b.OnAccent;
            palette["PleromaModeSelectedBrush"] = b.Accent;
            palette["PleromaModeSelectedTextBrush"] = b.OnAccent;
            palette["ToggleSwitchFillOn"] = palette["ToggleSwitchStrokeOn"] = palette["AccentButtonBackground"] = b.Accent;
            palette["ToggleSwitchFillOnPointerOver"] = palette["ToggleSwitchStrokeOnPointerOver"] = palette["AccentButtonBackgroundPointerOver"] = b.Hover;
            palette["ToggleSwitchFillOnPressed"] = palette["ToggleSwitchStrokeOnPressed"] = palette["AccentButtonBackgroundPressed"] = b.Pressed;
            palette["ToggleSwitchKnobFillOn"] = palette["ToggleSwitchKnobFillOnPointerOver"] = palette["ToggleSwitchKnobFillOnPressed"] = b.OnAccent;
            palette["AccentButtonForeground"] = palette["AccentButtonForegroundPointerOver"] = palette["AccentButtonForegroundPressed"] = b.OnAccent;
            palette["AccentTextFillColorPrimaryBrush"] = b.Text1;
            palette["AccentTextFillColorSecondaryBrush"] = b.Text2;
            palette["AccentTextFillColorTertiaryBrush"] = b.Text3;
            palette["CardBackgroundFillColorDefaultBrush"] = b.Card;
            // 整个窗口（标题栏、侧栏、内容区）底下的一层淡紫：Syzygy 浅色下侧栏不再是一片纯白
            palette["SyzygyWindowTintBrush"] = b.Window;
        }
    }

    /// <summary>
    /// 模型页给出了当前模式（界面线程）。initial 为窗口打开后第一次读到，主窗口据此照 Mac 自动切深色。
    /// </summary>
    public static event Action<bool, bool>? ModeReported;

    public static void Report(bool syzygy, bool initial)
    {
        SetActive(syzygy);
        ModeReported?.Invoke(syzygy, initial);
    }

    /// <summary>切换 Syzygy 主题（界面线程）。</summary>
    public static void SetActive(bool active)
    {
        if (active == Active) return;
        Active = active;
        LightBrushes.Set(active ? SyzygyLight : NormalLight);
        DarkBrushes.Set(active ? SyzygyDark : NormalDark);
        Changed?.Invoke();
    }
}
