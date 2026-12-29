namespace SuzuSettings.Services;

/// <summary>
/// 画廊卡片里一张候选框图怎么摆。各主题的候选文字一样大，候选框居中；光环、挂件等向外伸的部分不影响大小，
/// 伸得太远放不下时才整体缩小。尺寸都是界面单位，Box 是候选框，Solid 还包括伸出去的装置，光影不算。
/// </summary>
public sealed record CardFrame(double Width, double Height, CardRect Box, CardRect Solid)
{
    /// <summary>卡片里候选文字的大小。</summary>
    public const double TextSize = 16;
    private const double Gap = 6;

    /// <summary>图按几倍画，候选文字才是 TextSize。</summary>
    public static double Zoom(double fontSize) => TextSize / Math.Clamp(fontSize, 12, 24);

    public (double Scale, double Left, double Top) Place(double width, double height)
    {
        double scale = Math.Min(1, Math.Min(Math.Max(1, width - Gap * 2) / Solid.W, Math.Max(1, height - Gap * 2) / Solid.H));
        return (scale, Along(width, Box.X + Box.W / 2, Solid.X, Solid.W), Along(height, Box.Y + Box.H / 2, Solid.Y, Solid.H));

        // 候选框居中；装置会被边缘挡住时挪开一点
        double Along(double room, double center, double start, double length)
        {
            double at = room / 2 - center * scale;
            double least = Gap - start * scale, most = room - Gap - (start + length) * scale;
            return least > most ? (least + most) / 2 : Math.Clamp(at, least, most);
        }
    }
}

public readonly record struct CardRect(double X, double Y, double W, double H);
