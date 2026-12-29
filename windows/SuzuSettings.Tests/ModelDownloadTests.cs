using System.Net;
using System.Net.Sockets;
using System.Text;
using SuzuSettings.Models;
using SuzuSettings.Services;
using Xunit;

namespace SuzuSettings.Tests;

/// <summary>名录里的模型名、文件名会拼进本地路径，必须挡住路径穿越。</summary>
public class ModelDownloadTests
{
    [Fact]
    public void Grammar_leftovers_are_removed_and_the_model_is_kept()
    {
        string dir = Path.Combine(Path.GetTempPath(), "suzu-grammar-" + Guid.NewGuid().ToString("N"));
        ModelDownloadService.CleanupGrammarLeftovers(dir);   // 目录不在也不报错
        Directory.CreateDirectory(dir);
        try
        {
            string model = Path.Combine(dir, ModelDownloadService.GrammarFileName);
            foreach (string path in new[] { model, model + ".download.tmp", model + ".import.tmp" }) File.WriteAllText(path, "x");
            ModelDownloadService.CleanupGrammarLeftovers(dir);
            Assert.Equal(new[] { model }, Directory.GetFiles(dir));
        }
        finally
        {
            Directory.Delete(dir, recursive: true);
        }
    }

    [Theory]
    [InlineData(3)]
    [InlineData(8 * 1024 * 1024)]
    public async Task Stopping_during_vocabulary_download_preserves_completed_weights(int weightsSize)
    {
        string dir = Path.Combine(Path.GetTempPath(), "suzu-download-" + Guid.NewGuid().ToString("N"));
        using var stopServer = new CancellationTokenSource(TimeSpan.FromSeconds(10));
        using var stopDownload = new CancellationTokenSource();
        using var listener = new TcpListener(IPAddress.Loopback, 0);
        listener.Start();
        int port = ((IPEndPoint)listener.LocalEndpoint).Port;
        var releaseVocabulary = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        var vocabularyRequested = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        int weightsRequests = 0;
        int vocabularyRequests = 0;
        byte[] payload = Enumerable.Repeat((byte)'g', weightsSize).ToArray();
        var model = new ModelCatalogItem("test", "Test", "model.gguf", weightsSize, false, false, "org/model", "revision",
            VocabSizeBytes: 2);
        var service = new ModelDownloadService(dir, new[] { $"http://127.0.0.1:{port}" });

        async Task ServeAsync()
        {
            CancellationToken token = stopServer.Token;
            while (!token.IsCancellationRequested)
            {
                using TcpClient connection = await listener.AcceptTcpClientAsync(token);
                using NetworkStream stream = connection.GetStream();
                using var reader = new StreamReader(stream, Encoding.ASCII, leaveOpen: true);
                string? request = await reader.ReadLineAsync(token);
                string? range = null;
                while (await reader.ReadLineAsync(token) is { Length: > 0 } header)
                {
                    if (header.StartsWith("Range: bytes=", StringComparison.OrdinalIgnoreCase)) range = header[13..];
                }
                if (request == null) continue;
                bool vocabulary = request.Contains(".vocab.txt ", StringComparison.Ordinal);
                if (!vocabulary) weightsRequests++;
                if (vocabulary && ++vocabularyRequests == 1)
                {
                    vocabularyRequested.SetResult();
                    await releaseVocabulary.Task.WaitAsync(token);
                    continue;
                }
                ReadOnlyMemory<byte> body = vocabulary ? "vc"u8.ToArray() : payload;
                string status = "200 OK";
                string contentRange = "";
                if (!vocabulary && range != null)
                {
                    string[] bounds = range.Split('-');
                    int start = int.Parse(bounds[0]);
                    int end = int.Parse(bounds[1]);
                    body = body.Slice(start, end - start + 1);
                    status = "206 Partial Content";
                    contentRange = $"Content-Range: bytes {start}-{end}/{payload.Length}\r\n";
                }
                byte[] response = Encoding.ASCII.GetBytes($"HTTP/1.1 {status}\r\nContent-Length: {body.Length}\r\n{contentRange}Connection: close\r\n\r\n");
                await stream.WriteAsync(response, token);
                await stream.WriteAsync(body, token);
            }
        }

        Task server = ServeAsync();
        try
        {
            Task download = service.DownloadAiModelAsync(model, null, stopDownload.Token);
            await vocabularyRequested.Task.WaitAsync(TimeSpan.FromSeconds(5));
            stopDownload.Cancel();
            await Assert.ThrowsAnyAsync<OperationCanceledException>(() => download);
            releaseVocabulary.SetResult();
            double partial = service.PartialProgress(model);
            int initialRequests = weightsRequests;

            var (weights, vocab) = await service.DownloadAiModelAsync(model, null, stopServer.Token);

            Assert.Equal(weightsSize > 3 ? 2 : 1, initialRequests);
            Assert.Equal(initialRequests, weightsRequests);
            Assert.Equal(2, vocabularyRequests);
            Assert.Equal(Math.Min((double)weightsSize / (weightsSize + 2), 0.99), partial, precision: 4);
            Assert.True(payload.AsSpan().SequenceEqual(File.ReadAllBytes(weights)));
            Assert.Equal("vc", File.ReadAllText(vocab));
        }
        finally
        {
            stopDownload.Cancel();
            await stopServer.CancelAsync();
            try { await server; }
            catch (OperationCanceledException) { }
            if (Directory.Exists(dir)) Directory.Delete(dir, recursive: true);
        }
    }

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
