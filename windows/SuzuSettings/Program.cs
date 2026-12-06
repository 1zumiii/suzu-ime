using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml;

namespace SuzuSettings;

public static class Program
{
    [STAThread]
    public static int Main(string[] args)
    {
        // Headless control-channel probe for CI & integration tests.
        if (args.Length >= 2 && args[0] == "--probe-control")
        {
            string pipeName = args[1];
            uint abi = ControlClient.GetAbiVersion();
            const ulong nonce = 0x5A5A1234ABCD0001ul;
            ControlPingReply reply = ControlClient.Ping(pipeName, 3000, nonce);
            if (reply.Status != ControlStatus.Ok || reply.EchoedNonce != nonce ||
                string.IsNullOrEmpty(reply.ServerInstanceId))
            {
                Console.Error.WriteLine(
                    $"SuzuSettings control probe failed: abi={abi} status={reply.Status} detail={reply.ErrorDetail}");
                return 1;
            }
            Console.WriteLine(
                $"SuzuSettings control probe ok: abi={abi} proto={reply.ProtocolMajor}.{reply.NegotiatedMinor} caps=0x{reply.Capabilities:X} instance={reply.ServerInstanceId}");
            return 0;
        }

        WinRT.ComWrappersSupport.InitializeComWrappers();
        Application.Start(_ =>
        {
            var context = new DispatcherQueueSynchronizationContext(
                DispatcherQueue.GetForCurrentThread());
            SynchronizationContext.SetSynchronizationContext(context);
            new App();
        });
        return 0;
    }
}
