using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text.Json;

namespace SuzuSettings.Services.Offline;

/// <summary>SuzuControl.dll 里共享的搬运代码（C 接口见 macos/SuzuSettings/Sources/Sync/RemoteBridge.h）。都会阻塞，在后台线程调用。</summary>
internal static unsafe class RemoteBridge
{
    private const string Dll = "SuzuControl.dll";

    [StructLayout(LayoutKind.Sequential)]
    private struct Request
    {
        public byte* Method;
        public byte** Path;
        public nuint PathCount;
        public byte Directory;
        public byte** Headers;
        public nuint HeaderCount;
        public byte* Body;
        public nuint BodySize;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct Http
    {
        public IntPtr Context;
        public delegate* unmanaged[Cdecl]<IntPtr, Request*, IntPtr, void> Send;
        public delegate* unmanaged[Cdecl]<IntPtr, byte> Cancelled;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct Core
    {
        public IntPtr Context;
        public delegate* unmanaged[Cdecl]<IntPtr, byte*, IntPtr, byte> Begin;
        public delegate* unmanaged[Cdecl]<IntPtr, ulong, byte*, IntPtr, void> Advance;
        public delegate* unmanaged[Cdecl]<IntPtr, ulong, byte*, void> End;
    }

    [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
    private static extern void suzu_remote_response_set(IntPtr r, int status, [MarshalAs(UnmanagedType.LPUTF8Str)] string error, byte* body, nuint size);
    [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
    private static extern void suzu_remote_response_header(IntPtr r, [MarshalAs(UnmanagedType.LPUTF8Str)] string name, [MarshalAs(UnmanagedType.LPUTF8Str)] string value);
    [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
    private static extern void suzu_remote_reply(IntPtr r, [MarshalAs(UnmanagedType.LPUTF8Str)] string json);
    [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
    private static extern void suzu_remote_free(IntPtr s);
    [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
    private static extern IntPtr suzu_remote_adapters();
    [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
    private static extern IntPtr suzu_remote_probe([MarshalAs(UnmanagedType.LPUTF8Str)] string adapter, Http http, [MarshalAs(UnmanagedType.LPUTF8Str)] string name);
    [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
    private static extern IntPtr suzu_remote_run([MarshalAs(UnmanagedType.LPUTF8Str)] string adapter, Http http, Core core,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string task, [MarshalAs(UnmanagedType.LPUTF8Str)] string server);
    [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
    private static extern int suzu_remote_retry([MarshalAs(UnmanagedType.LPUTF8Str)] string failure, int retryAfter, int failures);
    [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
    private static extern IntPtr suzu_win_control_parse_invite([MarshalAs(UnmanagedType.LPUTF8Str)] string text);
    [DllImport(Dll, CallingConvention = CallingConvention.Cdecl)]
    private static extern void suzu_win_control_free_string(IntPtr s);

    private static string Text(byte* p) => Marshal.PtrToStringUTF8((IntPtr)p) ?? "";

    private static T? Take<T>(IntPtr s) where T : class
    {
        try
        {
            return JsonSerializer.Deserialize<T>(Marshal.PtrToStringUTF8(s) ?? "");
        }
        catch (JsonException)
        {
            return null;
        }
        finally
        {
            suzu_remote_free(s);
        }
    }

    public static IReadOnlyList<RemoteAdapter> Adapters() => Take<List<RemoteAdapter>>(suzu_remote_adapters()) ?? [];

    /// <summary>失败后等多少秒可以自动重试，-1 为要等用户处理。</summary>
    public static int Retry(string failure, int retryAfter, int failures) => suzu_remote_retry(failure, retryAfter, failures);

    public static string? ParseInvite(string text)
    {
        IntPtr p = suzu_win_control_parse_invite(text);
        if (p == IntPtr.Zero) return null;
        string? s = Marshal.PtrToStringUTF8(p);
        suzu_win_control_free_string(p);
        return s;
    }

    public static OfflineProbe? Probe(OfflineRunner me, string adapter, string name)
    {
        GCHandle h = GCHandle.Alloc(me);
        try
        {
            return Take<OfflineProbe>(suzu_remote_probe(adapter, HttpOf(h), name));
        }
        finally
        {
            h.Free();
        }
    }

    public static OfflineOutcome? Run(OfflineRunner me, string adapter, string task, string server)
    {
        GCHandle h = GCHandle.Alloc(me);
        try
        {
            var core = new Core { Context = GCHandle.ToIntPtr(h), Begin = &OnBegin, Advance = &OnAdvance, End = &OnEnd };
            return Take<OfflineOutcome>(suzu_remote_run(adapter, HttpOf(h), core, task, server));
        }
        finally
        {
            h.Free();
        }
    }

    // ------------------------------------------------------------------ 回调。异常不能穿过 C++

    private static Http HttpOf(GCHandle h) => new() { Context = GCHandle.ToIntPtr(h), Send = &OnSend, Cancelled = &OnCancelled };
    private static OfflineRunner Me(IntPtr context) => (OfflineRunner)GCHandle.FromIntPtr(context).Target!;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void OnSend(IntPtr context, Request* q, IntPtr response)
    {
        RemoteResponse r;
        try
        {
            var path = new string[(int)q->PathCount];
            for (int i = 0; i < path.Length; i++) path[i] = Text(q->Path[i]);
            var headers = new (string, string)[(int)q->HeaderCount];
            for (int i = 0; i < headers.Length; i++) headers[i] = (Text(q->Headers[2 * i]), Text(q->Headers[2 * i + 1]));
            byte[] body = q->BodySize == 0 ? [] : new ReadOnlySpan<byte>(q->Body, (int)q->BodySize).ToArray();
            r = Me(context).Http.Send(new RemoteRequest(Text(q->Method), path, q->Directory != 0, headers, body));
        }
        catch (Exception e)
        {
            Models.DiagnosticsLog.Write("fail", "webdav " + e.GetType().Name);   // 说明里可能有地址，不记
            r = RemoteResponse.Fail("other");
        }
        fixed (byte* p = r.Body) suzu_remote_response_set(response, r.Status, r.Error, p, (nuint)r.Body.Length);
        foreach ((string name, string value) in r.Headers) suzu_remote_response_header(response, name, value);
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static byte OnCancelled(IntPtr context) => Me(context).IsCancelled ? (byte)1 : (byte)0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static byte OnBegin(IntPtr context, byte* task, IntPtr plan)
    {
        if (Me(context).Begin(Text(task)) is not { } json) return 0;
        suzu_remote_reply(plan, json);
        return 1;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void OnAdvance(IntPtr context, ulong run, byte* report, IntPtr step) => suzu_remote_reply(step, Me(context).Advance(run, Text(report)));

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void OnEnd(IntPtr context, ulong run, byte* error) => Me(context).End(run, Text(error));
}
