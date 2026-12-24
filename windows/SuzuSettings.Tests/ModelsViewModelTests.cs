using SuzuSettings.Models;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

public class ModelsViewModelTests
{
    private readonly FakeSettingsService _service = new();
    private readonly RecordingFeedback _feedback = new();
    private readonly CountingBusy _busy = new();
    private readonly FakePickers _pickers = new();
    private readonly FakeStatusSource _status = new() { CurrentStatus = FakeSettingsService.Info("writer") };
    private readonly FakeModelDownloadService _downloader = new();

    private ModelsViewModel Create() => new(_service, _feedback, _busy, _pickers, _status, _downloader);

    // 切页时旧页面的 ItemsRepeater 还挂在旧列表上，原地 Clear 曾让设置程序崩溃。目录变了要换新列表，旧列表不动；
    // 目录没变就保留现有卡片，再次进入本页时不闪。
    [Fact]
    public async Task Reload_keeps_cards_when_unchanged_and_swaps_in_a_new_list_when_changed()
    {
        _service.Models = new List<ModelCatalogItem>
        {
            new("PG200", "Suzu-UER6-PG200", "suzu-uer6-pg200.q8_0.gguf", 52_811_488, false, false),
        };
        ModelsViewModel vm = Create();
        await vm.ActivateAsync(CancellationToken.None);
        var old = vm.Items;
        int oldChanges = 0;
        old.CollectionChanged += (_, _) => oldChanges++;

        await vm.ActivateAsync(CancellationToken.None);
        Assert.Same(old, vm.Items);

        _service.Models = new List<ModelCatalogItem>
        {
            new("PG200", "Suzu-UER6-PG200", "suzu-uer6-pg200.q8_0.gguf", 52_811_488, true, true),
        };
        await vm.ActivateAsync(CancellationToken.None);
        Assert.NotSame(old, vm.Items);
        Assert.Single(vm.Items);
        Assert.Single(old);
        Assert.Equal(0, oldChanges);
    }

    [Fact]
    public async Task Online_model_download_installs_and_reports_success()
    {
        _service.Models = new List<ModelCatalogItem>
        {
            new("PG200", "Suzu-UER6-PG200", "suzu-uer6-pg200.q8_0.gguf", 52_811_488, false, false,
                Repo: "IzumiThe3rd/Suzu-UER6-PG200", Revision: "92cf37828600d7254b4cf91124edd8a1a5e5c4d8", VocabSizeBytes: 20573),
        };
        ModelsViewModel vm = Create();
        await vm.ActivateAsync(CancellationToken.None);

        Assert.Single(vm.Items);
        Assert.True(vm.Items[0].CanDownload);

        await vm.Items[0].DownloadCommand.ExecuteAsync(null);

        Assert.Equal(1, _downloader.DownloadModelCalls);
        Assert.Equal(FeedbackSeverity.Success, _feedback.Last.Severity);
        Assert.Contains("已下载", _feedback.Last.Title);
    }
}
