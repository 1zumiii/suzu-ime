using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Media;
using Windows.UI;

namespace SuzuSettings.Services;

/// <summary>
/// 主题色与卡片底色。照 Mac：平时用 Suzu 的淡紫；模型页选了 Syzygy（联合推理）时换成 Syzygy 紫
/// （浅色 #734FD9、深色 #9B7BF7，同 Mac 的 SyzygyTheme.accent），卡片改成半透明，透出内容区的星图底纹（<see cref="Views.SyzygyBackdrop"/>）。
/// 改的是 WinUI 框架字典与 App.xaml 主题字典里已有画刷实例的颜色，控件经 ThemeResource 拿到的就是它们；切换时只改颜色，界面立刻跟着变，不用重建。
/// </summary>
public static class SyzygyTheme
{
    private sealed class Palette
    {
        public Color Accent, Hover, Pressed, OnAccent, Text1, Text2, Text3, Card, Window;
    }

    /// <summary>
    /// 一套主题（浅色或深色）的画刷。强调色画刷取 WinUI 自己字典里的实例（XamlControlsResources）：
    /// 控件模板的键（ToggleSwitchFillOn、AccentButtonForeground…）在框架字典内部就别名到这些实例上，
    /// App 级同名覆盖或运行时往字典塞新画刷，控件都看不到，只有改这些实例的颜色才全站生效。
    /// 本程序自己的键（分段条选中色、卡片、窗口底色）取 App.xaml 主题字典里的实例。
    /// </summary>
    private sealed class Brushes
    {
        private readonly List<SolidColorBrush> _accent = new(), _hover = new(), _pressed = new(), _onAccent = new(),
            _onAccentSecondary = new(), _text1 = new(), _text2 = new(), _text3 = new();
        private SolidColorBrush _selected = new(), _selectedText = new(), _card = new(), _window = new();

        public void Bind(ResourceDictionary appTheme, ResourceDictionary appRoot, string[] frameworkThemes)
        {
            void Collect(List<SolidColorBrush> into, params string[] keys)
            {
                foreach (string key in keys) FindAll(appRoot, frameworkThemes, key, into, 0);
            }
            Collect(_accent, "AccentFillColorDefaultBrush", "AccentFillColorSelectedTextBackgroundBrush", "AccentAAFillColorDefaultBrush");
            Collect(_hover, "AccentFillColorSecondaryBrush", "AccentAAFillColorSecondaryBrush");
            Collect(_pressed, "AccentFillColorTertiaryBrush", "AccentAAFillColorTertiaryBrush");
            Collect(_onAccent, "TextOnAccentFillColorPrimaryBrush", "TextOnAccentAAFillColorPrimaryBrush");
            Collect(_onAccentSecondary, "TextOnAccentFillColorSecondaryBrush");
            Collect(_text1, "AccentTextFillColorPrimaryBrush");
            Collect(_text2, "AccentTextFillColorSecondaryBrush");
            Collect(_text3, "AccentTextFillColorTertiaryBrush");
            _selected = Take(appTheme, "PleromaModeSelectedBrush", _selected);
            _selectedText = Take(appTheme, "PleromaModeSelectedTextBrush", _selectedText);
            _card = Take(appTheme, "CardBackgroundFillColorDefaultBrush", _card);
            _window = Take(appTheme, "SyzygyWindowTintBrush", _window);
        }

        /// <summary>框架画刷是否都找到了（找不到时控件仍是系统强调色）。</summary>
        public bool Complete => _accent.Count > 0 && _onAccent.Count > 0 && _hover.Count > 0 && _pressed.Count > 0;

        // 只在合并进来的字典（XamlControlsResources 及其内部版本字典）里找，App 自己的主题字典不算
        private static void FindAll(ResourceDictionary dict, string[] themes, string key, List<SolidColorBrush> into, int depth)
        {
            if (depth > 8) return;
            if (depth > 0)
            {
                foreach (string theme in themes)
                {
                    if (dict.ThemeDictionaries.TryGetValue(theme, out object td) && td is ResourceDictionary t
                        && t.TryGetValue(key, out object v) && v is SolidColorBrush b && !into.Contains(b))
                    {
                        into.Add(b);
                    }
                }
            }
            foreach (ResourceDictionary merged in dict.MergedDictionaries) FindAll(merged, themes, key, into, depth + 1);
        }

        private static SolidColorBrush Take(ResourceDictionary d, string key, SolidColorBrush fallback)
        {
            if (d.TryGetValue(key, out object v) && v is SolidColorBrush b) return b;
            d[key] = fallback;
            return fallback;
        }

        private static void Paint(List<SolidColorBrush> brushes, Color c)
        {
            foreach (SolidColorBrush b in brushes)
            {
                b.Color = c;
                b.Opacity = 1;   // 框架的悬停、按下画刷靠 0.9/0.8 透明度区分，这里直接给了不同颜色
            }
        }

        public void Set(Palette p)
        {
            Paint(_accent, p.Accent);
            Paint(_hover, p.Hover);
            Paint(_pressed, p.Pressed);
            Paint(_onAccent, p.OnAccent);
            Paint(_onAccentSecondary, Color.FromArgb(0xE6, p.OnAccent.R, p.OnAccent.G, p.OnAccent.B));
            Paint(_text1, p.Text1);
            Paint(_text2, p.Text2);
            Paint(_text3, p.Text3);
            _selected.Color = p.Accent;
            _selectedText.Color = p.OnAccent;
            _card.Color = p.Card;
            _window.Color = p.Window;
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
        Accent = Rgb(0x9B, 0x7B, 0xF7), Hover = Rgb(0xA8, 0x8B, 0xF8), Pressed = Rgb(0x8D, 0x6B, 0xEF), OnAccent = WhiteOnAccent,
        Text1 = Rgb(0xB8, 0xA1, 0xFA), Text2 = Rgb(0xC9, 0xB8, 0xFB), Text3 = Rgb(0xA6, 0x8B, 0xF8), Card = Rgb(0x2B, 0x2B, 0x2B, 0xA3), Window = Rgb(0, 0, 0, 0),
    };

    private static readonly Brushes LightBrushes = new();
    private static readonly Brushes DarkBrushes = new();

    /// <summary>Syzygy 主题是否启用。</summary>
    public static bool Active { get; private set; }

    /// <summary>启用状态变化时触发（界面线程）。</summary>
    public static event Action? Changed;

    /// <summary>启动时调用一次：找到浅色、深色两套强调色画刷并上色。</summary>
    public static void Install(ResourceDictionary appResources)
    {
        // WinUI 的深色字典叫 Default（个别版本叫 Dark）
        foreach ((string theme, string[] fw, Brushes b) in new[]
                 {
                     ("Light", new[] { "Light" }, LightBrushes),
                     ("Dark", new[] { "Default", "Dark" }, DarkBrushes),
                 })
        {
            var palette = (ResourceDictionary)appResources.ThemeDictionaries[theme];
            // SyzygyWindowTintBrush 是整个窗口底下的一层淡紫，Syzygy 浅色下侧栏不再是一片纯白
            b.Bind(palette, appResources, fw);
            if (!b.Complete) Models.ErrorLog.Write("SyzygyTheme", new InvalidOperationException($"{theme} 主题缺少框架强调色画刷"));
        }
        LightBrushes.Set(NormalLight);
        DarkBrushes.Set(NormalDark);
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
