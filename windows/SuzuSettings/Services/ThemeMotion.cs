using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>
/// 外观里有没有动态元素（Mac ThemeMotion）：背景滚动，或背景、挂件、边框任一图片是多帧动图。画廊卡片据此标“动态”。
/// 只读文件头判断帧数，不解码像素：GIF 数图像块，APNG 看 acTL 帧数，WebP 看 VP8X 的动画标志。
/// </summary>
public static class ThemeMotion
{
    public static bool IsAnimated(AppearanceSettings s, Func<string, string> imagePath)
    {
        Dictionary<string, object> f = AppearanceFormat.ToFlat(s);
        if (f.GetValueOrDefault("decorations_enabled") is not true) return false;
        string background = (string)f["background_image"];
        if (f.GetValueOrDefault("background_scroll") is true && background.Length > 0) return true;
        var names = new List<string> { background, (string)f["widget_image"], (string)f["frame_image"] };
        names.AddRange(AppearanceSchema.Pieces.Select(p => (string)f["frame_piece_" + p.Key]));
        foreach (string name in names)
        {
            if (name.Length == 0) continue;
            string path = imagePath(name);
            if (path.Length == 0) continue;
            try
            {
                if (File.Exists(path) && IsMultiFrame(File.ReadAllBytes(path))) return true;
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
            }
        }
        return false;
    }

    /// <summary>按文件头判断是不是多帧动图。认不出的格式当作静态图。</summary>
    public static bool IsMultiFrame(ReadOnlySpan<byte> b)
    {
        if (b.Length >= 8 && b[0] == 0x89 && b[1] == (byte)'P' && b[2] == (byte)'N' && b[3] == (byte)'G') return PngFrames(b) > 1;
        if (b.Length >= 6 && b[0] == (byte)'G' && b[1] == (byte)'I' && b[2] == (byte)'F') return GifFrames(b) > 1;
        if (b.Length >= 21 && b[0] == (byte)'R' && b[1] == (byte)'I' && b[2] == (byte)'F' && b[3] == (byte)'F' &&
            b[8] == (byte)'W' && b[9] == (byte)'E' && b[10] == (byte)'B' && b[11] == (byte)'P' &&
            b[12] == (byte)'V' && b[13] == (byte)'P' && b[14] == (byte)'8' && b[15] == (byte)'X')
        {
            return (b[20] & 0x02) != 0;   // VP8X 标志位：动画
        }
        return false;
    }

    /// <summary>APNG：IDAT 之前的 acTL 块给出帧数；没有 acTL 是普通 PNG，算一帧。</summary>
    private static int PngFrames(ReadOnlySpan<byte> b)
    {
        int pos = 8;
        while (pos + 8 <= b.Length)
        {
            uint len = (uint)(b[pos] << 24 | b[pos + 1] << 16 | b[pos + 2] << 8 | b[pos + 3]);
            ReadOnlySpan<byte> type = b.Slice(pos + 4, 4);
            if (type.SequenceEqual("acTL"u8) && len >= 8 && pos + 12 <= b.Length)
            {
                return (int)Math.Min(int.MaxValue, (uint)(b[pos + 8] << 24 | b[pos + 9] << 16 | b[pos + 10] << 8 | b[pos + 11]));
            }
            if (type.SequenceEqual("IDAT"u8) || type.SequenceEqual("IEND"u8)) return 1;
            long next = (long)pos + 12 + len;
            if (next > b.Length) break;
            pos = (int)next;
        }
        return 1;
    }

    /// <summary>GIF：跳过各扩展块与图像数据，数图像描述符（0x2C），数到两帧即停。</summary>
    private static int GifFrames(ReadOnlySpan<byte> b)
    {
        if (b.Length < 13) return 0;
        int pos = 13;
        if ((b[10] & 0x80) != 0) pos += 3 * (1 << ((b[10] & 0x07) + 1));   // 全局颜色表
        int frames = 0;
        while (pos < b.Length)
        {
            byte tag = b[pos];
            if (tag == 0x3B) break;   // 结尾
            if (tag == 0x21)
            {
                pos += 2;
                if (!SkipSubBlocks(b, ref pos)) break;
            }
            else if (tag == 0x2C)
            {
                if (++frames >= 2) return frames;
                if (pos + 10 > b.Length) break;
                byte packed = b[pos + 9];
                pos += 10;
                if ((packed & 0x80) != 0) pos += 3 * (1 << ((packed & 0x07) + 1));   // 局部颜色表
                pos += 1;   // LZW 最小码长
                if (!SkipSubBlocks(b, ref pos)) break;
            }
            else
            {
                break;
            }
        }
        return frames;
    }

    private static bool SkipSubBlocks(ReadOnlySpan<byte> b, ref int pos)
    {
        while (pos < b.Length)
        {
            int size = b[pos];
            pos += 1;
            if (size == 0) return true;
            pos += size;
        }
        return false;
    }
}
