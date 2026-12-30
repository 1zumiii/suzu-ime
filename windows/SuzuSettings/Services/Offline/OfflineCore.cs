using System.Text.Json;
using System.Text.Json.Serialization;

namespace SuzuSettings.Services.Offline;

/// <summary>SuzuStatus 的取值，见 suzu_core.h。NoConnection：没连上 Suzu 服务。</summary>
public enum OfflineStatus
{
    NoConnection = -1, Ok = 0, Already = 1, Busy = 3, NotFound = 4, Io = 5, Invalid = 6, Unsupported = 7,
}

public sealed class OfflineFailure(OfflineStatus status) : Exception("offline " + status)
{
    public OfflineStatus Status { get; } = status;
}

/// <summary>核心一侧的离线同步（ime-303），经控制通道在 SuzuServer 里执行。都会阻塞，在后台线程调用。</summary>
public sealed class OfflineCore
{
    /// <summary>发一个动作，返回状态与结果 JSON。</summary>
    public delegate (OfflineStatus Status, string Json) Channel(string action, string payload);

    private const uint TimeoutMs = 10000;   // 核心读写词库时可能要等几秒
    private readonly Channel _channel;

    public OfflineCore(Channel channel) => _channel = channel;

    public OfflineCore(string? pipeName) : this((action, payload) =>
    {
        ControlInvokeReply r = ControlClient.Invoke(pipeName, TimeoutMs, action, payload);
        return r.Status == ControlStatus.Ok ? ((OfflineStatus)(int)r.ActionStatus, r.ResultJson ?? "{}") : (OfflineStatus.NoConnection, "{}");
    })
    {
    }

    public (OfflineStatus Status, string Json) Ask(string action, ulong? run = null, string? body = null, string? text = null)
    {
        var o = new Dictionary<string, object>();
        if (run != null) o["run"] = run.Value;
        if (body != null) o["body"] = body;
        if (text != null) o["text"] = text;
        return _channel(action, JsonSerializer.Serialize(o));
    }

    private string Call(string action, string? body = null, string? text = null)
    {
        var (status, json) = Ask(action, null, body, text);
        return status == OfflineStatus.Ok ? json : throw new OfflineFailure(status);
    }

    private static string Field(string json, string key)
    {
        using JsonDocument d = JsonDocument.Parse(json);
        return d.RootElement.TryGetProperty(key, out JsonElement v) ? v.GetString() ?? "" : "";
    }

    public OfflineState State() => OfflineState.Parse(Call("offline.state"));
    public void Create() => Call("offline.create");
    public void Join(string code) => Call("offline.join", text: code);
    public void Leave() => Call("offline.leave");
    public string Code() => Field(Call("offline.code"), "code");
    public void Set(string part, bool on) => Call("offline.set", JsonSerializer.Serialize(new Dictionary<string, bool> { [part] = on }));

    public string Invite(RemoteService s) => Field(Call("offline.invite",
        JsonSerializer.Serialize(new Dictionary<string, string> { ["service"] = s.Service, ["address"] = s.Address, ["account"] = s.Account })), "text");
}

/// <summary>粘贴来的内容：整段加入信息，或只有同步码（另外三项为空）。</summary>
public sealed record OfflineInvite(
    [property: JsonPropertyName("service")] string Service,
    [property: JsonPropertyName("address")] string Address,
    [property: JsonPropertyName("account")] string Account,
    [property: JsonPropertyName("code")] string Code)
{
    /// <summary>抄错或没复制完整时返回 null。</summary>
    public static OfflineInvite? Parse(string text) =>
        RemoteBridge.ParseInvite(text) is { } json ? JsonSerializer.Deserialize<OfflineInvite>(json) : null;
}

public enum OfflineKind { Sync, Rotate, CleanOld, Remove }

/// <summary>一次任务，对应 folder_protocol.h 的 Task。Slot 只用于 Remove。</summary>
public sealed record OfflineTask(OfflineKind Kind, string Slot = "")
{
    public static readonly OfflineTask Sync = new(OfflineKind.Sync);

    public string Json(bool force) => JsonSerializer.Serialize(new Dictionary<string, object>
    {
        ["task"] = Kind switch
        {
            OfflineKind.Rotate => "rotate",
            OfflineKind.CleanOld => "clean_old",
            OfflineKind.Remove => "remove_device",
            _ => "sync",
        },
        ["slot"] = Slot,
        ["force"] = force,
    });
}

/// <summary>一次任务的结果。</summary>
public sealed record OfflineOutcome
{
    [JsonPropertyName("ok")] public bool Ok { get; init; }
    [JsonPropertyName("busy")] public bool Busy { get; init; }
    [JsonPropertyName("moved")] public bool Moved { get; init; }
    /// <summary>远端错误的代号。</summary>
    [JsonPropertyName("failure")] public string Failure { get; init; } = "";
    [JsonPropertyName("retry_after")] public int RetryAfter { get; init; }
    /// <summary>核心给的原因。</summary>
    [JsonPropertyName("error")] public string Error { get; init; } = "";
    /// <summary>内容还没合并的设备，换行分隔。</summary>
    [JsonPropertyName("blocked")] public string Blocked { get; init; } = "";
}

/// <summary>保存前检查的结果。</summary>
public sealed record OfflineProbe
{
    [JsonPropertyName("error")] public string Error { get; init; } = "";
    [JsonPropertyName("detail")] public string Detail { get; init; } = "";
    [JsonPropertyName("step")] public string Step { get; init; } = "list";
    [JsonPropertyName("left_over")] public bool LeftOver { get; init; }
    [JsonPropertyName("spaces")] public int Spaces { get; init; }
}

/// <summary>把共享的搬运代码、网络和核心接到一起。都会阻塞，在后台线程调用。</summary>
public sealed class OfflineRunner : IDisposable
{
    private readonly string _adapter;
    private readonly OfflineCore _core;

    public OfflineRunner(RemoteService service, Uri root, string password, OfflineCore core, RemoteHttpOptions? options = null)
    {
        _adapter = service.Service;
        _core = core;
        Http = new RemoteHttp(root, service.Account, password, service.AllowsHttp, options);
    }

    internal RemoteHttp Http { get; }
    public bool IsCancelled => Http.IsCancelled;
    public void Cancel() => Http.Cancel();
    public void Dispose() => Http.Dispose();

    public OfflineProbe Probe() => RemoteBridge.Probe(this, _adapter, $"suzu-check-{Guid.NewGuid()}.tmp") ?? new OfflineProbe { Error = "other" };

    public OfflineOutcome Run(OfflineTask task, string server, bool force = false) =>
        RemoteBridge.Run(this, _adapter, task.Json(force), server) ?? new OfflineOutcome { Failure = "other" };

    // ------------------------------------------------------------------ 核心一侧，由搬运代码回调。不能抛异常

    private (OfflineStatus Status, string Json) Ask(string action, ulong? run = null, string? body = null, string? text = null)
    {
        try
        {
            return _core.Ask(action, run, body, text);
        }
        catch (Exception e)
        {
            Models.DiagnosticsLog.Write("fail", $"{action} {e.GetType().Name}");
            return (OfflineStatus.NoConnection, "{}");
        }
    }

    internal string? Begin(string task)
    {
        var (status, json) = Ask("offline.begin", body: task);
        return status == OfflineStatus.Ok ? json : null;
    }

    /// <summary>发起一步并等它做完。服务换了新版或退出时给出 interrupted，任务要从头再来。</summary>
    internal string Advance(ulong run, string report)
    {
        const string lost = "{\"error\":\"interrupted\"}";
        OfflineStatus started = Ask("offline.advance", run, report).Status;
        if (started == OfflineStatus.Busy) return "{\"busy\":true}";
        if (started != OfflineStatus.Ok) return lost;
        while (true)
        {
            var (status, json) = Ask("offline.step", run);
            if (status != OfflineStatus.Ok) return lost;
            if (!json.StartsWith("{\"pending\"", StringComparison.Ordinal)) return json;
        }
    }

    internal void End(ulong run, string error) => Ask("offline.end", run, text: error);
}
