using System.Text.Json;
using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>
/// “同步与迁移”页上半部分：设备同步（ime-201），照 macOS 的 SyncView。
/// 不依赖界面：页面打开时每秒调用一次 <see cref="RefreshAsync"/>，状态变了发 <see cref="StateChanged"/>。
/// </summary>
public sealed partial class SyncViewModel : ObservableObject
{
    private readonly ISyncService _service;
    private bool _inFlight, _taking;
    private int _lastSeq = -1;
    private string _lastStateKey = "";

    public SyncViewModel(ISyncService service)
    {
        _service = service;
    }

    /// <summary>连得上服务且核心支持同步。</summary>
    [ObservableProperty]
    private bool _available = true;

    /// <summary>不可用时的说明。</summary>
    [ObservableProperty]
    private string _error = "";

    /// <summary>最近一条结果提示（配对没完成、同步完成或失败）。</summary>
    [ObservableProperty]
    private string _notice = "";

    public SyncState State { get; private set; } = SyncState.Empty;

    /// <summary>状态（设备列表、查找进度、配对码等）有变化时触发，页面据此重画。</summary>
    public event EventHandler? StateChanged;

    /// <summary>另一台设备经蓝牙发来了 WebDAV 设置（ime-303）。</summary>
    public event Action<SyncOffer>? OfferReceived;

    /// <summary>发送 WebDAV 设置的结果：是否送到，以及给用户看的话。</summary>
    public event Action<bool, string>? OfferSent;

    /// <summary>页面打开。之后每秒读一次状态，服务据此知道页面还开着，并查找附近的设备。</summary>
    public Task AppearAsync()
    {
        _lastSeq = -1;   // 打开页面前的结果不再提示
        Notice = "";
        return RefreshAsync();
    }

    public Task RefreshAsync() => SendAsync("sync.state");
    public Task SetNearbyAsync(bool on) => SendAsync("sync.nearby", accept: on);

    /// <summary>asHost：本机做主机（本机的配置同步给对方），否则对方做主机。</summary>
    public Task PairAsync(string peer, bool asHost) => SendAsync("sync.pair", peer, asHost);

    public Task ConfirmAsync(bool accept)
    {
        SyncPrompt? p = State.Prompt;
        if (p == null) return Task.CompletedTask;
        return SendAsync("sync.confirm", p.Peer, accept);
    }

    public Task SyncNowAsync(string peer) => SendAsync("sync.now", peer);
    /// <summary>把 WebDAV 设置发给这台设备，由对方确认后加入。</summary>
    public Task SendOfferAsync(string peer, string text) => SendAsync("sync.send_offer", peer, body: text);
    public Task SetUserdbAsync(string peer, bool on) => SetPeerAsync(peer, "userdb", on);
    public Task SetColdAsync(string peer, bool on) => SetPeerAsync(peer, "cold", on);
    public Task SetRecentAsync(string peer, bool on) => SetPeerAsync(peer, "recent", on);
    public Task SetMappingAsync(string peer, bool on) => SetPeerAsync(peer, "mapping", on);
    public Task SetConfigAsync(string peer, bool on) => SetPeerAsync(peer, "config", on);
    public Task ForgetAsync(string peer) => SendAsync("sync.forget", peer);

    private Task SetPeerAsync(string peer, string key, bool on) =>
        SendAsync("sync.set_peer", peer, prefs: JsonSerializer.Serialize(new Dictionary<string, bool> { [key] = on }));

    public bool IsLinked(SyncPeer p) => State.Nearby.Any(n => n.Id == p.Id);

    private async Task TakeOfferAsync()
    {
        if (_taking) return;
        _taking = true;
        try
        {
            if (await _service.TakeOfferAsync() is { } offer) OfferReceived?.Invoke(offer);
        }
        catch (Exception ex)
        {
            ErrorLog.Write(nameof(SyncViewModel), ex);
        }
        finally
        {
            _taking = false;
        }
    }

    private async Task SendAsync(string action, string? peer = null, bool? accept = null, string? prefs = null, string? body = null)
    {
        // 状态轮询不排队：上一次还没回来就跳过；操作总是发出
        bool poll = action == "sync.state";
        if (poll)
        {
            if (_inFlight) return;
            _inFlight = true;
        }
        try
        {
            SyncReply r;
            try
            {
                r = await _service.InvokeAsync(action, peer, accept, prefs, body);
            }
            catch (Exception ex)
            {
                // 控制桥接库缺失或调用异常：按服务不可用处理，不让每秒的轮询抛出未观察的异常
                ErrorLog.Write(nameof(SyncViewModel), ex);
                r = new SyncReply(false, null, "未连接到 Suzu 服务，请先切换到 Suzu 输入法后再试。", true);
            }
            if (body != null && !r.Ok && !r.Unavailable) OfferSent?.Invoke(false, $"没有发送：{r.Error}");
            else Apply(r);
        }
        finally
        {
            if (poll) _inFlight = false;
        }
    }

    private void Apply(SyncReply r)
    {
        if (!r.Ok)
        {
            if (r.Unavailable)
            {
                Available = false;
                Error = r.Error.Length > 0 ? r.Error : "未连接到 Suzu 服务，请先切换到 Suzu 输入法后再试。";
                StateChanged?.Invoke(this, EventArgs.Empty);
            }
            else if (r.Error.Length > 0)
            {
                Notice = r.Error;
            }
            return;
        }
        bool wasAvailable = Available;
        Available = true;
        Error = "";
        if (r.State == null) return;
        State = r.State;
        UpdateNotice(r.State);
        string key = StateKey(r.State);
        if (key != _lastStateKey || !wasAvailable)
        {
            _lastStateKey = key;
            StateChanged?.Invoke(this, EventArgs.Empty);
        }
        if (r.State.Offer) _ = TakeOfferAsync();
    }

    private void UpdateNotice(SyncState s)
    {
        int newest = s.Notices.Count == 0 ? 0 : s.Notices.Max(n => n.Seq);
        if (_lastSeq < 0)
        {
            _lastSeq = newest;
            return;
        }
        if (newest <= _lastSeq) return;
        int seen = _lastSeq;
        _lastSeq = newest;
        foreach (SyncNotice n in s.Notices.Where(n => n.Seq > seen).OrderBy(n => n.Seq))
        {
            if (n.Offer) OfferSent?.Invoke(n.Ok, NoticeText(n));
            else Notice = NoticeText(n);
        }
    }

    public static string NoticeText(SyncNotice n)
    {
        if (n.Offer) return n.Ok ? "已发送，请在对方设备上确认" : $"没有发送：{n.Text}";
        if (n.Pair) return $"配对没有完成：{n.Text}";
        if (n.Ok) return n.Text.Length == 0 ? "同步完成" : n.Text;
        return $"同步失败：{n.Text}";
    }

    // 只在看得见的内容变了时重画（每秒轮询，避免界面闪动、丢掉焦点）
    private static string StateKey(SyncState s) =>
        string.Join("|",
            s.Name,
            string.Join(";", s.Peers.Select(p => $"{p.Id},{p.Name},{p.Platform},{p.Userdb},{p.Cold},{p.Recent},{p.Mapping},{p.Host},{p.Config},{p.LastMs},{p.LastOk},{p.LastError}")),
            string.Join(";", s.Nearby.Select(n => $"{n.Id},{n.Name},{n.Platform}")),
            string.Join(";", s.Busy.OrderBy(b => b, StringComparer.Ordinal).Select(b => $"{b},{s.Progress.GetValueOrDefault(b)}")),
            s.Pairing, s.Searching, s.Bluetooth, s.Visible, s.NearbyOn,
            s.Prompt == null ? "" : $"{s.Prompt.Peer},{s.Prompt.Code},{s.Prompt.Host}");

    /// <summary>设备卡片下方的状态说明。</summary>
    public static string StatusText(SyncPeer p, bool isLinked, DateTimeOffset now)
    {
        string s;
        if (p.LastMs <= 0)
        {
            s = "还没有同步过";
        }
        else
        {
            DateTimeOffset when = DateTimeOffset.FromUnixTimeMilliseconds((long)p.LastMs);
            TimeSpan ago = now - when;
            string rel = ago.TotalSeconds < 60 ? "刚刚"
                : ago.TotalMinutes < 60 ? $"{(int)ago.TotalMinutes} 分钟前"
                : ago.TotalHours < 24 ? $"{(int)ago.TotalHours} 小时前"
                : $"{(int)ago.TotalDays} 天前";
            if (p.LastOk) s = $"上次同步：{rel}";
            else s = ago.TotalSeconds < 60 ? $"上次同步失败：{p.LastError}" : $"上次同步失败（{rel}）：{p.LastError}";
        }
        if (isLinked) s += " · 已连接";
        else s += " · 不在附近";
        return s;
    }

    /// <summary>“同步选项”折叠栏右侧的摘要。</summary>
    public static string OptionsSummary(SyncPeer p)
    {
        var items = new List<string>();
        if (p.Userdb) items.Add("词频");
        if (p.Cold) items.Add("小黑屋");
        if (p.Recent) items.Add("最近用词");
        if (p.Mapping) items.Add("候选映射");
        if (p.Host && p.Config) items.Add("配置");
        return items.Count == 0 ? "未开启同步项" : string.Join("、", items);
    }

    /// <summary>6 位配对码中间留空：123 456。</summary>
    public static string FormatCode(string code) => code.Length == 6 ? $"{code[..3]} {code[3..]}" : code;
}
