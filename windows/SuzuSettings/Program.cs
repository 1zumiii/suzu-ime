using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml;

namespace SuzuSettings;

public static class Program
{
    public static string? CustomControlPipe { get; private set; }

    [STAThread]
    public static int Main(string[] args)
    {
#if SUZU_SETTINGS_TEST_CLI
        // Headless control-channel probe for CI & integration tests ONLY.
        if (args.Length >= 2 && args[0] == "--probe-control")
        {
            string pipeName = args[1];
            string? resultFile = FindArgValue(args, "--result-file");

            uint abi = ControlClient.GetAbiVersion();
            const ulong nonce = 0x5A5A1234ABCD0001ul;
            ControlPingReply reply = ControlClient.Ping(pipeName, 3000, nonce);
            if (reply.Status != ControlStatus.Ok || reply.EchoedNonce != nonce ||
                string.IsNullOrEmpty(reply.ServerInstanceId))
            {
                string err =
                    $"SuzuSettings control probe failed: abi={abi} status={reply.Status} detail={reply.ErrorDetail}";
                Console.Error.WriteLine(err);
                WriteResultFile(resultFile, err);
                return 1;
            }
            string okLine =
                $"SuzuSettings control probe ok: abi={abi} proto={reply.ProtocolMajor}.{reply.NegotiatedMinor} caps=0x{reply.Capabilities:X} instance={reply.ServerInstanceId}";
            Console.WriteLine(okLine);
            WriteResultFile(resultFile, okLine);
            return 0;
        }

        // Headless control action invoker for CI & integration tests ONLY.
        if (args.Length >= 3 && args[0] == "--invoke-control")
        {
            string pipeName = args[1];
            string action = args[2];
            string payload = FindArgValue(args, "--payload") ?? "{}";
            string? payloadFile = FindArgValue(args, "--payload-file");
            if (!string.IsNullOrEmpty(payloadFile) && File.Exists(payloadFile))
            {
                payload = File.ReadAllText(payloadFile);
            }
            string? resultFile = FindArgValue(args, "--result-file");

            ControlInvokeReply reply = ControlClient.Invoke(pipeName, 30000, action, payload);
            if (reply.Status != ControlStatus.Ok)
            {
                string err = $"status={reply.Status} detail={reply.ErrorDetail}";
                Console.Error.WriteLine(err);
                WriteResultFile(resultFile, err);
                return 1;
            }
            string outText = $"action_status={reply.ActionStatus}\n{reply.ResultJson ?? "{}"}";
            Console.WriteLine(outText);
            WriteResultFile(resultFile, outText);
            return reply.ActionStatus == 0 ? 0 : 2;
        }

        // Helper for integration test: serialize a migration payload via System.Text.Json
        // (including default \uXXXX escaping for non-ASCII paths) and invoke the server.
        if (args.Length >= 4 && args[0] == "--invoke-migration-json")
        {
            string pipeName = args[1];
            string action = args[2];
            string sourceDir = args[3];
            bool overwrite = args.Contains("--overwrite");
            string? resultFile = FindArgValue(args, "--result-file");

            string payload = System.Text.Json.JsonSerializer.Serialize(new
            {
                source_dir = sourceDir,
                overwrite_existing = overwrite,
            });
            ControlInvokeReply reply = ControlClient.Invoke(pipeName, 30000, action, payload);
            if (reply.Status != ControlStatus.Ok)
            {
                string err = $"status={reply.Status} detail={reply.ErrorDetail}";
                Console.Error.WriteLine(err);
                WriteResultFile(resultFile, err);
                return 1;
            }
            string outText = $"action_status={reply.ActionStatus}\n{reply.ResultJson ?? "{}"}";
            Console.WriteLine(outText);
            WriteResultFile(resultFile, outText);
            return reply.ActionStatus == 0 ? 0 : 2;
        }

        CustomControlPipe = FindArgValue(args, "--control-pipe");
#else
        // Release build MUST NOT expose headless CLI control flags so other same-user
        // processes cannot abuse SuzuSettings.exe as a proxy to SuzuServer's control pipe.
        foreach (string a in args)
        {
            if (a == "--probe-control" || a == "--invoke-control" ||
                a == "--invoke-migration-json" || a == "--control-pipe")
            {
                Console.Error.WriteLine($"Release SuzuSettings rejects CLI control flag: {a}");
                return 2;
            }
        }
#endif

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

#if SUZU_SETTINGS_TEST_CLI
    private static string? FindArgValue(string[] args, string flag)
    {
        for (int i = 0; i + 1 < args.Length; i++)
        {
            if (args[i] == flag)
            {
                return args[i + 1];
            }
        }
        return null;
    }

    private static void WriteResultFile(string? path, string text)
    {
        if (!string.IsNullOrEmpty(path))
        {
            File.WriteAllText(path, text + Environment.NewLine);
        }
    }
#endif
}
