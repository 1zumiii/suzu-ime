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
}
