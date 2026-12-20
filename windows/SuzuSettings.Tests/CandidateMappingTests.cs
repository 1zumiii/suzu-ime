using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

public class CandidateMappingTests : IDisposable
{
    private readonly string _dir = Path.Combine(Path.GetTempPath(), "suzu-mapping-" + Guid.NewGuid().ToString("N"));

    public void Dispose()
    {
        if (Directory.Exists(_dir)) Directory.Delete(_dir, true);
    }

    [Theory]
    [InlineData(" HaHa ", "haha")]
    [InlineData("xi'an", "xian")]
    [InlineData("ni hao", "nihao")]
    [InlineData("点赞", "点赞")]
    [InlineData("ok啦", "ok啦")]
    [InlineData("", null)]
    [InlineData("a\tb", null)]
    public void Key_is_normalized_like_mac(string raw, string? expected) =>
        Assert.Equal(expected, CandidateMappingStore.NormalizeKey(raw));

    [Theory]
    [InlineData(" 😄   🤣 ", "😄 🤣")]
    [InlineData("  ", null)]
    [InlineData("a\tb", null)]
    public void Candidates_are_normalized(string raw, string? expected) =>
        Assert.Equal(expected, CandidateMappingStore.NormalizeCandidates(raw));

    [Fact]
    public void Save_and_load_round_trip_with_mac_format()
    {
        int n = CandidateMappingStore.Save(_dir, new[]
        {
            new CandidateMapping("HaHa", "😄  🤣"),
            new CandidateMapping("", ""),
            new CandidateMapping("点赞", "👍"),
        });
        Assert.Equal(2, n);
        byte[] bytes = File.ReadAllBytes(CandidateMappingStore.PathIn(_dir));
        Assert.False(bytes.Length >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF);   // 无 BOM
        string text = File.ReadAllText(CandidateMappingStore.PathIn(_dir));
        Assert.StartsWith("# 候选映射：", text);
        Assert.EndsWith("haha\t😄 🤣\n点赞\t👍\n", text);
        Assert.DoesNotContain("\r", text);

        var loaded = CandidateMappingStore.Load(_dir);
        Assert.Equal(new[] { new CandidateMapping("haha", "😄 🤣"), new CandidateMapping("点赞", "👍") }, loaded);
    }

    [Fact]
    public void Load_skips_comments_and_bad_lines_and_reads_crlf()
    {
        Directory.CreateDirectory(_dir);
        File.WriteAllText(CandidateMappingStore.PathIn(_dir), "# 注释\r\n\r\nhaha\t😄\r\n没有制表符\r\nkey\t\r\n");
        Assert.Equal(new[] { new CandidateMapping("haha", "😄") }, CandidateMappingStore.Load(_dir));
        Assert.Empty(CandidateMappingStore.Load(Path.Combine(_dir, "missing")));
    }

    [Fact]
    public void Half_filled_row_is_rejected_and_file_is_untouched()
    {
        CandidateMappingStore.Save(_dir, new[] { new CandidateMapping("haha", "😄") });
        string before = File.ReadAllText(CandidateMappingStore.PathIn(_dir));
        Assert.Throws<ArgumentException>(() =>
            CandidateMappingStore.Save(_dir, new[] { new CandidateMapping("haha", "😄"), new CandidateMapping("xixi", "") }));
        Assert.Equal(before, File.ReadAllText(CandidateMappingStore.PathIn(_dir)));
    }

    [Fact]
    public async Task Inline_edit_saves_on_commit_like_mac()
    {
        CandidateMappingStore.Save(_dir, new[] { new CandidateMapping("haha", "😄") });
        var vm = new CandidateMappingViewModel(new RecordingFeedback(), new CountingBusy(), null, () => _dir);

        await vm.ActivateAsync(CancellationToken.None);
        Assert.Single(vm.Rows);
        Assert.Equal("1 项", vm.CountText);
        Assert.Equal("所有修改均已保存", vm.StatusText);

        // 编辑已有一行：回车即写文件
        vm.Rows[0].BeginEdit();
        Assert.Same(vm.Rows[0], vm.Editing);
        Assert.Equal("编辑中，按回车保存", vm.StatusText);
        vm.Rows[0].EditCandidates = "😄 😆";
        await vm.Rows[0].CommitAsync();
        Assert.Null(vm.Editing);
        Assert.Equal(new[] { new CandidateMapping("haha", "😄 😆") }, CandidateMappingStore.Load(_dir));

        // 新增：键会按 Mac 规则归一化；未提交前不计数
        await vm.AddAsync();
        Assert.Equal(2, vm.Rows.Count);
        Assert.Equal("1 项", vm.CountText);
        vm.Editing!.EditKey = "Dian Zan";
        vm.Editing.EditCandidates = "👍";
        await vm.CommitEditAsync();
        Assert.Equal("dianzan", vm.Rows[1].Key);
        Assert.Equal("2 项", vm.CountText);
        Assert.Equal(2, CandidateMappingStore.Load(_dir).Count);

        // 新增后没填完就点空白：放弃这一行，不写文件
        await vm.AddAsync();
        vm.Editing!.EditKey = "xixi";
        await vm.CommitOrCancelAsync();
        Assert.Equal(2, vm.Rows.Count);
        Assert.Null(vm.Editing);

        // 正在编辑时切回本页不覆盖
        vm.Rows[0].BeginEdit();
        vm.Rows[0].EditKey = "hehe";
        await vm.ActivateAsync(CancellationToken.None);
        Assert.Equal("hehe", vm.Rows[0].EditKey);
        vm.Rows[0].Cancel();
        Assert.Equal("haha", vm.Rows[0].Key);

        // 删除一行立即保存
        await vm.Rows[0].RemoveAsync();
        Assert.Equal(new[] { new CandidateMapping("dianzan", "👍") }, CandidateMappingStore.Load(_dir));
    }

    [Fact]
    public async Task Saving_keeps_entries_synced_in_while_the_page_was_open()
    {
        CandidateMappingStore.Save(_dir, new[] { new CandidateMapping("haha", "😄"), new CandidateMapping("hehe", "😁") });
        var vm = new CandidateMappingViewModel(new RecordingFeedback(), new CountingBusy(), null, () => _dir);
        await vm.ActivateAsync(CancellationToken.None);

        // 页面开着时同步写进了别的设备的映射
        CandidateMappingStore.Save(_dir, new[]
        {
            new CandidateMapping("haha", "😄"), new CandidateMapping("hehe", "😁"), new CandidateMapping("xixi", "🤭"),
        });

        // 改一条：同步进来的 xixi 不能被旧列表覆盖掉
        vm.Rows[0].BeginEdit();
        vm.Rows[0].EditCandidates = "😄 😆";
        await vm.Rows[0].CommitAsync();
        Assert.Equal(new[]
        {
            new CandidateMapping("haha", "😄 😆"), new CandidateMapping("hehe", "😁"), new CandidateMapping("xixi", "🤭"),
        }, CandidateMappingStore.Load(_dir));
        Assert.Equal(3, vm.Rows.Count);

        // 再同步删掉 hehe，页面上没刷新就删 haha：只删 haha，不把 hehe 写回去
        CandidateMappingStore.Save(_dir, new[] { new CandidateMapping("haha", "😄 😆"), new CandidateMapping("xixi", "🤭") });
        vm.Rows[0].BeginEdit();
        vm.Rows[0].Cancel();
        await vm.Rows[0].RemoveAsync();
        Assert.Equal(new[] { new CandidateMapping("xixi", "🤭") }, CandidateMappingStore.Load(_dir));
    }

    [Fact]
    public void Apply_matches_by_key_when_sync_changed_the_candidates()
    {
        // 别的设备给 haha 加了 😂，本机页面还是旧的 haha 😁
        var current = new List<CandidateMapping> { new("haha", "😁 😂") };
        var old = new CandidateMapping("haha", "😁");
        // 改：换掉 😁，同步加进来的 😂 留着
        Assert.Equal(new[] { new CandidateMapping("haha", "😄 😂") },
            CandidateMappingStore.Apply(current, old, new CandidateMapping("haha", "😄")));
        // 删：只删 😁
        Assert.Equal(new[] { new CandidateMapping("haha", "😂") }, CandidateMappingStore.Apply(current, old, null));
        // 改键：旧键留下同步来的候选，新键另起一行
        Assert.Equal(new[] { new CandidateMapping("haha", "😂"), new CandidateMapping("hehe", "😁") },
            CandidateMappingStore.Apply(current, old, new CandidateMapping("hehe", "😁")));
        // 同步改掉的候选全是页面上原有的：删后整行去掉
        Assert.Empty(CandidateMappingStore.Apply(new List<CandidateMapping> { new("haha", "😁") }, new CandidateMapping("haha", "😁 😂"), null));
        Assert.Equal(2, CandidateMappingStore.Apply(current, null, new CandidateMapping("xixi", "🤭")).Count);
    }

    [Fact]
    public async Task Invalid_commit_keeps_editing_and_file_untouched()
    {
        CandidateMappingStore.Save(_dir, new[] { new CandidateMapping("haha", "😄") });
        var vm = new CandidateMappingViewModel(new RecordingFeedback(), new CountingBusy(), null, () => _dir);
        await vm.ActivateAsync(CancellationToken.None);
        vm.Rows[0].BeginEdit();
        vm.Rows[0].EditKey = "a\tb";
        vm.Rows[0].EditKey = "a	b";
        await vm.Rows[0].CommitAsync();
        Assert.True(vm.HasError);
        Assert.Same(vm.Rows[0], vm.Editing);
        Assert.Equal("haha", vm.Rows[0].Key);
        Assert.Equal(new[] { new CandidateMapping("haha", "😄") }, CandidateMappingStore.Load(_dir));
    }

    [Fact]
    public async Task User_dir_comes_from_server_status()
    {
        var status = new FakeStatusSource
        {
            CurrentStatus = new ServerStatusInfo("i", "writer", true, 0, 0, "", _dir, "", ""),
        };
        CandidateMappingStore.Save(_dir, new[] { new CandidateMapping("haha", "😄") });
        var vm = new CandidateMappingViewModel(new RecordingFeedback(), new CountingBusy(), status);
        await vm.ActivateAsync(CancellationToken.None);
        Assert.Single(vm.Rows);
    }
}
