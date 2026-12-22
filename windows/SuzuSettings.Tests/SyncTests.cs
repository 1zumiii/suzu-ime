using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

// 设备同步（ime-201）：服务端状态解析与“同步与迁移”页的视图模型
public sealed class SyncTests
{
    private const string StateJson = """
        {"id":"sz01","name":"ORION-PC","peers":[
          {"id":"sz02","name":"Mac","platform":"macos","userdb":true,"cold":false,"recent":true,"role":"host","config":true,
           "paired_ms":1,"last_ms":0,"last_ok":false,"last_error":"","addr":"192.168.1.5:47321"}],
         "nearby":[{"id":"sz03","name":"Pixel","platform":"android"},{"id":"sz02","name":"Mac","platform":"macos","linked":true}],
         "busy":["sz02"],"pairing":false,"searching":true,"nearby_on":true,"bluetooth":"off",
         "notices":[{"seq":1,"peer":"sz02","ok":true,"text":"","pair":false}],
         "prompt":{"peer":"sz03","name":"Pixel","platform":"android","code":"042137","incoming":true,"role":"client"}}
        """;

    [Fact]
    public void ParsesServerState()
    {
        SyncState? s = SyncJson.Parse(StateJson);
        Assert.NotNull(s);
        Assert.Equal("ORION-PC", s!.Name);
        SyncPeer p = Assert.Single(s.Peers);
        Assert.True(p.Host);
        Assert.False(p.Cold);
        Assert.True(p.Mapping);
        Assert.Contains("候选映射", SyncViewModel.OptionsSummary(p));
        Assert.Equal("192.168.1.5:47321", p.Addr);
        Assert.Equal(new[] { "Mac", "Pixel" }, s.Nearby.Select(n => n.Name));   // 按名称排序
        Assert.Contains("sz02", s.Busy);
        Assert.True(s.Searching && s.NearbyOn && !s.Pairing);
        Assert.True(s.BluetoothOff && !s.BluetoothOn);
        Assert.Equal(new[] { true, false }, s.Nearby.Select(n => n.Linked));
        Assert.NotNull(s.Prompt);
        Assert.False(s.Prompt!.Host);
        Assert.Equal("042137", s.Prompt.Code);
        Assert.Null(SyncJson.Parse("not json"));
        Assert.Null(SyncJson.Parse("[]"));
        Assert.Equal("对方不在附近", SyncJson.Error("{\"error\":\"对方不在附近\"}"));
    }

    [Fact]
    public void TextHelpers()
    {
        var p = new SyncPeer("sz02", "Mac", "macos", true, true, false, false, false, true, 0, false, "", "");
        DateTimeOffset now = DateTimeOffset.FromUnixTimeMilliseconds(10_000_000);
        Assert.Equal("还没有同步过 · 不在附近", SyncViewModel.StatusText(p, isNear: false, isLinked: false, now));
        Assert.Equal("还没有同步过", SyncViewModel.StatusText(p, isNear: true, isLinked: false, now));
        Assert.Equal("还没有同步过 · 已连接", SyncViewModel.StatusText(p, isNear: true, isLinked: true, now));
        var ok = p with { LastMs = 10_000_000 - 5 * 60_000, LastOk = true, Addr = "1.2.3.4:1" };
        Assert.Equal("上次同步：5 分钟前", SyncViewModel.StatusText(ok, false, false, now));
        var bad = p with { LastMs = 10_000_000 - 1000, LastOk = false, LastError = "连不上对方" };
        Assert.Equal("上次同步失败：连不上对方", SyncViewModel.StatusText(bad, true, false, now));
        // 连接方不显示“配置”
        Assert.Equal("词频、小黑屋", SyncViewModel.OptionsSummary(p));
        Assert.Equal("词频、小黑屋、配置", SyncViewModel.OptionsSummary(p with { Host = true }));
        Assert.Equal("未开启同步项", SyncViewModel.OptionsSummary(p with { Userdb = false, Cold = false }));
        Assert.Equal("042 137", SyncViewModel.FormatCode("042137"));
        Assert.Equal("同步失败：x", SyncViewModel.NoticeText(new SyncNotice(1, "", false, "x", false)));
        Assert.Equal("配对没有完成：x", SyncViewModel.NoticeText(new SyncNotice(1, "", false, "x", true)));
    }

    private sealed class FakeSync : ISyncService
    {
        public readonly List<(string Action, string? Peer, bool? Accept, string? Prefs)> Calls = new();
        public Func<string, SyncReply> Reply = _ => new SyncReply(true, SyncJson.Parse(StateJson), "", false);

        public Task<SyncReply> InvokeAsync(string action, string? peer = null, bool? accept = null, string? prefs = null)
        {
            Calls.Add((action, peer, accept, prefs));
            return Task.FromResult(Reply(action));
        }
    }

    [Fact]
    public async Task ViewModelSendsActionsAndTracksNotices()
    {
        var fake = new FakeSync();
        var vm = new SyncViewModel(fake);
        int changes = 0;
        vm.StateChanged += (_, _) => changes++;

        await vm.AppearAsync();
        Assert.Equal("sync.discover", fake.Calls[^1].Action);
        Assert.Equal(1, changes);
        Assert.Equal("", vm.Notice);   // 打开页面前的结果不提示

        await vm.RefreshAsync();
        Assert.Equal(1, changes);      // 状态没变不重画

        fake.Reply = _ => new SyncReply(true, SyncJson.Parse(StateJson.Replace("\"busy\":", "\"progress\":{\"sz02\":\"merge\"},\"busy\":")), "", false);
        await vm.RefreshAsync();
        Assert.Equal("merge", vm.State.Progress["sz02"]);
        Assert.Equal(2, changes);

        await vm.SetColdAsync("sz02", true);
        Assert.Equal(("sync.set_peer", "sz02", (bool?)null, "{\"cold\":true}"), fake.Calls[^1]);
        await vm.PairAsync("sz03", asHost: false);
        Assert.Equal(("sync.pair", "sz03", (bool?)false, (string?)null), fake.Calls[^1]);
        await vm.ConfirmAsync(true);
        Assert.Equal(("sync.confirm", "sz03", (bool?)true, (string?)null), fake.Calls[^1]);

        // 新的结果提示
        fake.Reply = _ => new SyncReply(true, SyncJson.Parse(StateJson.Replace("\"seq\":1,\"peer\":\"sz02\",\"ok\":true,\"text\":\"\"",
            "\"seq\":2,\"peer\":\"sz02\",\"ok\":false,\"text\":\"连不上对方\"")), "", false);
        await vm.RefreshAsync();
        Assert.Equal("同步失败：连不上对方", vm.Notice);

        // 操作失败只提示，服务连不上才标不可用
        fake.Reply = _ => new SyncReply(false, null, "对方不在附近", false);
        await vm.PairAsync("sz09", true);
        Assert.True(vm.Available);
        Assert.Equal("对方不在附近", vm.Notice);
        fake.Reply = _ => new SyncReply(false, null, "未连接", true);
        await vm.RefreshAsync();
        Assert.False(vm.Available);
        Assert.Equal("未连接", vm.Error);
    }
}
