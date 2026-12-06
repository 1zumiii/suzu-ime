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
            string? resultFile = null;
            for (int i = 2; i + 1 < args.Length; i++)
            {
                if (args[i] == "--result-file")
                {
                    resultFile = args[i + 1];
                }
            }

            uint abi = ControlClient.GetAbiVersion();
            const ulong nonce = 0x5A5A1234ABCD0001ul;
            ControlPingReply reply = ControlClient.Ping(pipeName, 3000, nonce);
            if (reply.Status != ControlStatus.Ok || reply.EchoedNonce != nonce ||
                string.IsNullOrEmpty(reply.ServerInstanceId))
            {
                string err =
                    $"SuzuSettings control probe failed: abi={abi} status={reply.Status} detail={reply.ErrorDetail}";
                Console.Error.WriteLine(err);
                if (!string.IsNullOrEmpty(resultFile))
                {
                    File.WriteAllText(resultFile, err + Environment.NewLine);
                }
                return 1;
            }
            string okLine =
                $"SuzuSettings control probe ok: abi={abi} proto={reply.ProtocolMajor}.{reply.NegotiatedMinor} caps=0x{reply.Capabilities:X} instance={reply.ServerInstanceId}";
            Console.WriteLine(okLine);
            if (!string.IsNullOrEmpty(resultFile))
            {
                File.WriteAllText(resultFile, okLine + Environment.NewLine);
            }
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
