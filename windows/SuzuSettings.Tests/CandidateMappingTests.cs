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
    public async Task View_model_edits_saves_and_reloads()
    {
        CandidateMappingStore.Save(_dir, new[] { new CandidateMapping("haha", "😄") });
        var feedback = new RecordingFeedback();
        var vm = new CandidateMappingViewModel(feedback, new CountingBusy(), null, () => _dir);

        await vm.ActivateAsync(CancellationToken.None);
        Assert.Single(vm.Rows);
        Assert.False(vm.IsDirty);
        Assert.False(vm.IsEmpty);

        vm.Rows[0].Candidates = "😄 😆";
        Assert.True(vm.IsDirty);
        vm.AddRow();
        vm.Rows[1].Key = "Dian Zan";
        vm.Rows[1].Candidates = "👍";

        // 有未保存的改动时切回本页不覆盖
        await vm.ActivateAsync(CancellationToken.None);
        Assert.Equal(2, vm.Rows.Count);

        await vm.SaveAsync();
        Assert.False(vm.IsDirty);
        Assert.Equal(FeedbackSeverity.Success, feedback.Items[^1].Severity);
        Assert.Equal("dianzan", vm.Rows[1].Key);
        Assert.Equal(new[] { new CandidateMapping("haha", "😄 😆"), new CandidateMapping("dianzan", "👍") },
            CandidateMappingStore.Load(_dir));

        // 删除一行后重新读取：放弃改动
        vm.Rows[0].Remove();
        Assert.Single(vm.Rows);
        Assert.True(vm.IsDirty);
        await vm.ReloadAsync();
        Assert.Equal(2, vm.Rows.Count);
        Assert.False(vm.IsDirty);

        // 只填了一半：报错，不写文件，改动保留
        vm.AddRow();
        vm.Rows[2].Key = "xixi";
        await vm.SaveAsync();
        Assert.Equal(FeedbackSeverity.Error, feedback.Items[^1].Severity);
        Assert.True(vm.IsDirty);
        Assert.Equal(3, vm.Rows.Count);
        Assert.Equal(2, CandidateMappingStore.Load(_dir).Count);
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
