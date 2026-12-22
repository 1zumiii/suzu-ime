using System.Runtime.InteropServices;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Services;

/// <summary>原生候选框同源预览结果（预乘 BGRA 像素与面板几何）。</summary>
public sealed record NativePreviewFrame(
    int FullWidth,
    int FullHeight,
    int PanelX,
    int PanelY,
    int PanelWidth,
    int PanelHeight,
    byte[] PbgraPixels,
    bool Animated,
    bool SceneFailed,
    IReadOnlyList<CanvasRegion> Regions);

/// <summary>
/// 调用同目录 SuzuControl.dll 中的 suzu_win_control_render_preview，
/// 直接复用与 SuzuServer 完全相同的 Suzu Render Core + Direct2D/DirectWrite + CandidateSkin 渲染管线。
/// 缺失 DLL 时 <see cref="IsAvailable"/> 为 false，画布只显示提示。
/// </summary>
public static class NativePreviewRenderer
{
    private const int SuzuControlOk = 0;

    [StructLayout(LayoutKind.Sequential)]
    private struct NativePreviewResult
    {
        public uint StructSize;
        public int FullW;
        public int FullH;
        public int PanelX;
        public int PanelY;
        public int PanelW;
        public int PanelH;
        public nint PbgraPixels;
        public uint PbgraSize;
        public uint Flags;
    }

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate int RenderPreviewFn(
        [MarshalAs(UnmanagedType.LPUTF8Str)] string appearanceJsonUtf8,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string? userDirUtf8,
        uint dpi,
        byte systemDark,
        int pageSize,
        ref NativePreviewResult outResult);

    [StructLayout(LayoutKind.Sequential)]
    private struct NativePreviewRegion
    {
        public int Kind;
        public float X;
        public float Y;
        public float W;
        public float H;
    }

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate int PreviewRegionsFn([Out] NativePreviewRegion[]? regions, int capacity);

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate void FreeBytesFn(nint buf);

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate void ReleasePreviewFn();

    private static readonly Lazy<(RenderPreviewFn? Render, FreeBytesFn? Free, ReleasePreviewFn? Release, PreviewRegionsFn? Regions)> NativeApi = new(LoadNative);

    public static bool IsAvailable => NativeApi.Value.Render is not null && NativeApi.Value.Free is not null;

    public static void Release()
    {
        try { NativeApi.Value.Release?.Invoke(); } catch { }
    }

    public static bool TryRender(
        string appearanceJson,
        string? userDir,
        uint dpi,
        bool systemDark,
        int pageSize,
        out NativePreviewFrame? frame)
    {
        frame = null;
        var (render, free, _, regions) = NativeApi.Value;
        if (render is null || free is null || string.IsNullOrWhiteSpace(appearanceJson))
            return false;

        var res = new NativePreviewResult
        {
            StructSize = (uint)Marshal.SizeOf<NativePreviewResult>(),
        };

        try
        {
            int status = render(appearanceJson, userDir, dpi, systemDark ? (byte)1 : (byte)0, pageSize, ref res);
            if (status != SuzuControlOk || res.PbgraPixels == nint.Zero || res.PbgraSize == 0 ||
                res.FullW <= 0 || res.FullH <= 0)
            {
                return false;
            }

            byte[] pixels = new byte[res.PbgraSize];
            Marshal.Copy(res.PbgraPixels, pixels, 0, (int)res.PbgraSize);
            frame = new NativePreviewFrame(
                res.FullW, res.FullH, res.PanelX, res.PanelY, res.PanelW, res.PanelH, pixels,
                (res.Flags & 1) != 0, (res.Flags & 2) != 0, ReadRegions(regions));
            return true;
        }
        catch
        {
            return false;
        }
        finally
        {
            if (res.PbgraPixels != nint.Zero)
            {
                free(res.PbgraPixels);
            }
        }
    }

    /// <summary>刚画好的这张图里可点选的元素，后面的在上面。</summary>
    private static IReadOnlyList<CanvasRegion> ReadRegions(PreviewRegionsFn? read)
    {
        int count = read?.Invoke(null, 0) ?? 0;
        if (count <= 0) return Array.Empty<CanvasRegion>();
        var raw = new NativePreviewRegion[count];
        count = Math.Min(count, read!(raw, count));
        var list = new List<CanvasRegion>(count);
        for (int i = 0; i < count; i++)
        {
            if (CanvasHit.FromNative(raw[i].Kind) is { } element) list.Add(new(element, raw[i].X, raw[i].Y, raw[i].W, raw[i].H));
        }
        return list;
    }

    private static (RenderPreviewFn?, FreeBytesFn?, ReleasePreviewFn?, PreviewRegionsFn?) LoadNative()
    {
        string[] candidates =
        {
            Path.Combine(AppContext.BaseDirectory, "SuzuControl.dll"),
            Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "..", "SuzuControl.dll")),
            "SuzuControl.dll",
        };
        foreach (string path in candidates)
        {
            if (!NativeLibrary.TryLoad(path, out nint handle)) continue;
            if (NativeLibrary.TryGetExport(handle, "suzu_win_control_render_preview", out nint renderPtr) &&
                NativeLibrary.TryGetExport(handle, "suzu_win_control_free_bytes", out nint freePtr))
            {
                ReleasePreviewFn? rel = NativeLibrary.TryGetExport(handle, "suzu_win_control_release_preview", out nint relPtr)
                    ? Marshal.GetDelegateForFunctionPointer<ReleasePreviewFn>(relPtr)
                    : null;
                PreviewRegionsFn? regions = NativeLibrary.TryGetExport(handle, "suzu_win_control_preview_regions", out nint regionsPtr)
                    ? Marshal.GetDelegateForFunctionPointer<PreviewRegionsFn>(regionsPtr)
                    : null;
                return (
                    Marshal.GetDelegateForFunctionPointer<RenderPreviewFn>(renderPtr),
                    Marshal.GetDelegateForFunctionPointer<FreeBytesFn>(freePtr),
                    rel,
                    regions);
            }
            NativeLibrary.Free(handle);
        }
        return (null, null, null, null);
    }
}
