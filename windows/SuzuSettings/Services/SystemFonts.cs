using System.Runtime.InteropServices;

namespace SuzuSettings.Services;

/// <summary>列出系统里已安装的字体家族名（GDI 枚举，去掉竖排用的 @ 开头的名字）。</summary>
internal static class SystemFonts
{
    private const int DEFAULT_CHARSET = 1;

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct LOGFONTW
    {
        public int lfHeight, lfWidth, lfEscapement, lfOrientation, lfWeight;
        public byte lfItalic, lfUnderline, lfStrikeOut, lfCharSet, lfOutPrecision, lfClipPrecision, lfQuality, lfPitchAndFamily;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)]
        public string lfFaceName;
    }

    private delegate int EnumFontFamExProc(ref LOGFONTW lf, IntPtr tm, uint fontType, IntPtr lParam);

    [DllImport("gdi32.dll", CharSet = CharSet.Unicode)]
    private static extern int EnumFontFamiliesExW(IntPtr hdc, ref LOGFONTW lf, EnumFontFamExProc proc, IntPtr lParam, uint flags);

    [DllImport("user32.dll")]
    private static extern IntPtr GetDC(IntPtr hwnd);

    [DllImport("user32.dll")]
    private static extern int ReleaseDC(IntPtr hwnd, IntPtr hdc);

    private static IReadOnlyList<string>? _cache;

    public static IReadOnlyList<string> List()
    {
        if (_cache != null) return _cache;
        var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        IntPtr hdc = GetDC(IntPtr.Zero);
        try
        {
            var lf = new LOGFONTW { lfCharSet = DEFAULT_CHARSET, lfFaceName = "" };
            EnumFontFamExProc proc = (ref LOGFONTW f, IntPtr _, uint _, IntPtr _) =>
            {
                string name = f.lfFaceName;
                if (!string.IsNullOrEmpty(name) && name[0] != '@') names.Add(name);
                return 1;
            };
            EnumFontFamiliesExW(hdc, ref lf, proc, IntPtr.Zero, 0);
            GC.KeepAlive(proc);
        }
        catch
        {
            // 枚举失败时只留默认字体
        }
        finally
        {
            ReleaseDC(IntPtr.Zero, hdc);
        }
        _cache = names.ToList();
        return _cache;
    }
}
