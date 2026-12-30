#if SUZU_SETTINGS_TEST_CLI
using System.Text.Json;

namespace SuzuSettings.Services.Offline;

/// <summary>
/// 集成测试用（tests/integration/offline_sync_test.py）：--offline-test &lt;控制管道&gt; &lt;用户目录&gt; &lt;动作&gt; [参数]。
/// 只在测试版里有。密码从环境变量 SUZU_TEST_DAV_PASSWORD 读，不碰凭据管理器。
/// </summary>
internal static class OfflineTestCli
{
    private sealed class EnvironmentSecret : ISecretStore
    {
        public string? Read(string key) => Environment.GetEnvironmentVariable("SUZU_TEST_DAV_PASSWORD");
        public bool Write(string key, string value) => true;
        public void Remove(string key) { }
    }

    public static int Run(string[] args)
    {
        var secrets = new EnvironmentSecret();
        var a = new OfflineActions(args[1], new OfflineCore(args[0]), secrets, new RemoteHttpOptions { IdleTimeout = TimeSpan.FromSeconds(5) });
        OfflineSetupResult SetUp(OfflineSetupKind kind, string code = "") =>
            a.SetUp(new OfflineDraft("webdav", args[3], "alice", secrets.Read("") ?? "", true), kind, code);
        OfflineOutcome? Task(OfflineKind kind, string slot = "") => a.Perform(new OfflineTask(kind, slot), force: args[^1] == "force");
        try
        {
            object? r = args[2] switch
            {
                "create" => SetUp(OfflineSetupKind.Create),
                "join" => SetUp(OfflineSetupKind.Join, OfflineInvite.Parse(args[4])?.Code ?? "bad"),
                "invite" => a.Core.Invite(RemoteService.Load(a.UserDir)!),
                "code" => a.Core.Code(),
                "state" => JsonSerializer.Deserialize<JsonElement>(a.Core.State().Source),
                "sync" => Task(OfflineKind.Sync),
                "rotate" => Task(OfflineKind.Rotate),
                "clean" => Task(OfflineKind.CleanOld),
                "remove" => Task(OfflineKind.Remove, args[3]),
                "off" => Do(() => a.SetPart(args[3], false)),
                "leave" => Do(a.Leave),
                "background" => a.Background().ToString(),
                _ => throw new ArgumentException(args[2]),
            };
            Console.WriteLine(JsonSerializer.Serialize(r));
            return 0;
        }
        catch (OfflineFailure e)
        {
            Console.WriteLine(JsonSerializer.Serialize(new { status = e.Status.ToString() }));
            return 1;
        }
    }

    private static string Do(Action body)
    {
        body();
        return "ok";
    }
}
#endif
