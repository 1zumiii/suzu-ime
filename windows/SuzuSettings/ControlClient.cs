using System.Runtime.InteropServices;

namespace SuzuSettings;

public enum ControlStatus : int
{
    Ok = 0,
    InvalidArgument = 1,
    ConnectFailed = 2,
    Timeout = 3,
    Disconnected = 4,
    ProtocolError = 5,
    VersionMismatch = 6,
    Unauthorized = 7,
    InternalError = 8,
}

public sealed record ControlPingReply(
    ControlStatus Status,
    ushort ProtocolMajor,
    ushort NegotiatedMinor,
    ulong Capabilities,
    ulong EchoedNonce,
    string? ServerInstanceId,
    string? ErrorDetail);

public static class ControlClient
{
    private const string DllName = "SuzuControl.dll";

    [StructLayout(LayoutKind.Sequential)]
    private struct NativePingResult
    {
        public uint StructSize;
        public ushort ProtocolMajor;
        public ushort NegotiatedMinor;
        public ulong Capabilities;
        public ulong EchoedNonce;
        public IntPtr ServerInstanceId;
        public IntPtr ErrorDetail;
    }

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    private static extern uint suzu_win_control_abi_version();

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    private static extern int suzu_win_control_ping(
        [MarshalAs(UnmanagedType.LPUTF8Str)] string? pipeNameUtf8,
        uint timeoutMs,
        ulong nonce,
        ref NativePingResult outResult);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    private static extern void suzu_win_control_free_string(IntPtr str);

    public static uint GetAbiVersion() => suzu_win_control_abi_version();

    public static Task<ControlPingReply> PingAsync(string? pipeName, uint timeoutMs, ulong nonce)
    {
        // Always run control IPC off the UI thread.
        return Task.Run(() => Ping(pipeName, timeoutMs, nonce));
    }

    public static ControlPingReply Ping(string? pipeName, uint timeoutMs, ulong nonce)
    {
        var native = new NativePingResult
        {
            StructSize = (uint)Marshal.SizeOf<NativePingResult>(),
        };

        try
        {
            var status = (ControlStatus)suzu_win_control_ping(pipeName, timeoutMs, nonce, ref native);
            string? instanceId = native.ServerInstanceId != IntPtr.Zero
                ? Marshal.PtrToStringUTF8(native.ServerInstanceId)
                : null;
            string? errorDetail = native.ErrorDetail != IntPtr.Zero
                ? Marshal.PtrToStringUTF8(native.ErrorDetail)
                : null;

            return new ControlPingReply(
                status,
                native.ProtocolMajor,
                native.NegotiatedMinor,
                native.Capabilities,
                native.EchoedNonce,
                instanceId,
                errorDetail);
        }
        finally
        {
            if (native.ServerInstanceId != IntPtr.Zero)
            {
                suzu_win_control_free_string(native.ServerInstanceId);
            }
            if (native.ErrorDetail != IntPtr.Zero)
            {
                suzu_win_control_free_string(native.ErrorDetail);
            }
        }
    }
}
