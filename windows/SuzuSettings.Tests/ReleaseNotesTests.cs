using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Xunit;
using static SuzuSettings.Services.ReleaseNotes;

namespace SuzuSettings.Tests;

/// <summary>与 macOS SelfCheck 的 checkReleaseNotes、安卓 ReleaseNotesTest 同一组断言（v1.8.0 原文）。</summary>
public class ReleaseNotesTests
{
    [Fact]
    public void Parses_v180_sections_lists_and_quote_and_trims_download()
    {
        IReadOnlyList<Block> trimmed = Parse(TrimmedForApp(Sample));
        Assert.Equal(new[] { "新增", "性能优化", "改进", "修复", "使用与升级说明" },
            trimmed.OfType<Heading>().Where(h => h.Level == 2).Select(h => h.Text));
        List<ListBlock> lists = trimmed.OfType<ListBlock>().Where(l => !l.Ordered).ToList();
        Assert.Equal(new[] { 6, 4, 9 }, lists.Select(l => l.Items.Count));
        Assert.StartsWith("**GPU 加速（实验性）**", lists[0].Items[0]);
        IReadOnlyList<Block> quoteBlocks = Parse("> **提示**\n>\n> 内容");
        Quote quote = Assert.IsType<Quote>(Assert.Single(quoteBlocks));
        Assert.Equal(2, quote.Inner.Count);
        Assert.Single(trimmed.OfType<Table>());
        Assert.DoesNotContain(trimmed, b => b is Rule);
    }

    [Fact]
    public void Untrimmed_keeps_rule_and_3x3_table()
    {
        IReadOnlyList<Block> full = Parse(Sample);
        List<Table> tables = full.OfType<Table>().ToList();
        Assert.Equal(2, tables.Count);
        Table table = tables[^1];
        Assert.Equal(new[] { "平台", "版本", "安装包" }, table.Header);
        Assert.Equal(3, table.Rows.Count);
        Assert.All(table.Rows, r => Assert.Equal(3, r.Count));
        Assert.Contains(full, b => b is Rule);
    }

    [Fact]
    public void Crlf_input_parses_the_same()
    {
        Assert.Equal(Parse(Sample), Parse(Sample.Replace("\n", "\r\n")));
    }

    [Fact]
    public void Ordered_list_and_code_block()
    {
        Assert.Equal(
            new Block[] { new ListBlock(true, new[] { "甲", "乙" }), new Code("x = 1") },
            Parse("1. 甲\n2. 乙\n\n```\nx = 1\n```"));
    }

    [Fact]
    public void Inline_links_drop_images_and_style_runs()
    {
        IReadOnlyList<Span> link = Inline("请参阅 [README](https://github.com/1zumiii/suzu-ime) 与 ![图](https://example.com/a.png)");
        Assert.Contains(link, s => s.Link == "https://github.com/1zumiii/suzu-ime" && s.Text == "README");
        Assert.DoesNotContain(link, s => s.Link?.Contains("example.com") == true);
        Assert.EndsWith("与 图", string.Concat(link.Select(s => s.Text)));

        IReadOnlyList<Span> styled = Inline("**粗** *斜* `代码` snake_case_name \\*字面\\*");
        Assert.Contains(styled, s => s.Bold && s.Text == "粗");
        Assert.Contains(styled, s => s.Italic && s.Text == "斜");
        Assert.Contains(styled, s => s.Code && s.Text == "代码");
        Assert.Equal("粗 斜 代码 snake_case_name *字面*", string.Concat(styled.Select(s => s.Text)));
        Assert.DoesNotContain(styled, s => s.Italic && s.Text.Contains("case"));

        // 只认网页链接
        Assert.All(Inline("[x](file:///C:/a.exe)"), s => Assert.Null(s.Link));
    }
}

public class UpdateDialogViewModelTests
{
    private readonly RecordingFeedback _feedback = new();
    private readonly FakeUpdater _updater = new();

    private StatusViewModel Create() =>
        new(new FakeSettingsService(), _feedback, new CountingBusy(), new FakeStatusSource(), new NullLauncher(), _updater);

    private static ReleaseInfo Rel(string v, string notes = "## 新增\n\n- 甲\n\n## 下载\n\n| a | b |\n| --- | --- |\n| 1 | 2 |") =>
        new("t", v, "Suzu IME v1.8.0", notes, "https://x/notes", $"suzu-windows-v{v}-x64.exe", "https://x/a.exe", 61_400_000, null);

    [Fact]
    public async Task Manual_check_opens_dialog_auto_state_only_shows_row()
    {
        int opened = 0;
        _updater.State = new UpdateState { CachedLatest = Rel("0.1.23") };
        StatusViewModel vm = Create();
        vm.ShowUpdateDialog = () => { opened++; return Task.CompletedTask; };
        await vm.ActivateAsync(CancellationToken.None);
        // 自动检查留下的新版本：只显示一行，不弹窗
        Assert.Equal(0, opened);
        Assert.Equal("发现新版本 0.1.23 · 61.4 MB", vm.UpdateSummaryText);

        vm.ShowUpdateCommand.Execute(null);
        Assert.Equal(1, opened);
        Assert.Equal("Suzu 0.1.23 可用", vm.DialogTitle);
        Assert.Equal("当前版本 0.1.22 · 61.4 MB · Suzu IME v1.8.0", vm.DialogSubtitle);
        Assert.DoesNotContain("下载", vm.DialogNotes);

        _updater.Latest = Rel("0.1.24");
        await vm.CheckUpdateCommand.ExecuteAsync(null);
        Assert.Equal(2, opened);
        Assert.Equal("Suzu 0.1.24 可用", vm.DialogTitle);
    }

    [Fact]
    public async Task Dialog_request_before_page_opens_is_replayed()
    {
        StatusViewModel vm = Create();
        await vm.ActivateAsync(CancellationToken.None);
        _updater.Latest = Rel("0.1.23");
        await vm.CheckUpdateCommand.ExecuteAsync(null);
        int opened = 0;
        vm.ShowUpdateDialog = () => { opened++; return Task.CompletedTask; };
        Assert.Equal(1, opened);
    }

    [Fact]
    public async Task Install_reports_progress_in_dialog_and_can_reopen_installer()
    {
        _updater.State = new UpdateState { CachedLatest = Rel("0.1.23") };
        StatusViewModel vm = Create();
        await vm.ActivateAsync(CancellationToken.None);
        await vm.InstallUpdateCommand.ExecuteAsync(null);
        Assert.Equal(@"C:\dl\suzu-windows-v0.1.23-x64.exe", _updater.Launched);
        Assert.Equal(_updater.Launched, vm.LaunchedInstaller);
        Assert.False(vm.CanDownloadInDialog);
        Assert.Equal("已打开安装程序，请按提示完成更新。", vm.DialogStatus);
    }

    [Fact]
    public async Task Preview_never_downloads_or_writes_state()
    {
        _updater.State = new UpdateState { CachedLatest = Rel("0.1.23") };
        StatusViewModel vm = Create();
        await vm.ActivateAsync(CancellationToken.None);
        int opened = 0;
        vm.ShowUpdateDialog = () => { opened++; return Task.CompletedTask; };
        UpdateState before = _updater.State;

        vm.ShowUpdatePreview();
        Assert.Equal(1, opened);
        Assert.True(vm.IsPreview);
        Assert.Equal("Suzu 0.2.0 可用", vm.DialogTitle);
        Assert.Contains("## 修复", vm.DialogNotes);
        Assert.DoesNotContain("## 下载", vm.DialogNotes);

        await vm.InstallUpdateCommand.ExecuteAsync(null);
        Assert.Null(_updater.Launched);
        Assert.Equal("这是预览数据，不会下载或安装。", vm.DialogStatus);

        vm.SkipUpdateCommand.Execute(null);
        Assert.Same(before, _updater.State);
        Assert.False(vm.IsPreview);
        Assert.Equal("Suzu 0.1.23 可用", vm.DialogTitle);
    }
}
