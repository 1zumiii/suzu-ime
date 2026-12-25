using System.Runtime.InteropServices;

namespace SuzuSettings.Services.ThemeKit;

/// <summary>一块可以直接写像素的画布，不透明，坐标 y 向下，单位像素。</summary>
public sealed class PixelBoard
{
    public int Width { get; }
    public int Height { get; }
    /// <summary>BGRA。</summary>
    public byte[] Pixels { get; }

    public PixelBoard(int width, int height, (byte R, byte G, byte B) color)
    {
        (Width, Height) = (Math.Max(1, width), Math.Max(1, height));
        Pixels = new byte[Width * Height * 4];
        MemoryMarshal.Cast<byte, uint>(Pixels.AsSpan()).Fill(0xFF000000u | (uint)color.R << 16 | (uint)color.G << 8 | color.B);
    }

    /// <summary>叠上一张预乘的图。泛光的颜色比不透明度大，只加亮不遮挡。</summary>
    public void Blend(byte[] src, int width, int height, int x, int y)
    {
        int x0 = Math.Max(0, -x), x1 = Math.Min(width, Width - x), y1 = Math.Min(height, Height - y);
        for (int j = Math.Max(0, -y); j < y1; ++j)
        {
            for (int i = x0; i < x1; ++i)
            {
                int s = (j * width + i) * 4, d = ((y + j) * Width + x + i) * 4, keep = 255 - src[s + 3];
                for (int k = 0; k < 3; ++k) Pixels[d + k] = (byte)Math.Min(255, src[s + k] + (Pixels[d + k] * keep + 127) / 255);
            }
        }
    }

    public void Blend(PixelBoard other, int x, int y) => Blend(other.Pixels, other.Width, other.Height, x, y);

    /// <summary>相对亮度，0–1。</summary>
    public double Luminance(int x, int y)
    {
        if (x < 0 || y < 0 || x >= Width || y >= Height) return 0;
        static double Linear(byte v) { double c = v / 255.0; return c <= 0.04045 ? c / 12.92 : Math.Pow((c + 0.055) / 1.055, 2.4); }
        int at = (y * Width + x) * 4;
        return 0.2126 * Linear(Pixels[at + 2]) + 0.7152 * Linear(Pixels[at + 1]) + 0.0722 * Linear(Pixels[at]);
    }

    /// <summary>缩到 width 宽，每个像素取原来那一块的平均。</summary>
    public PixelBoard Fit(int width)
    {
        if (Width <= width) return this;
        int height = Math.Max(1, (int)((long)Height * width / Width));
        var small = new PixelBoard(width, height, default);
        for (int y = 0; y < height; ++y)
        {
            int y0 = (int)((long)y * Height / height), y1 = Math.Max(y0 + 1, (int)((long)(y + 1) * Height / height));
            for (int x = 0; x < width; ++x)
            {
                int x0 = (int)((long)x * Width / width), x1 = Math.Max(x0 + 1, (int)((long)(x + 1) * Width / width)), n = (x1 - x0) * (y1 - y0);
                int b = 0, g = 0, r = 0;
                for (int j = y0; j < y1; ++j)
                {
                    for (int i = x0, at = (j * Width + x0) * 4; i < x1; ++i, at += 4) { b += Pixels[at]; g += Pixels[at + 1]; r += Pixels[at + 2]; }
                }
                int d = (y * width + x) * 4;
                (small.Pixels[d], small.Pixels[d + 1], small.Pixels[d + 2]) = ((byte)(b / n), (byte)(g / n), (byte)(r / n));
            }
        }
        return small;
    }

    // ---------------------------------------------------------------- 写字

    [StructLayout(LayoutKind.Sequential)]
    private struct BitmapInfo { public int Size, Width, Height; public short Planes, Bits; public int Compression, ImageSize, Xppm, Yppm, Used, Important; }
    [StructLayout(LayoutKind.Sequential)]
    private struct Rect { public int Left, Top, Right, Bottom; }

    [DllImport("gdi32.dll")] private static extern IntPtr CreateCompatibleDC(IntPtr dc);
    [DllImport("gdi32.dll")] private static extern bool DeleteDC(IntPtr dc);
    [DllImport("gdi32.dll")] private static extern IntPtr CreateDIBSection(IntPtr dc, ref BitmapInfo info, uint usage, out IntPtr bits, IntPtr section, uint offset);
    [DllImport("gdi32.dll")] private static extern IntPtr SelectObject(IntPtr dc, IntPtr o);
    [DllImport("gdi32.dll")] private static extern bool DeleteObject(IntPtr o);
    [DllImport("gdi32.dll")] private static extern uint SetTextColor(IntPtr dc, uint color);
    [DllImport("gdi32.dll")] private static extern int SetBkMode(IntPtr dc, int mode);
    [DllImport("gdi32.dll", CharSet = CharSet.Unicode)]
    private static extern IntPtr CreateFontW(int height, int width, int escapement, int orientation, int weight, uint italic, uint underline, uint strike,
        uint charset, uint outPrecision, uint clipPrecision, uint quality, uint pitch, string face);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern int DrawTextW(IntPtr dc, string text, int length, ref Rect rect, uint format);

    /// <summary>图上的说明文字，浅灰色。</summary>
    public void Write(string text, int x, int y, int size)
    {
        int w = Width - x, h = size * 3 / 2;
        if (w <= 0) return;
        var info = new BitmapInfo { Size = 40, Width = w, Height = -h, Planes = 1, Bits = 32 };
        IntPtr dc = CreateCompatibleDC(IntPtr.Zero), bitmap = CreateDIBSection(dc, ref info, 0, out IntPtr bits, IntPtr.Zero, 0);
        IntPtr font = CreateFontW(-size, 0, 0, 0, 500, 0, 0, 0, 1, 0, 0, 4 /* 灰度抗锯齿 */, 0, "Microsoft YaHei UI");
        IntPtr oldBitmap = SelectObject(dc, bitmap), oldFont = SelectObject(dc, font);
        try
        {
            if (bits == IntPtr.Zero) return;
            SetTextColor(dc, 0xFFFFFF);
            SetBkMode(dc, 1);
            var rect = new Rect { Right = w, Bottom = h };
            DrawTextW(dc, text, -1, ref rect, 0x920 /* 单行、不管前缀符号、不裁剪 */);
            var mask = new byte[w * h * 4];
            Marshal.Copy(bits, mask, 0, mask.Length);
            for (int i = 0; i < mask.Length; i += 4)
            {
                byte a = mask[i + 1], c = (byte)(a * 235 / 255);
                (mask[i], mask[i + 1], mask[i + 2], mask[i + 3]) = (c, c, c, a);
            }
            Blend(mask, w, h, x, y);
        }
        finally
        {
            SelectObject(dc, oldFont);
            SelectObject(dc, oldBitmap);
            DeleteObject(font);
            DeleteObject(bitmap);
            DeleteDC(dc);
        }
    }
}
