using System.Runtime.InteropServices;
using System.Text;
using SuzuSettings.Models;

namespace SuzuSettings.Services.ThemeKit;

/// <summary>画好的一帧：预乘 BGRA，候选框在图里的位置，和模型等伸到框外多远（左、上、右、下）。</summary>
public sealed record ThemeFrame(int Width, int Height, int X, int Y, int PanelWidth, int PanelHeight, byte[] Pixels,
    bool Animated, bool Clipped, IReadOnlyList<int> Reach, IReadOnlyList<ThemeRegion> Regions);

/// <summary>图里的一处文字或底板，Kind 见 suzu::render::HitKind。</summary>
public readonly record struct ThemeRegion(int Kind, double X, double Y, double W, double H)
{
    public const int Text = 3, SelectedText = 4, Label = 5, Marker = 10;
}

/// <summary>主题工具用的渲染，和候选窗同一套引擎。时间由调用方给，同样的输入每次画出来都一样。只能一直在同一个线程上用。</summary>
public static class ThemeEngine
{
    [StructLayout(LayoutKind.Sequential)]
    private struct Sample
    {
        public uint StructSize;
        public int Count;
        public IntPtr Words, Preedit;
        public int Highlighted, Restart;
        public double Seconds;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 4)] public int[] Reach;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct Result
    {
        public uint StructSize;
        public int FullW, FullH, PanelX, PanelY, PanelW, PanelH;
        public IntPtr Pixels;
        public uint Size, Flags;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct Region { public int Kind; public float X, Y, W, H; }

    private const string Dll = "SuzuControl.dll";

    [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
    private static extern int suzu_win_control_render_sample([MarshalAs(UnmanagedType.LPUTF8Str)] string appearance,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string userDir, uint dpi, ref Sample sample, ref Result result);
    [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
    private static extern int suzu_win_control_check_scene([MarshalAs(UnmanagedType.LPUTF8Str)] string json,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string userDir, byte[] error, int capacity);
    [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
    private static extern void suzu_win_control_set_scene_draft([MarshalAs(UnmanagedType.LPUTF8Str)] string id, [MarshalAs(UnmanagedType.LPUTF8Str)] string json);
    [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
    private static extern int suzu_win_control_preview_regions([Out] Region[]? regions, int capacity);
    [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
    private static extern void suzu_win_control_free_bytes(IntPtr bytes);
    [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
    private static extern void suzu_win_control_release_preview();
    [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
    private static extern void suzu_win_control_own_preview_cache();
    [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
    private static extern void suzu_win_control_preview_hold_state(int partKind, int partIndex, int state);
    [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
    private static extern void suzu_win_control_preview_play(int cue);
    [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
    private static extern int suzu_win_control_check_model(byte[] data, int size, byte[] error, int capacity);

    /// <summary>之后画的都让这个部件停在这个状态，-1 放开。</summary>
    public static void Hold(ScenePartId part, int state) =>
        suzu_win_control_preview_hold_state(part.Kind.HoldKind(), part.Index, state);

    public static void Play(int cue) => suzu_win_control_preview_play(cue);

    /// <summary>引擎能用这个 .glb 时返回 null，否则是原因（英文，见 SceneModels.Explain）。</summary>
    public static string? CheckModel(byte[] bytes)
    {
        var error = new byte[256];
        return suzu_win_control_check_model(bytes, bytes.Length, error, error.Length) == 0 ? null
            : Encoding.UTF8.GetString(error, 0, Math.Max(0, Array.IndexOf(error, (byte)0)));
    }

    /// <summary>引擎能用这份场景时返回 null，否则说明在哪一项。</summary>
    public static string? Check(string scene, string folder)
    {
        var error = new byte[512];
        return suzu_win_control_check_scene(scene, folder, error, error.Length) == 0 ? null
            : Encoding.UTF8.GetString(error, 0, Array.IndexOf(error, (byte)0));
    }

    /// <summary>restart 为 false 时，选中的候选和上一帧不同就接着做换选动画。</summary>
    public static ThemeFrame Draw(AppearanceSettings look, SceneDocument scene, string folder, uint dpi,
        IReadOnlyList<string> words, int selected, string preedit, double seconds, bool restart)
    {
        suzu_win_control_set_scene_draft(scene.Id, scene.Text);   // 直接给内容，不等引擎发现文件变了
        return Render(AppearanceFormat.Serialize(look), folder, dpi, words, selected, preedit, seconds, restart);
    }

    /// <summary>同上，场景从 folder 里读，正在编辑的草稿照旧有效。</summary>
    internal static ThemeFrame Render(string look, string folder, uint dpi,
        IReadOnlyList<string> words, int selected, string preedit, double seconds, bool restart)
    {
        IntPtr[] texts = words.Select(Marshal.StringToCoTaskMemUTF8).ToArray();
        IntPtr pinyin = Marshal.StringToCoTaskMemUTF8(preedit);
        GCHandle list = GCHandle.Alloc(texts, GCHandleType.Pinned);
        var result = new Result { StructSize = (uint)Marshal.SizeOf<Result>() };
        try
        {
            var sample = new Sample
            {
                StructSize = (uint)Marshal.SizeOf<Sample>(), Count = texts.Length, Words = list.AddrOfPinnedObject(), Preedit = pinyin,
                Highlighted = selected, Restart = restart ? 1 : 0, Seconds = seconds, Reach = new int[4],
            };
            if (suzu_win_control_render_sample(look, folder, dpi, ref sample, ref result) != 0 || (result.Flags & 2) != 0)
                throw new ThemeFailure("这一帧画不出来");
            var pixels = new byte[result.Size];
            Marshal.Copy(result.Pixels, pixels, 0, pixels.Length);
            var regions = new Region[suzu_win_control_preview_regions(null, 0)];
            suzu_win_control_preview_regions(regions, regions.Length);
            return new(result.FullW, result.FullH, result.PanelX, result.PanelY, result.PanelW, result.PanelH, pixels,
                (result.Flags & 1) != 0, (result.Flags & 4) != 0, sample.Reach, regions.Select(r => new ThemeRegion(r.Kind, r.X, r.Y, r.W, r.H)).ToList());
        }
        finally
        {
            if (result.Pixels != IntPtr.Zero) suzu_win_control_free_bytes(result.Pixels);
            list.Free();
            Marshal.FreeCoTaskMem(pinyin);
            foreach (IntPtr t in texts) Marshal.FreeCoTaskMem(t);
        }
    }

    /// <summary>用过的线程结束前必须调用。</summary>
    public static void Release()
    {
        suzu_win_control_set_scene_draft("", "");
        suzu_win_control_release_preview();
    }

    /// <summary>这个线程单独缓存自己的场景，画第一张之前调用。几个线程同时画不同的场景时用。</summary>
    internal static void UseOwnCache() => suzu_win_control_own_preview_cache();
}

/// <summary>做不了的操作，原因给 AI 或用户看。</summary>
public sealed class ThemeFailure(string message) : Exception(message);
