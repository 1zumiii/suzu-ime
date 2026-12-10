using SuzuSettings.Models;
using SuzuSettings.Services;
using Xunit;

namespace SuzuSettings.Tests;

/// <summary>名录里的模型名、文件名会拼进本地路径，必须挡住路径穿越。</summary>
public class ModelDownloadTests
{
    [Theory]
    [InlineData("suzu-rerank-q8.gguf")]
    [InlineData("pg200")]
    [InlineData("model.v2.bin")]
    public void AcceptsPlainFileNames(string name) =>
        Assert.True(ModelDownloadService.IsSafeFileName(name));

    [Theory]
    [InlineData(null)]
    [InlineData("")]
    [InlineData(" ")]
    [InlineData("..")]
    [InlineData("../evil.gguf")]
    [InlineData("..\\evil.gguf")]
    [InlineData("a/b.gguf")]
    [InlineData("a\\b.gguf")]
    [InlineData("C:evil")]
    [InlineData("x..y")]
    [InlineData(" lead.gguf")]
    [InlineData("bad|name")]
    public void RejectsUnsafeNames(string? name) =>
        Assert.False(ModelDownloadService.IsSafeFileName(name));

    [Fact]
    public void Segment_state_round_trips_and_rejects_bad_files()
    {
        string dir = Path.Combine(Path.GetTempPath(), "suzu-seg-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(dir);
        try
        {
            string path = Path.Combine(dir, "m.gguf.partial");
            var st = ModelDownloadService.SegmentState.Fresh(55_080_800, 8);
            Assert.Equal(8, st.Starts.Length);
            Assert.Equal(0, st.Starts[0]);
            Assert.Equal(55_080_800 - 1, st.Ends[^1]);
            st.Pos[0] = 1000;
            st.Pos[3] = st.Starts[3] + 2000;
            st.Save(path);

            Assert.True(ModelDownloadService.SegmentState.TryLoad(path, 55_080_800, out var back));
            Assert.Equal(3000, back!.Done);
            Assert.Equal(st.Ends, back.Ends);

            // 名录换了文件（大小不同）就不接着用
            Assert.False(ModelDownloadService.SegmentState.TryLoad(path, 55_080_801, out _));
            // 段不连续、位置越界、格式坏都不接着用
            File.WriteAllLines(path, new[] { "100", "0 49 10", "51 99 51" });
            Assert.False(ModelDownloadService.SegmentState.TryLoad(path, 100, out _));
            File.WriteAllLines(path, new[] { "100", "0 49 60", "50 99 50" });
            Assert.False(ModelDownloadService.SegmentState.TryLoad(path, 100, out _));
            File.WriteAllText(path, "garbage");
            Assert.False(ModelDownloadService.SegmentState.TryLoad(path, 100, out _));
            File.WriteAllLines(path, new[] { "100", "0 49 50", "50 99 70" });
            Assert.True(ModelDownloadService.SegmentState.TryLoad(path, 100, out var ok));
            Assert.Equal(70, ok!.Done);
        }
        finally
        {
            Directory.Delete(dir, recursive: true);
        }
    }

    [Fact]
    public void Resume_dir_is_stable_per_model_version()
    {
        var a = new ModelCatalogItem("sophia", "Sophia", "s.gguf", 1, false, false, "IzumiThe3rd/Suzu-Pleroma", "rev1");
        var b = a with { Revision = "rev2" };
        Assert.Equal(ModelDownloadService.ResumeDir("C:/s", a), ModelDownloadService.ResumeDir("C:/s", a));
        Assert.NotEqual(ModelDownloadService.ResumeDir("C:/s", a), ModelDownloadService.ResumeDir("C:/s", b));
        Assert.StartsWith("sophia-", Path.GetFileName(ModelDownloadService.ResumeDir("C:/s", a)));
    }
}
