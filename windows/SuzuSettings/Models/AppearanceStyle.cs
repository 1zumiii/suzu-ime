namespace SuzuSettings.Models;

/// <summary>候选框的六种颜色（#RRGGBB），与 Mac 外观设置的“颜色”一节一一对应。</summary>
public sealed record AppearanceColors(
    string PanelBackground,
    string HighlightBackground,
    string Text,
    string HighlightText,
    string Label,
    string Comment)
{
    /// <summary>内置浅色。与候选框（candidate_window.cpp 的 BuiltinPalette）一致，序号与候选字同色。</summary>
    public static readonly AppearanceColors Light = new("#FCFCFD", "#E0EEFF", "#1F2937", "#0F4C9C", "#1F2937", "#6B7280");

    /// <summary>内置深色。</summary>
    public static readonly AppearanceColors Dark = new("#1E1F24", "#3B4C76", "#E2E8F0", "#F8FAFC", "#E2E8F0", "#94A3B8");
}

/// <summary>预览实际用到的全部颜色。内置配色的输入码与 AI 标志有专门的颜色，自定义配色由六种颜色推出来，算法与候选框相同。</summary>
public sealed record AppearancePalette(
    string Background,
    string Border,
    string Preedit,
    string HighlightBackground,
    string HighlightText,
    string Text,
    string Label,
    string Comment,
    string Badge)
{
    public static AppearancePalette Builtin(bool dark) => dark
        ? new("#1E1F24", "#424652", "#A5B4FC", "#3B4C76", "#F8FAFC", "#E2E8F0", "#E2E8F0", "#94A3B8", "#C084FC")
        : new("#FCFCFD", "#D2D6DC", "#374151", "#E0EEFF", "#0F4C9C", "#1F2937", "#1F2937", "#6B7280", "#6D28D9");

    public static AppearancePalette Custom(AppearanceColors c)
    {
        double bg = Luma(c.PanelBackground);
        string badge = Math.Abs(Luma(c.HighlightBackground) - bg) >= Math.Abs(Luma(c.HighlightText) - bg)
            ? c.HighlightBackground
            : c.HighlightText;
        return new(c.PanelBackground, Mix(c.PanelBackground, c.Text, 0.16), c.Text, c.HighlightBackground,
            c.HighlightText, c.Text, c.Label, c.Comment, badge);
    }

    private static (double R, double G, double B) Rgb(string hex)
    {
        if (!AppearanceHex.TryParse(hex, out uint v)) return (1, 1, 1);
        return (((v >> 16) & 0xFF) / 255.0, ((v >> 8) & 0xFF) / 255.0, (v & 0xFF) / 255.0);
    }

    private static double Luma(string hex)
    {
        var (r, g, b) = Rgb(hex);
        return 0.299 * r + 0.587 * g + 0.114 * b;
    }

    private static string Mix(string a, string b, double t)
    {
        var (ar, ag, ab) = Rgb(a);
        var (br, bg, bb) = Rgb(b);
        static int C(double x, double y, double t) => (int)Math.Round((x + (y - x) * t) * 255);
        return $"#{C(ar, br, t):X2}{C(ag, bg, t):X2}{C(ab, bb, t):X2}";
    }
}

public static class AppearanceHex
{
    /// <summary>解析 #RRGGBB。</summary>
    public static bool TryParse(string? hex, out uint rgb)
    {
        rgb = 0;
        if (hex is not { Length: 7 } || hex[0] != '#') return false;
        return uint.TryParse(hex.AsSpan(1), System.Globalization.NumberStyles.HexNumber, null, out rgb);
    }

    /// <summary>规范成大写的 #RRGGBB；不合法时返回 null。</summary>
    public static string? Normalize(string? hex) =>
        TryParse(hex, out uint v) ? $"#{v:X6}" : null;
}

/// <summary>
/// 配色预设，与 Mac 的四个预设对应。只改外观（配色、尺寸、加粗、翻页箭头），
/// 不动排列方向、每页候选数、注释开关和字体字号。
/// </summary>
public sealed record AppearancePreset(
    string Name,
    string Theme,
    AppearanceColors Colors,
    int CornerRadius,
    int ItemHeight,
    int ItemPaddingX,
    int ItemSpacing,
    int PanelPaddingX,
    int PanelPaddingY,
    bool ShowPagination,
    bool BoldHighlight = false)
{
    /// <summary>Windows 版的默认外观：跟随系统深浅色。</summary>
    public static readonly AppearancePreset SuzuDefault =
        new("Suzu 默认", "system", AppearanceColors.Light, 6, 24, 8, 6, 8, 7, true);

    private static readonly AppearanceColors MacDefaultColors =
        new("#FFFFFF", "#7E55B4", "#424242", "#FFFFFF", "#7A7A7A", "#999999");

    public static readonly AppearancePreset WeChat =
        new("微信键盘", "custom", MacDefaultColors with { HighlightBackground = "#00B175" }, 5, 24, 12, 2, 4, 2, false);

    public static readonly AppearancePreset LightMinimal =
        new("浅色极简", "custom", new("#FBFBFB", "#0A84FF", "#1D1D1F", "#FFFFFF", "#86868B", "#86868B"), 7, 25, 12, 3, 5, 3, true);

    public static readonly AppearancePreset DarkMinimal =
        new("深色极简", "custom", new("#242528", "#00B175", "#EAECEF", "#FFFFFF", "#9A9FA8", "#8E949E"), 7, 25, 12, 3, 5, 3, true);

    public static IReadOnlyList<AppearancePreset> All { get; } = new[] { SuzuDefault, WeChat, LightMinimal, DarkMinimal };
}
