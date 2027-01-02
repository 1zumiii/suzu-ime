using System.Text.Json;
using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>绘境各区实际的大小，单位 DIP。Outliner 为 0 时不显示大纲；Side 为假时属性栏排在画布下面；Drawer 不含标签栏。</summary>
public readonly record struct StudioPanes(double Outliner, bool Side, double Inspector, double Drawer);

/// <summary>
/// 绘境各区的宽高、抽屉开合和画布底色，记在 %LOCALAPPDATA%\Suzu\state\studio_layout.json，下次打开照旧。
/// 收起的规则与 Mac 的 AppearanceView.swift 一致，两侧栏的边距更大，默认也更宽。
/// </summary>
public sealed class StudioLayout
{
    public const double DefaultOutliner = 244, MinOutliner = 190, MaxOutliner = 300;
    public const double DefaultInspector = 344, MinInspector = 290, MaxInspector = 460;
    public const double DefaultDrawer = 216, MinDrawer = 150, MaxDrawer = 380, DrawerBar = 31;
    private const double MinStageWidth = 340, MinStageHeight = 200;

    public double Outliner { get; set; } = DefaultOutliner;
    public double Inspector { get; set; } = DefaultInspector;
    public double Drawer { get; set; } = DefaultDrawer;
    public bool DrawerOpen { get; set; }

    /// <summary>抽屉开着哪一页：states、motion、library。</summary>
    public string DrawerTab { get; set; } = "states";

    /// <summary>画布底色：0 跟随系统，1 浅色，2 深色。</summary>
    public int Backdrop { get; set; } = 2;

    /// <summary>画布上的选中框和坐标轴；灯光标记不管选中什么都显示。</summary>
    public bool ShowGuides { get; set; } = true;
    public bool PinLights { get; set; }

    /// <summary>属性栏里展开的“高级”，和收起的卡片（前面带“-”）。</summary>
    public HashSet<string> Groups { get; set; } = new();

    private string _path = "";

    private static readonly Lazy<StudioLayout> Loaded = new(() => Load());
    public static StudioLayout Shared => Loaded.Value;

    /// <summary>想要的大小放不下时先让画布，窗口变大后再恢复，所以不改记住的值。</summary>
    public StudioPanes Arrange(double width, double height)
    {
        double outliner = width >= MinOutliner + MinStageWidth + MinInspector
            ? Fit(Outliner, MinOutliner, Math.Min(MaxOutliner, width - MinStageWidth - MinInspector)) : 0;
        bool side = width - outliner >= MinInspector + MinStageWidth;
        double inspector = side ? Fit(Inspector, MinInspector, Math.Min(MaxInspector, width - outliner - MinStageWidth)) : width;
        double drawer = DrawerOpen ? Fit(Drawer, MinDrawer, Math.Min(MaxDrawer, height - MinStageHeight - DrawerBar)) : 0;
        return new(outliner, side, inspector, drawer);
    }

    /// <summary>上限比下限还小时取下限。</summary>
    private static double Fit(double value, double least, double most) => Math.Clamp(double.IsFinite(value) ? value : least, least, Math.Max(least, most));

    public static StudioLayout Load(string? stateDir = null)
    {
        stateDir ??= Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Suzu", "state");
        string path = Path.Combine(stateDir, "studio_layout.json");
        StudioLayout? layout = null;
        try
        {
            if (File.Exists(path)) layout = JsonSerializer.Deserialize<StudioLayout>(File.ReadAllText(path));
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or JsonException)
        {
            ErrorLog.Write(nameof(StudioLayout), ex);
        }
        layout ??= new();
        layout.Groups ??= new();
        // 早先的默认宽度也会写进文件，没拖过的跟着换成新的
        if (layout.Outliner == 224) layout.Outliner = DefaultOutliner;
        if (layout.Inspector == 328) layout.Inspector = DefaultInspector;
        layout._path = path;
        return layout;
    }

    public void Save()
    {
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(_path)!);
            File.WriteAllText(_path, JsonSerializer.Serialize(this));
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            ErrorLog.Write(nameof(StudioLayout), ex);
        }
    }
}
