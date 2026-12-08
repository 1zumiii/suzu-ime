using Xunit;
using System.Text.Json;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Tests;

/// <summary>
/// 导航不等数据：有共享快照就立即显示，没有就显示骨架屏；后台刷新只更新变了的值。
/// </summary>
public class SettingsSnapshotTests
{
    private readonly FakeSettingsService _service = new();
    private readonly RecordingFeedback _feedback = new();
    private readonly CountingBusy _busy = new();
    private readonly FakeStatusSource _status = new();

    public SettingsSnapshotTests()
    {
        _service.Settings = (new List<SettingFieldMeta>
        {
            new("候选", "a", "bool", 0, 1, 1, "A", "", true),
            new("候选", "n", "int", 0, 10, 1, "N", "", true, Default: 3),
            new("AI", "c", "int", 0, 5, 1, "C", "", false),
        }, Values(("a", true), ("n", 3)));
    }

    private static Dictionary<string, JsonElement> Values(params (string Key, object Value)[] items) =>
        items.ToDictionary(i => i.Key, i => JsonSerializer.SerializeToElement(i.Value));

    private DynamicSettingsViewModel Page(SettingsSnapshotStore store, bool safeOnly = true) =>
        new(_service, _feedback, _busy, _status, safeOnly, snapshots: store) { SaveDelay = TimeSpan.Zero };

    [Fact]
    public async Task Prefetched_snapshot_shows_before_the_refresh_returns()
    {
        var store = new SettingsSnapshotStore(_service);
        await store.RefreshAsync();
        var gate = new TaskCompletionSource();
        _service.LoadBlocker = () => gate.Task;

        DynamicSettingsViewModel page = Page(store);
        Task activation = page.ActivateAsync(CancellationToken.None);

        // 刷新还没回来，页面已经有内容，不显示骨架屏
        Assert.Equal(new[] { "a", "n" }, page.Fields.Select(f => f.Path));
        Assert.False(page.ShowSkeleton);

        gate.SetResult();
        await activation;
    }

    [Fact]
    public async Task Without_data_the_skeleton_shows_until_the_first_load()
    {
        var store = new SettingsSnapshotStore(_service);
        var gate = new TaskCompletionSource();
        _service.LoadBlocker = () => gate.Task;

        DynamicSettingsViewModel page = Page(store);
        Task activation = page.ActivateAsync(CancellationToken.None);
        Assert.True(page.ShowSkeleton);
        Assert.Empty(page.Fields);

        gate.SetResult();
        await activation;
        Assert.False(page.ShowSkeleton);
        Assert.Equal(2, page.Fields.Count);
    }

    [Fact]
    public async Task Pages_sharing_a_store_share_one_load()
    {
        var store = new SettingsSnapshotStore(_service);
        var gate = new TaskCompletionSource();
        _service.LoadBlocker = () => gate.Task;

        DynamicSettingsViewModel features = Page(store);
        DynamicSettingsViewModel ai = Page(store, safeOnly: false);
        Task a = features.ActivateAsync(CancellationToken.None);
        Task b = ai.ActivateAsync(CancellationToken.None);
        gate.SetResult();
        await Task.WhenAll(a, b);

        Assert.Equal(1, _service.LoadCount);
        Assert.Equal(2, features.Fields.Count);
        Assert.Single(ai.Fields);
    }

    [Fact]
    public async Task Refresh_updates_changed_values_in_place_without_saving()
    {
        var store = new SettingsSnapshotStore(_service);
        DynamicSettingsViewModel page = Page(store);
        await page.ActivateAsync(CancellationToken.None);
        var list = page.Fields;
        var n = (NumberFieldViewModel)page.Fields[1];

        // 别处改了设置，再次进入本页
        _service.Settings = (_service.Settings.Item1, Values(("a", true), ("n", 7)));
        await page.ActivateAsync(CancellationToken.None);
        await page.PendingSave;

        Assert.Same(list, page.Fields);          // 列表和控件都没重建
        Assert.Same(n, page.Fields[1]);
        Assert.Equal(7, n.Number);
        Assert.Empty(_service.SaveHistory);     // 服务端的值不当作用户改动
    }

    [Fact]
    public async Task Refresh_does_not_overwrite_an_unsaved_edit()
    {
        var store = new SettingsSnapshotStore(_service);
        DynamicSettingsViewModel page = Page(store);
        page.SaveDelay = TimeSpan.FromHours(1);
        await page.ActivateAsync(CancellationToken.None);
        var n = (NumberFieldViewModel)page.Fields[1];
        n.Number = 9;   // 用户刚改，还没保存

        _service.Settings = (_service.Settings.Item1, Values(("a", true), ("n", 7)));
        await page.ActivateAsync(CancellationToken.None);

        Assert.Equal(9, n.Number);
    }

    [Fact]
    public async Task Saved_values_reach_the_shared_snapshot()
    {
        var store = new SettingsSnapshotStore(_service);
        DynamicSettingsViewModel page = Page(store);
        await page.ActivateAsync(CancellationToken.None);

        ((NumberFieldViewModel)page.Fields[1]).Number = 5;
        await page.PendingSave;

        Assert.Equal(5, store.Current!.Values["n"].GetDouble());
    }

    [Fact]
    public async Task Load_failure_stays_on_the_page()
    {
        var store = new SettingsSnapshotStore(_service);
        DynamicSettingsViewModel page = Page(store);
        await page.ActivateAsync(CancellationToken.None);

        // 服务停了：保留已显示的值，页内说明
        _service.Settings = (new(), new());
        await page.ActivateAsync(CancellationToken.None);
        Assert.Equal(2, page.Fields.Count);
        Assert.True(page.HasLoadError);
        Assert.Empty(_feedback.Items);

        // 第一次就读不到：页内说明，不显示骨架屏
        DynamicSettingsViewModel fresh = Page(new SettingsSnapshotStore(_service));
        await fresh.ActivateAsync(CancellationToken.None);
        Assert.True(fresh.HasLoadError);
        Assert.False(fresh.ShowSkeleton);

        // 恢复后重试，错误消失
        _service.Settings = (new List<SettingFieldMeta> { new("候选", "a", "bool", 0, 1, 1, "A", "", true) }, Values(("a", false)));
        await fresh.RetryCommand.ExecuteAsync(null);
        Assert.False(fresh.HasLoadError);
        Assert.Single(fresh.Fields);
    }

    [Fact]
    public async Task Result_for_a_page_already_left_is_not_applied()
    {
        var store = new SettingsSnapshotStore(_service);
        var gate = new TaskCompletionSource();
        _service.LoadBlocker = () => gate.Task;
        DynamicSettingsViewModel page = Page(store);

        using var cts = new CancellationTokenSource();
        Task activation = page.ActivateAsync(cts.Token);
        cts.Cancel();   // 用户切走了
        gate.SetResult();
        await activation;

        Assert.Empty(page.Fields);
        Assert.NotNull(store.Current);   // 快照照样更新，下次进来直接用
    }
}

