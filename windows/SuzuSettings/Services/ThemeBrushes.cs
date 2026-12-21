using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Media;

namespace SuzuSettings.Services;

/// <summary>
/// 代码里按键名取主题资源。<c>Application.Current.Resources[key]</c> 只按程序启动时的系统主题解析，
/// 左下角切到与系统相反的外观后，用它拼出来的对话框会拿到另一套颜色（浅色对话框里出现深色主题的白字）。
/// 这里按控件实际的主题去各级 ThemeDictionaries 里找，找不到再退回普通查找。
/// </summary>
public static class ThemeBrushes
{
    /// <summary>窗口当前实际显示的外观，由主窗口在启动和切换时更新。</summary>
    public static ElementTheme Current { get; set; } = ElementTheme.Default;

    /// <summary>
    /// 控件实际显示的深浅色。还没加载（页面 OnNavigatedTo、控件构造时）的控件，ActualTheme 取的是系统主题，
    /// 可能与设置程序里选的相反（系统深色、程序选浅色）：按它建出来的卡片要等挂进窗口触发 ActualThemeChanged 才重画，
    /// 中间先显示一帧反色（浅色下切到画廊页闪一下）。还没加载时改按窗口当前外观算。
    /// </summary>
    public static ElementTheme ThemeOf(FrameworkElement element) =>
        element.IsLoaded || Current == ElementTheme.Default ? element.ActualTheme : Current;

    public static bool IsDark(FrameworkElement element) => ThemeOf(element) == ElementTheme.Dark;

    /// <summary>按窗口当前外观取画刷。</summary>
    public static Brush Get(string key) => Get(key, Current);

    public static Brush Get(string key, ElementTheme theme) => (Brush)Lookup(key, theme);

    public static Windows.UI.Color Color(string key, ElementTheme theme) => (Windows.UI.Color)Lookup(key, theme);

    public static object Lookup(string key, ElementTheme theme)
    {
        ResourceDictionary app = Application.Current.Resources;
        if (theme != ElementTheme.Default)
        {
            // WinUI 的深色字典有的叫 Dark，有的叫 Default
            string[] names = theme == ElementTheme.Dark ? new[] { "Dark", "Default" } : new[] { "Light" };
            foreach (string name in names)
            {
                if (Find(app, name, key, 0) is { } v) return v;
            }
        }
        return app[key];
    }

    private static object? Find(ResourceDictionary dict, string themeName, string key, int depth)
    {
        if (depth > 8) return null;
        if (dict.ThemeDictionaries.TryGetValue(themeName, out object td) && td is ResourceDictionary theme
            && theme.TryGetValue(key, out object v))
        {
            return v;
        }
        // 后合并的字典优先，与 XAML 的查找顺序一致
        for (int i = dict.MergedDictionaries.Count - 1; i >= 0; i--)
        {
            if (Find(dict.MergedDictionaries[i], themeName, key, depth + 1) is { } found) return found;
        }
        return null;
    }
}
