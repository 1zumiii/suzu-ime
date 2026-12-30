using System.Text.Json;

namespace SuzuSettings.Services.Offline;

public enum OfflinePhase { Ok, Partial, Waiting, Moved }

/// <summary>Trouble 为 damaged、newer、rollback、content 或空；Old 为换同步码之前的。</summary>
public sealed record OfflineDevice(string Slot, bool IsSelf, string Name, string Platform, DateTimeOffset? Uploaded, string Trouble,
    IReadOnlyList<string> Unmerged, bool Old);

/// <summary>核心给出的离线同步状态，字段见 suzu_core.h 的 suzu_sync_offline_status_json。</summary>
public sealed record OfflineState
{
    /// <summary>可以单独关闭的几类内容，取值与核心一致。</summary>
    public static readonly IReadOnlyList<(string Key, string Title)> Parts =
        [("userdb", "词频"), ("cold", "小黑屋"), ("recent", "最近用词"), ("mapping", "候选映射")];

    public bool Joined { get; init; }
    public OfflinePhase Phase { get; init; } = OfflinePhase.Waiting;
    public int OldSpaces { get; init; }
    public string MovedBy { get; init; } = "";
    public string Error { get; init; } = "";
    public DateTimeOffset? Checked { get; init; }
    public IReadOnlySet<string> On { get; init; } = new HashSet<string>();
    public IReadOnlyList<OfflineDevice> Devices { get; init; } = [];
    /// <summary>原文，用来看有没有变化。</summary>
    public string Source { get; init; } = "";

    /// <summary>现在还在一起同步的设备，本机在最前。</summary>
    public IEnumerable<OfflineDevice> Current => Devices.Where(d => !d.Old);

    public static OfflineState Parse(string json)
    {
        using JsonDocument d = JsonDocument.Parse(json);
        JsonElement o = d.RootElement;
        return new OfflineState
        {
            Joined = Bool(o, "joined"),
            Phase = Str(o, "state") switch
            {
                "ok" => OfflinePhase.Ok,
                "partial" => OfflinePhase.Partial,
                "moved" => OfflinePhase.Moved,
                _ => OfflinePhase.Waiting,
            },
            OldSpaces = (int)Num(o, "old_spaces"),
            MovedBy = Str(o, "moved_by"),
            Error = Str(o, "error"),
            Checked = Date(o, "last_check_ms"),
            On = Parts.Select(p => p.Key).Where(k => Bool(o, k)).ToHashSet(),
            Devices = Items(o, "devices").Select(v => new OfflineDevice(Str(v, "slot"), Bool(v, "self"), Str(v, "name"), Str(v, "platform"),
                Date(v, "time_ms"), Str(v, "trouble"), Items(v, "unmerged").Select(u => u.GetString() ?? "").ToList(), Bool(v, "old"))).ToList(),
            Source = json,
        };
    }

    private static string Str(JsonElement o, string key) => o.TryGetProperty(key, out var v) && v.ValueKind == JsonValueKind.String ? v.GetString() ?? "" : "";
    private static bool Bool(JsonElement o, string key) => o.TryGetProperty(key, out var v) && v.ValueKind == JsonValueKind.True;
    private static double Num(JsonElement o, string key) => o.TryGetProperty(key, out var v) && v.ValueKind == JsonValueKind.Number ? v.GetDouble() : 0;
    private static DateTimeOffset? Date(JsonElement o, string key) => Num(o, key) is > 0 and var ms ? DateTimeOffset.FromUnixTimeMilliseconds((long)ms) : null;
    private static IEnumerable<JsonElement> Items(JsonElement o, string key) =>
        o.TryGetProperty(key, out var v) && v.ValueKind == JsonValueKind.Array ? v.EnumerateArray().ToList() : [];
}

/// <summary>给用户看的文字，与 macOS 的 OfflineText 相同。</summary>
public static class OfflineText
{
    public const string NoConnection = "未连接到 Suzu 服务，请先切换到 Suzu 输入法后再试。";

    public static string Title(OfflineState s) => s.Phase switch
    {
        OfflinePhase.Ok => "同步正常",
        OfflinePhase.Partial => "部分完成",
        OfflinePhase.Moved => "需要重新加入",
        _ => "等待上传",
    };

    public static string Detail(OfflineState s, bool auto, DateTimeOffset now)
    {
        switch (s.Phase)
        {
            case OfflinePhase.Moved:
                return s.MovedBy.Length == 0 ? "同步码已在另一台设备上更换" : $"同步码已在“{s.MovedBy}”上更换";
            case OfflinePhase.Partial when s.Current.FirstOrDefault(d => d.Trouble.Length > 0) is { } bad:
                return $"“{Name(bad)}”：{Trouble(bad)}";
            case OfflinePhase.Waiting:
                if (s.Error.Length > 0) return Reason(s.Error);
                return auto ? "本机有新内容，稍后自动上传" : "本机有新内容，点“立即同步”上传";
            default:
                return LastCheck(s, now);
        }
    }

    public static string LastCheck(OfflineState s, DateTimeOffset now) => s.Checked is { } at ? $"上次检查：{Ago(at, now)}" : "还没有同步过";

    public static string Ago(DateTimeOffset at, DateTimeOffset now)
    {
        TimeSpan t = now - at;
        return t.TotalSeconds < 60 ? "刚刚"
            : t.TotalMinutes < 60 ? $"{(int)t.TotalMinutes} 分钟前"
            : t.TotalHours < 24 ? $"{(int)t.TotalHours} 小时前"
            : $"{(int)t.TotalDays} 天前";
    }

    public static string Name(OfflineDevice d) => d.Name.Length == 0 ? "未知设备" : d.Name;
    public static string Uploaded(OfflineDevice d, DateTimeOffset now) => d.Uploaded is { } at ? $"最近上传：{Ago(at, now)}" : "还没有上传过";

    public static string Trouble(OfflineDevice d) => d.Trouble switch
    {
        "" => "",
        "newer" => "它的版本较新，请更新本机的 Suzu",
        "rollback" => "服务器给出了较早的内容，请在它上面再同步一次",
        "damaged" => "内容不完整，请在它上面再同步一次",
        _ => "有内容读不了，请把两台设备都更新到最新版本",
    };

    /// <summary>远端错误的代号换成说明。核心给的原因本来就是一句话，照原样显示。</summary>
    public static string Reason(string code) => code switch
    {
        "auth" => "账号或密码不对",
        "forbidden" => "这个账号不能读写该文件夹",
        "unsupported" => "不支持该服务器的登录方式",
        "not_found" => "服务器上没有这个文件夹，请检查地址",
        "bad_address" => "这个地址不是 WebDAV 服务，请检查地址",
        "untrusted" => "服务器的证书不可信，或地址已经变更",
        "network" => "连不上服务器，请检查网络和地址",
        "full" => "网盘空间已满",
        "busy" => "服务器限制了访问次数，请半小时后再试",
        "cancelled" => "上次同步已取消",
        "interrupted" => "Suzu 刚刚重新启动，请再同步一次",
        "other" => "服务器出错，请稍后再试",
        _ => code,
    };

    public static string Probe(OfflineProbe p)
    {
        if (p.Step == "list" || p.Error is not ("other" or "forbidden")) return Reason(p.Error);
        return p.Step == "write" ? "能登录，但不能写入文件" : "能写入文件，但读回的内容不对";
    }

    /// <summary>删掉这些设备的文件会失去什么。本机关掉的类别和读不了的内容都没有合并过。</summary>
    public static string Loss(IEnumerable<OfflineDevice> devices) => string.Join("\n", devices.Select(d =>
    {
        string what = d.Trouble is "" or "rollback" ? string.Join("、", OfflineState.Parts.Where(p => d.Unmerged.Contains(p.Key)).Select(p => p.Title)) : "";
        return $"“{Name(d)}”：{(what.Length == 0 ? "全部内容" : what)}";
    }));

    public static string Core(OfflineStatus status) => status switch
    {
        OfflineStatus.Invalid => "同步码不对或已经更换，请核对后再试",
        OfflineStatus.Busy => "正在同步，请稍后再试",
        OfflineStatus.Io => "读写不了本机的同步记录",
        OfflineStatus.NoConnection => NoConnection,
        _ => "没有完成，请稍后再试",
    };

    public static string Done(OfflineTask t) => t.Kind switch
    {
        OfflineKind.Rotate => "同步码已更换，请让其他设备重新加入",
        OfflineKind.CleanOld => "旧文件已清理",
        OfflineKind.Remove => "旧设备已清理",
        _ => "同步完成",
    };

    public static string Progress(OfflineTask t) => t.Kind switch
    {
        OfflineKind.Sync => "正在同步…",
        OfflineKind.Rotate => "正在更换…",
        _ => "正在清理…",
    };
}
