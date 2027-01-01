using System.Runtime.InteropServices;
using SuzuSettings.Models;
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
    uint Dpi,
    bool Animated,
    bool SceneFailed,
    bool Clipped,
    IReadOnlyList<CanvasRegion> Regions,
    IReadOnlyList<CanvasPart> Parts,
    double PagerGap = 0,
    CanvasReach Reach = default);

/// <summary>
/// 要画什么。Draft 是正在编辑、还没写进文件的场景，Highlighted 是示例里选中第几个。
/// Comment 是示例带文字注释，调注释样式时才有。Play 是这一张当作发生了哪件事（见 AppearanceViewModel.PlayAction，-1 为没有），Hold 是让哪个部件停在哪个状态。
/// </summary>
public sealed record NativePreviewRequest(
    string AppearanceJson,
    string? UserDir,
    uint Dpi,
    bool SystemDark,
    int PageSize,
    (string Id, string Text) Draft,
    int Highlighted = 0,
    int Play = -1,
    StateHold? Hold = null,
    bool Comment = false);

/// <summary>
/// 调用同目录 SuzuControl.dll 中的 suzu_win_control_render_preview，
/// 直接复用与 SuzuServer 完全相同的 Suzu Render Core + Direct2D/DirectWrite + CandidateSkin 渲染管线。
/// 缺失 DLL 时 <see cref="IsAvailable"/> 为 false，画布只显示提示。
/// 渲染器只能在创建它的线程上用，所以画图、草稿和释放都排到同一个后台线程。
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

    [StructLayout(LayoutKind.Sequential)]
    private struct NativeScenePart
    {
        public int Kind, Index, Behind;
        public float X, Y, HalfW, HalfH, Tilt, Stroke;
        public float AnchorX, AnchorY, AnchorW, AnchorH;
    }

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate int PreviewPartsFn([Out] NativeScenePart[]? parts, int capacity);

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate int CheckModelFn(byte[] data, int size, byte[] error, int capacity);

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate void SceneDraftFn(
        [MarshalAs(UnmanagedType.LPUTF8Str)] string idUtf8,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string jsonUtf8);

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate void HighlightedFn(int index);

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate void PlayFn(int action);

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate void HoldFn(int partKind, int partIndex, int state);

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate float PagerGapFn();

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate void ReachFn([Out, MarshalAs(UnmanagedType.LPArray, SizeConst = 4)] int[] reach);

    private static CanvasReach LastReach()
    {
        var r = new int[4];
        Extras.Value.Reach?.Invoke(r);
        return new(r[0], r[1], r[2], r[3]);
    }

    private static readonly Lazy<(PlayFn? Play, HoldFn? Hold, PagerGapFn? PagerGap, ReachFn? Reach, HighlightedFn? Comment)> Extras = new(() =>
    {
        nint dll = NativeApi.Value.Library;
        return dll == 0 ? default : (Export<PlayFn>(dll, "suzu_win_control_preview_play"), Export<HoldFn>(dll, "suzu_win_control_preview_hold_state"),
            Export<PagerGapFn>(dll, "suzu_win_control_preview_pager_gap"), Export<ReachFn>(dll, "suzu_win_control_preview_reach"),
            Export<HighlightedFn>(dll, "suzu_win_control_set_preview_comment"));
    });

    /// <summary>让一个部件停在某个状态，null 放开。一直有效，画完画布的图要放开，免得影响同一线程上的卡片。</summary>
    private static void Hold(StateHold? hold)
    {
        int kind = hold?.Part.Kind switch { ScenePartKind.Sprite => 1, ScenePartKind.Halo => 2, _ => 0 };
        Extras.Value.Hold?.Invoke(kind, hold?.Part.Index ?? 0, hold?.State ?? -1);
    }

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate void FreeBytesFn(nint buf);

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate void ReleasePreviewFn();

    private static readonly Lazy<(RenderPreviewFn? Render, FreeBytesFn? Free, ReleasePreviewFn? Release, PreviewRegionsFn? Regions, PreviewPartsFn? Parts, SceneDraftFn? Draft, CheckModelFn? Check, HighlightedFn? Highlighted, nint Library)> NativeApi = new(LoadNative);

    public static bool IsAvailable => NativeApi.Value.Render is not null && NativeApi.Value.Free is not null;

    private static readonly Lazy<SerialThread> Worker = new(() => new SerialThread("SuzuSettings.Preview"));

    // 以下两个只在 Worker 上用
    private static readonly FitDpi<NativePreviewRequest> Fit = new();
    private static (string Id, string Text) s_draft = ("", "");

    public static void Release() => Worker.Value.Post(() => NativeApi.Value.Release?.Invoke());

    /// <summary>之后的预览里，编号为 Id 的场景用这份内容代替文件；空串表示照文件来。</summary>
    public static void SetSceneDraft((string Id, string Text) draft) => Worker.Value.Post(() => ApplyDraft(draft));

    /// <summary>
    /// 在后台画一张，画好后在后台线程上调用 done；画不出来时给 null。放不下时自动降低精细度，实际用的见 Dpi。
    /// </summary>
    /// <param name="spare">不再用的像素，大小相同时直接写进去，免得逐帧重画时每帧新建一整张图。</param>
    public static void Queue(NativePreviewRequest request, byte[]? spare, Action<NativePreviewFrame?> done) =>
        Worker.Value.Post(() =>
        {
            NativePreviewFrame? frame = null;
            try
            {
                ApplyDraft(request.Draft);
                NativeApi.Value.Highlighted?.Invoke(request.Highlighted);
                Extras.Value.Comment?.Invoke(request.Comment ? 1 : 0);
                Hold(request.Hold);
                // 动作不算进“同一张图”，否则每次播放都要重新找合适的精细度
                frame = Fit.Find(request with { Play = -1, Hold = null }, request.Dpi, dpi =>
                {
                    if (request.Play >= 0) Extras.Value.Play?.Invoke(request.Play);
                    NativePreviewFrame? f = Draw(request.AppearanceJson, request.UserDir, dpi, request.SystemDark, request.PageSize, spare);
                    return (f, f is { Clipped: false });
                });
            }
            finally
            {
                Hold(null);
                done(frame);
            }
        });

    private static void ApplyDraft((string Id, string Text) draft)
    {
        if (draft == s_draft || NativeApi.Value.Draft is not { } set) return;
        set(draft.Id, draft.Text);
        s_draft = draft;
    }

    /// <summary>引擎能不能用这个 .glb：可以时返回 null，否则是原因（英文，见 SceneModels.Explain）。</summary>
    public static string? CheckModel(byte[] bytes)
    {
        if (NativeApi.Value.Check is not { } check) return "engine unavailable";
        var error = new byte[256];
        if (check(bytes, bytes.Length, error, error.Length) == SuzuControlOk) return null;
        return System.Text.Encoding.UTF8.GetString(error, 0, Math.Max(0, Array.IndexOf(error, (byte)0)));
    }

    /// <summary>
    /// 在后台画一张画廊卡片：候选固定为 words。依次试各个 folders，都画不出来时给 null。
    /// 默认是静止画面，取动画的第一帧；连着画动画时给出 seconds 和选中第几个，第一帧 restart。
    /// </summary>
    public static Task<ThemeKit.ThemeFrame?> CardAsync(string appearanceJson, IReadOnlyList<string> folders, uint dpi, IReadOnlyList<string> words,
        int selected = 0, double seconds = 0, bool restart = true)
    {
        if (!IsAvailable) return Task.FromResult<ThemeKit.ThemeFrame?>(null);
        var done = new TaskCompletionSource<ThemeKit.ThemeFrame?>(TaskCreationOptions.RunContinuationsAsynchronously);
        Worker.Value.Post(() =>
        {
            ThemeKit.ThemeFrame? frame = null;
            try
            {
                foreach (string folder in folders)
                {
                    try
                    {
                        frame = ThemeKit.ThemeEngine.Render(appearanceJson, folder, dpi, words, selected, "", seconds, restart);
                        break;
                    }
                    catch (Exception ex) when (ex is ThemeKit.ThemeFailure or EntryPointNotFoundException or DllNotFoundException)
                    {
                    }
                }
            }
            finally
            {
                done.SetResult(frame);
            }
        });
        return done.Task;
    }

    private static NativePreviewFrame? Draw(string appearanceJson, string? userDir, uint dpi, bool systemDark, int pageSize, byte[]? reuse)
    {
        var (render, free, _, regions, parts, _, _, _, _) = NativeApi.Value;
        if (render is null || free is null || string.IsNullOrWhiteSpace(appearanceJson))
            return null;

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
                return null;
            }

            byte[] pixels = reuse?.Length == res.PbgraSize ? reuse : new byte[res.PbgraSize];
            Marshal.Copy(res.PbgraPixels, pixels, 0, (int)res.PbgraSize);
            return new NativePreviewFrame(
                res.FullW, res.FullH, res.PanelX, res.PanelY, res.PanelW, res.PanelH, pixels,
                dpi, (res.Flags & 1) != 0, (res.Flags & 2) != 0, (res.Flags & 4) != 0, ReadRegions(regions), ReadParts(parts),
                Extras.Value.PagerGap?.Invoke() ?? 0, LastReach());
        }
        catch
        {
            return null;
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

    private static IReadOnlyList<CanvasPart> ReadParts(PreviewPartsFn? read)
    {
        int count = read?.Invoke(null, 0) ?? 0;
        if (count <= 0) return Array.Empty<CanvasPart>();
        var raw = new NativeScenePart[count];
        count = Math.Min(count, read!(raw, count));
        return raw.Take(count).Select(p => new CanvasPart(new((ScenePartKind)p.Kind, p.Index), p.Behind != 0, p.X, p.Y, p.HalfW, p.HalfH)
        {
            Tilt = p.Tilt,
            Stroke = p.Stroke,
            AnchorX = p.AnchorX,
            AnchorY = p.AnchorY,
            AnchorW = p.AnchorW,
            AnchorH = p.AnchorH,
        }).ToList();
    }

    private static T? Export<T>(nint handle, string name) where T : Delegate =>
        NativeLibrary.TryGetExport(handle, name, out nint ptr) ? Marshal.GetDelegateForFunctionPointer<T>(ptr) : null;

    private static (RenderPreviewFn?, FreeBytesFn?, ReleasePreviewFn?, PreviewRegionsFn?, PreviewPartsFn?, SceneDraftFn?, CheckModelFn?, HighlightedFn?, nint) LoadNative()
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
            if (Export<RenderPreviewFn>(handle, "suzu_win_control_render_preview") is { } render &&
                Export<FreeBytesFn>(handle, "suzu_win_control_free_bytes") is { } free)
            {
                return (render, free,
                    Export<ReleasePreviewFn>(handle, "suzu_win_control_release_preview"),
                    Export<PreviewRegionsFn>(handle, "suzu_win_control_preview_regions"),
                    Export<PreviewPartsFn>(handle, "suzu_win_control_preview_scene_parts"),
                    Export<SceneDraftFn>(handle, "suzu_win_control_set_scene_draft"),
                    Export<CheckModelFn>(handle, "suzu_win_control_check_model"),
                    Export<HighlightedFn>(handle, "suzu_win_control_set_preview_highlighted"), handle);
            }
            NativeLibrary.Free(handle);
        }
        return (null, null, null, null, null, null, null, null, 0);
    }
}
