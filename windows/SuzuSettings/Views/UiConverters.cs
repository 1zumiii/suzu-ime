using Microsoft.UI;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Models;
using Windows.UI;
using Windows.UI.Text;

namespace SuzuSettings.Views;

/// <summary>供 x:Bind 函数绑定使用的静态转换，把视图模型里的纯数据转成 WinUI 类型。</summary>
public static class UiConverters
{
    public static Visibility ToVisibility(bool visible) => visible ? Visibility.Visible : Visibility.Collapsed;

    public static Visibility ToCollapsedWhen(bool hidden) => hidden ? Visibility.Collapsed : Visibility.Visible;

    public static bool Not(bool value) => !value;

    /// <summary>页头右侧的按钮只在自己那页显示。</summary>
    public static Visibility OnPage(string current, string tag) => ToVisibility(current == tag);

    // 输入功能等页的字段各是一段，拼成一张卡片：首尾两段带圆角，中间的接在一起，段与段之间一条细线
    public static CornerRadius CardCorner(bool first, bool last) => new(first ? 12 : 0, first ? 12 : 0, last ? 12 : 0, last ? 12 : 0);
    public static Thickness CardEdge(bool first, bool last) => new(1, first ? 1 : 0, 1, last ? 1 : 0);
    public static Thickness RowLine(bool first) => new(0, first ? 0 : 1, 0, 0);

    /// <summary>页面标题同行的小字，前面空一格。</summary>
    public static string TitleNote(string note) => note.Length > 0 ? "  " + note : "";

    /// <summary>图片行的按钮文字：没图时“选择图片…”，有图时“更换…”（与 Mac 相同）。</summary>
    public static string PickImageText(bool hasImage) => hasImage ? "更换…" : "选择图片…";

    /// <summary>图片行的说明：没图时“未设置”，有图时显示尺寸和帧数，读不到时“已设置”。</summary>
    public static string ImageStatus(bool hasImage, string info) =>
        !hasImage ? "未设置" : info.Length > 0 ? info : "已设置";

    /// <summary>按比例分宽的列（比例条两段）。0 时给极小值，免得另一段独占时这段报错。</summary>
    public static GridLength Star(double value) => new(Math.Max(value, 0.0001), GridUnitType.Star);

    public static InfoBarSeverity ToInfoBarSeverity(FeedbackSeverity severity) => severity switch
    {
        FeedbackSeverity.Success => InfoBarSeverity.Success,
        FeedbackSeverity.Warning => InfoBarSeverity.Warning,
        FeedbackSeverity.Error => InfoBarSeverity.Error,
        _ => InfoBarSeverity.Informational,
    };

    /// <summary>实验功能卡片左侧竖条的颜色（橙色），非实验项透明。</summary>
    private static readonly SolidColorBrush ExperimentalBrush = new(Color.FromArgb(0xFF, 0xF7, 0x63, 0x0C));
    public static Brush AccentBrush(bool experimental) => experimental ? ExperimentalBrush : TransparentBrush;

    private static readonly SolidColorBrush TransparentBrush = new(Colors.Transparent);
    private static readonly Dictionary<string, SolidColorBrush> HexBrushes = new(StringComparer.OrdinalIgnoreCase);

    /// <summary>#RRGGBB 或 #RRGGBBAA 转画刷（缓存）；空串或不合法时透明。</summary>
    public static Brush HexBrush(string? hex)
    {
        if (!AppearanceHex.TryParse(hex, out _)) return TransparentBrush;
        if (!HexBrushes.TryGetValue(hex!, out SolidColorBrush? brush))
        {
            brush = new SolidColorBrush(HexColor(hex));
            HexBrushes[hex!] = brush;
        }
        return brush;
    }

    public static Color HexColor(string? hex) =>
        AppearanceHex.TryParse(hex, out uint v, out byte a)
            ? Color.FromArgb(a, (byte)(v >> 16), (byte)(v >> 8), (byte)v)
            : Colors.Transparent;

    /// <summary>不透明时写成 #RRGGBB，带透明度时写成 #RRGGBBAA（与外观文件相同）。</summary>
    public static string ColorToHex(Color c) =>
        c.A == 255 ? $"#{c.R:X2}{c.G:X2}{c.B:X2}" : $"#{c.R:X2}{c.G:X2}{c.B:X2}{c.A:X2}";

    /// <summary>空串用默认字体，与候选框一致：安装目录 share\fonts 里内置的霞鹜新晰黑，没有这个文件时用微软雅黑 UI。</summary>
    public static FontFamily Font(string? family) =>
        new(string.IsNullOrWhiteSpace(family) ? DefaultFontSource : family);

    // 设置程序在 <安装目录>\settings\，内置字体在 <安装目录>\share\fonts\。
    private static readonly string DefaultFontSource = ResolveDefaultFont();

    private static string ResolveDefaultFont()
    {
        try
        {
            string path = System.IO.Path.GetFullPath(System.IO.Path.Combine(
                AppContext.BaseDirectory, "..", "share", "fonts", "LXGWNeoXiHei.ttf"));
            if (System.IO.File.Exists(path))
                return new Uri(path).AbsoluteUri + "#LXGW Neo XiHei";
        }
        catch (Exception) { }
        return "Microsoft YaHei UI";
    }

    public static FontWeight Weight(bool bold) =>
        bold ? Microsoft.UI.Text.FontWeights.Bold : Microsoft.UI.Text.FontWeights.Normal;

    /// <summary>字重数值（100～900）转 FontWeight。</summary>
    public static FontWeight Weight(int weight) => new() { Weight = (ushort)Math.Clamp(weight, 1, 999) };

    public static Brush PleromaStatusForeground(bool success) =>
        Resource(success ? "SystemFillColorSuccessBrush" : "TextFillColorSecondaryBrush");

    public static double DotOpacity(bool on) => on ? 1 : 0.4;

    /// <summary>行内提示的文字颜色：出错时红色，其余次要文字色。</summary>
    public static Brush MessageForeground(bool error) =>
        Resource(error ? "SystemFillColorCriticalBrush" : "TextFillColorSecondaryBrush");

    /// <summary>输入工具状态胶囊文字与配色，与快捷键胶囊保持同一视觉语言。</summary>
    public static string ToolStatusText(bool on) => on ? "已启用" : "已关闭";
    public static double ToolContentOpacity(bool on) => on ? 1.0 : 0.5;
    public static Brush ToolStatusBackground(bool on) =>
        Resource(on ? "WorkshopPurpleSoftBrush" : "WorkshopNeutralChipBrush");
    public static Brush ToolStatusBorder(bool on) =>
        Resource(on ? "WorkshopPurpleStrongBrush" : "CardStrokeColorDefaultBrush");
    public static Brush ToolStatusForeground(bool on) =>
        Resource(on ? "WorkshopPurpleBrush" : "TextFillColorSecondaryBrush");
    public static Brush ToolStatusDotBrush(bool on) =>
        Resource(on ? "WorkshopPurpleBrush" : "TextFillColorTertiaryBrush");

    /// <summary>快捷键录制胶囊：平时微底主题色，录制中强调色高亮。</summary>
    public static Brush KeyButtonBackground(bool recording) =>
        Resource(recording ? "PleromaModeSelectedBrush" : "WorkshopPurpleSoftBrush");
    public static Brush KeyButtonForeground(bool recording) =>
        Resource(recording ? "PleromaModeSelectedTextBrush" : "WorkshopPurpleBrush");
    public static Brush KeyButtonBorder(bool recording) =>
        Resource(recording ? "PleromaModeSelectedBrush" : "WorkshopPurpleStrongBrush");

    private static Brush Resource(string key) => SuzuSettings.Services.ThemeBrushes.Get(key);
}
