using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Media;
using Windows.UI;

namespace SuzuSettings.Services;

/// <summary>
/// 主题色与卡片底色，只有深浅两套，与推理模式无关（同 Mac）：深色为 Syzygy 紫，浅色为官网钴蓝与暖纸底。
/// 卡片半透明，透出内容区的星图底纹（<see cref="Views.SyzygyBackdrop"/>）。
/// 改的是 WinUI 框架字典与 App.xaml 主题字典里已有画刷实例的颜色，控件经 ThemeResource 拿到的就是它们。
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

    // 浅色同步官网暖纸钴蓝（#4F80CF + 暖白卡片 #FFFEFB@84% + 暖米窗底 #F0EEE8），深色为紫蓝星图
    private static readonly Palette LightPalette = new()
    {
        Accent = Rgb(0x4F, 0x80, 0xCF), Hover = Rgb(0x5F, 0x8D, 0xD6), Pressed = Rgb(0x3D, 0x6C, 0xB8), OnAccent = WhiteOnAccent,
        Text1 = Rgb(0x38, 0x64, 0xAB), Text2 = Rgb(0x2D, 0x54, 0x94), Text3 = Rgb(0x4F, 0x80, 0xCF), Card = Rgb(0xFF, 0xFE, 0xFB, 0xD6), Window = Rgb(0xF0, 0xEE, 0xE8, 0xF2),
    };
    private static readonly Palette DarkPalette = new()
    {
        Accent = Rgb(0x9B, 0x7B, 0xF7), Hover = Rgb(0xA8, 0x8B, 0xF8), Pressed = Rgb(0x8D, 0x6B, 0xEF), OnAccent = WhiteOnAccent,
        Text1 = Rgb(0xB8, 0xA1, 0xFA), Text2 = Rgb(0xC9, 0xB8, 0xFB), Text3 = Rgb(0xA6, 0x8B, 0xF8), Card = Rgb(0x2B, 0x2B, 0x2B, 0xA3), Window = Rgb(0, 0, 0, 0),
    };

    private static readonly Brushes LightBrushes = new();
    private static readonly Brushes DarkBrushes = new();

    /// <summary>渐变的深色端，深色用 #613BC7，同 Mac 的 SyzygyTheme.accentDeep。</summary>
    public static Color AccentDeep(bool dark) => dark ? Rgb(0x61, 0x3B, 0xC7) : LightPalette.Pressed;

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
        LightBrushes.Set(LightPalette);
        DarkBrushes.Set(DarkPalette);
    }
}
