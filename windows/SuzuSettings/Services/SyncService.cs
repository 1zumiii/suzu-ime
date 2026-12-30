using System.Text.Json;

namespace SuzuSettings.Services;

// 设备同步（ime-201）：同步服务跑在 SuzuServer 里（那里持有 Rime），设置程序经控制通道每秒读一次状态、发操作。
// 动作与 macOS 相同：sync.state / sync.nearby / sync.pair / sync.confirm / sync.now / sync.set_peer / sync.forget /
// sync.send_offer，成功时都回整份状态。sync.take_offer 只回对方发来的 WebDAV 设置。

/// <summary>已配对的设备。Host 为本机在这对设备里是主机（配置从主机单向覆盖连接方）。</summary>
public sealed record SyncPeer(
    string Id,
    string Name,
    string Platform,
    bool Userdb,
    bool Cold,
    bool Recent,
    bool Mapping,
    bool Host,
    bool Config,
    double LastMs,
    bool LastOk,
    string LastError);

/// <summary>附近已接上的设备，不一定已配对。</summary>
public sealed record SyncNearby(string Id, string Name, string Platform);

/// <summary>等用户核对的配对码。Host 为本机在这次配对里是主机。</summary>
public sealed record SyncPrompt(string Peer, string Name, string Code, bool Host);

public sealed record SyncNotice(int Seq, string Peer, bool Ok, string Text, bool Pair, bool Offer = false);

/// <summary>另一台设备经蓝牙发来的 WebDAV 设置（ime-303）。Text 含密码，不写日志。</summary>
public sealed record SyncOffer(string Name, string Text)
{
    public override string ToString() => nameof(SyncOffer);
}

public sealed record SyncState(
    string Id,
    string Name,
    IReadOnlyList<SyncPeer> Peers,
    IReadOnlyList<SyncNearby> Nearby,
    IReadOnlySet<string> Busy,
    IReadOnlyDictionary<string, string> Progress,
    bool Pairing,
    bool Searching,
    IReadOnlyList<SyncNotice> Notices,
    SyncPrompt? Prompt,
    string Bluetooth = "",
    bool Visible = true,
    bool NearbyOn = false,
    bool Offer = false)
{
    /// <summary>蓝牙关着，打开就能用。</summary>
    public bool BluetoothOff => Bluetooth == "off";
    public bool BluetoothOn => Bluetooth == "on";

    /// <summary>别的 Windows 能不能找到本机，取决于蓝牙适配器。</summary>
    public bool HiddenFromWindows => BluetoothOn && !Visible;

    public static readonly SyncState Empty = new("", "", Array.Empty<SyncPeer>(), Array.Empty<SyncNearby>(),
        new HashSet<string>(), new Dictionary<string, string>(), false, false, Array.Empty<SyncNotice>(), null);
}

public static class SyncJson
{
    private static string Str(JsonElement o, string key) =>
        o.TryGetProperty(key, out JsonElement v) && v.ValueKind == JsonValueKind.String ? v.GetString() ?? "" : "";

    private static bool Bool(JsonElement o, string key, bool def) =>
        o.TryGetProperty(key, out JsonElement v) && (v.ValueKind == JsonValueKind.True || v.ValueKind == JsonValueKind.False)
            ? v.GetBoolean()
            : def;

    private static double Num(JsonElement o, string key) =>
        o.TryGetProperty(key, out JsonElement v) && v.ValueKind == JsonValueKind.Number ? v.GetDouble() : 0;

    private static IEnumerable<JsonElement> Array(JsonElement o, string key) =>
        o.TryGetProperty(key, out JsonElement v) && v.ValueKind == JsonValueKind.Array
            ? v.EnumerateArray().ToList()
            : Enumerable.Empty<JsonElement>();

    /// <summary>解析服务端回的状态；不是对象时返回 null。</summary>
    public static SyncState? Parse(string? json)
    {
        if (string.IsNullOrWhiteSpace(json)) return null;
        try
        {
            using JsonDocument doc = JsonDocument.Parse(json);
            JsonElement o = doc.RootElement;
            if (o.ValueKind != JsonValueKind.Object) return null;
            var peers = Array(o, "peers")
                .Where(p => p.ValueKind == JsonValueKind.Object)
                .Select(p => new SyncPeer(
                    Str(p, "id"), Str(p, "name"), Str(p, "platform"),
                    Bool(p, "userdb", true), Bool(p, "cold", true), Bool(p, "recent", true), Bool(p, "mapping", true),
                    Str(p, "role") == "host", Bool(p, "config", true),
                    Num(p, "last_ms"), Bool(p, "last_ok", false), Str(p, "last_error")))
                .ToList();
            var nearby = Array(o, "nearby")
                .Where(n => n.ValueKind == JsonValueKind.Object)
                .Select(n => new SyncNearby(Str(n, "id"), Str(n, "name"), Str(n, "platform")))
                .OrderBy(n => n.Name, StringComparer.CurrentCulture)
                .ToList();
            var busy = Array(o, "busy")
                .Where(b => b.ValueKind == JsonValueKind.String)
                .Select(b => b.GetString() ?? "")
                .ToHashSet();
            var notices = Array(o, "notices")
                .Where(n => n.ValueKind == JsonValueKind.Object)
                .Select(n => new SyncNotice((int)Num(n, "seq"), Str(n, "peer"), Bool(n, "ok", false), Str(n, "text"), Bool(n, "pair", false), Bool(n, "offer", false)))
                .ToList();
            SyncPrompt? prompt = null;
            if (o.TryGetProperty("prompt", out JsonElement p) && p.ValueKind == JsonValueKind.Object)
            {
                prompt = new SyncPrompt(Str(p, "peer"), Str(p, "name"), Str(p, "code"), Str(p, "role") == "host");
            }
            var progress = new Dictionary<string, string>();
            if (o.TryGetProperty("progress", out var stages) && stages.ValueKind == JsonValueKind.Object)
                foreach (string id in busy) progress[id] = Str(stages, id);
            return new SyncState(Str(o, "id"), Str(o, "name"), peers, nearby, busy, progress,
                Bool(o, "pairing", false), Bool(o, "searching", false), notices, prompt, Str(o, "bluetooth"),
                Bool(o, "visible", true), Bool(o, "nearby_on", false), Bool(o, "offer", false));
        }
        catch (JsonException)
        {
            return null;
        }
    }

    /// <summary>sync.take_offer 的结果；没有时返回 null。</summary>
    public static SyncOffer? ParseOffer(string? json)
    {
        try
        {
            using JsonDocument doc = JsonDocument.Parse(json ?? "");
            JsonElement o = doc.RootElement;
            return o.ValueKind == JsonValueKind.Object && Str(o, "text") is { Length: > 0 } text ? new SyncOffer(Str(o, "name"), text) : null;
        }
        catch (JsonException)
        {
            return null;
        }
    }

    /// <summary>服务端回的错误说明。</summary>
    public static string Error(string? json)
    {
        if (string.IsNullOrWhiteSpace(json)) return "";
        try
        {
            using JsonDocument doc = JsonDocument.Parse(json);
            return doc.RootElement.ValueKind == JsonValueKind.Object ? Str(doc.RootElement, "error") : "";
        }
        catch (JsonException)
        {
            return "";
        }
    }
}

/// <summary>一次控制调用的结果。Unavailable 为连不上 Suzu 服务或核心不支持同步。</summary>
public sealed record SyncReply(bool Ok, SyncState? State, string Error, bool Unavailable);

public interface ISyncService
{
    Task<SyncReply> InvokeAsync(string action, string? peer = null, bool? accept = null, string? prefs = null, string? body = null);

    /// <summary>取走对方发来的 WebDAV 设置，服务端随即清掉。没有时返回 null。</summary>
    Task<SyncOffer?> TakeOfferAsync();
}

public sealed class SyncService : ISyncService
{
    private const uint TimeoutMs = 5000;
    private const int NotReady = 3;   // SUZU_E_NOT_READY

    private readonly string? _pipeName;

    public SyncService(string? pipeName)
    {
        _pipeName = pipeName;
    }

    public async Task<SyncOffer?> TakeOfferAsync()
    {
        ControlInvokeReply reply = await ControlClient.InvokeAsync(_pipeName, "sync.take_offer", "{}", TimeoutMs);
        return reply.Status == ControlStatus.Ok && reply.ActionStatus == 0 ? SyncJson.ParseOffer(reply.ResultJson) : null;
    }

    public async Task<SyncReply> InvokeAsync(string action, string? peer = null, bool? accept = null, string? prefs = null, string? body = null)
    {
        var payload = new Dictionary<string, object>();
        if (peer != null) payload["peer"] = peer;
        if (accept != null) payload["accept"] = accept.Value;
        if (prefs != null) payload["prefs"] = prefs;
        if (body != null) payload["body"] = body;
        ControlInvokeReply reply = await ControlClient.InvokeAsync(_pipeName, action, JsonSerializer.Serialize(payload), TimeoutMs);
        if (reply.Status != ControlStatus.Ok)
        {
            return new SyncReply(false, null, "未连接到 Suzu 服务，请先切换到 Suzu 输入法后再试。", true);
        }
        string json = reply.ResultJson ?? "";
        if (reply.ActionStatus != 0)
        {
            string err = SyncJson.Error(json);
            return new SyncReply(false, null, err, reply.ActionStatus == NotReady);
        }
        return new SyncReply(true, SyncJson.Parse(json), "", false);
    }
}
