using System.Net.Http;
using System.Security.Cryptography;
using System.Text.Json;
using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>
/// 负责 AI 模型（HuggingFace 与 hf-mirror，先测速选快的）与万象语法模型（GitHub Releases）的流式下载与原子落盘。
/// AI 模型下载到暂存目录后仍交由 SuzuServer 执行 SHA-256 完整性校验并原子安装。
/// </summary>
public sealed class ModelDownloadService : IModelDownloadService
{
    public const string GrammarFileName = "wanxiang-lts-zh-hans.gram";
    public const string GrammarReleaseApiUrl = "https://api.github.com/repos/amzxyz/rime-wanxiang-data/releases/tags/LTS";
    public const string GrammarDirectUrl = "https://github.com/amzxyz/rime-wanxiang-data/releases/download/LTS/wanxiang-lts-zh-hans.gram";

    private static readonly HttpClient Http = CreateHttpClient();

    private static HttpClient CreateHttpClient()
    {
        var client = new HttpClient
        {
            Timeout = TimeSpan.FromMinutes(30),
        };
        client.DefaultRequestHeaders.UserAgent.ParseAdd("SuzuSettings/0.1");
        return client;
    }

    /// <summary>
    /// 模型的下载源。正式构建固定为 HuggingFace 与 hf-mirror。Debug 与测试命令行构建可用环境变量 SUZU_DEV_MODEL_HOST
    /// （例如 http://127.0.0.1:8765）换成本机的测试服务，目录结构同 HuggingFace（/{repo}/resolve/{revision}/{file}），
    /// 用于仓库公开前验收下载、校验与安装。
    /// </summary>
    internal static string[] ModelHosts()
    {
#if DEBUG || SUZU_SETTINGS_TEST_CLI
        string? dev = Environment.GetEnvironmentVariable("SUZU_DEV_MODEL_HOST");
        if (!string.IsNullOrWhiteSpace(dev) && Uri.TryCreate(dev.TrimEnd('/'), UriKind.Absolute, out Uri? u) &&
            (u.Scheme == Uri.UriSchemeHttp || u.Scheme == Uri.UriSchemeHttps))
        {
            return new[] { dev.TrimEnd('/') };
        }
#endif
        return new[] { "https://huggingface.co", "https://hf-mirror.com" };
    }

    /// <summary>
    /// 连接多久收不到数据就算卡住：当作断线，分段下载从断点重连，最多 3 次。
    /// 代理或换网时连接常常不断开也不发数据，没有这个超时会一直卡着。
    /// </summary>
    internal static TimeSpan StallTimeout { get; set; } = DefaultStallTimeout();

    private static TimeSpan DefaultStallTimeout()
    {
#if DEBUG || SUZU_SETTINGS_TEST_CLI
        if (int.TryParse(Environment.GetEnvironmentVariable("SUZU_DEV_STALL_SECONDS"), out int sec) && sec > 0)
        {
            return TimeSpan.FromSeconds(sec);
        }
#endif
        return TimeSpan.FromSeconds(30);
    }

    /// <summary>没下完的模型保留几天，期间再点下载接着下。</summary>
    internal const int PartialKeepDays = 3;

    private const string PartialStateSuffix = ".partial";
    private readonly string? _stagingDir;
    private readonly string[]? _modelHosts;

    private string StagingDir => _stagingDir ?? ResolveStagingDir();

    public ModelDownloadService()
    {
        // 打开设置时清一次过期的暂存（没下完又不再下载的模型不会一直占着空间）
        _ = Task.Run(() =>
        {
            try { CleanupStaleRuns(StagingDir); } catch { }
        });
    }

    internal ModelDownloadService(string stagingDir, string[] modelHosts)
    {
        _stagingDir = stagingDir;
        _modelHosts = modelHosts;
    }

    /// <summary>
    /// 一个模型的暂存目录，按 id 与仓库/版本/文件固定命名：中断后再下载接着用，名录换了版本就是另一个目录。
    /// </summary>
    internal static string ResumeDir(string stagingDir, ModelCatalogItem item)
    {
        byte[] key = SHA256.HashData(System.Text.Encoding.UTF8.GetBytes($"{item.Repo}\n{item.Revision}\n{item.File}"));
        return Path.Combine(stagingDir, $"{item.Id}-{Convert.ToHexString(key, 0, 6).ToLowerInvariant()}");
    }

    /// <summary>上次没下完的进度（0~1），没有时为 0。页面据此把“下载”显示成“继续下载”。</summary>
    public double PartialProgress(ModelCatalogItem item)
    {
        if (!IsSafeFileName(item.Id) || !IsSafeFileName(item.File) || item.SizeBytes <= 0) return 0;
        try
        {
            string weights = Path.Combine(ResumeDir(StagingDir, item), item.File);
            long weightsDone = ReadTransferState(weights, item.SizeBytes)?.Done ?? 0;
            long vocabDone = ReadTransferState(weights + ".vocab.txt", item.VocabSizeBytes)?.Done ?? 0;
            long total = item.SizeBytes + item.VocabSizeBytes;
            return Math.Clamp((double)(weightsDone + vocabDone) / total, 0, 0.99);
        }
        catch
        {
            return 0;
        }
    }

    /// <summary>丢掉一个模型的暂存（已装好、校验失败或用户不要了）。</summary>
    public void DiscardPartial(ModelCatalogItem item)
    {
        if (!IsSafeFileName(item.Id)) return;
        try { TryDeleteDirectory(ResumeDir(StagingDir, item)); } catch { }
    }

    /// <summary>
    /// 分段下载的进度：每段的起止和已写到的位置，存在下载文件旁边（文件名 + ".partial"）。
    /// 某个文件全部下载后仍保留进度，直到整套资产安装完成或校验失败并清理暂存目录。
    /// </summary>
    internal sealed class SegmentState
    {
        public long Size;
        public long[] Starts = Array.Empty<long>();
        public long[] Ends = Array.Empty<long>();
        public long[] Pos = Array.Empty<long>();

        public long Done
        {
            get
            {
                long d = 0;
                for (int i = 0; i < Pos.Length; i++) d += Interlocked.Read(ref Pos[i]) - Starts[i];
                return d;
            }
        }

        public static SegmentState Fresh(long size, int segments)
        {
            long per = (size + segments - 1) / segments;
            var starts = new List<long>();
            var ends = new List<long>();
            for (int i = 0; i < segments; i++)
            {
                long start = i * per;
                long end = Math.Min(size, start + per) - 1;
                if (start > end) break;
                starts.Add(start);
                ends.Add(end);
            }
            return new SegmentState { Size = size, Starts = starts.ToArray(), Ends = ends.ToArray(), Pos = starts.ToArray() };
        }

        public static bool TryLoad(string path, long size, out SegmentState? state)
        {
            state = null;
            try
            {
                if (!File.Exists(path)) return false;
                string[] lines = File.ReadAllLines(path);
                if (lines.Length < 2 || !long.TryParse(lines[0], out long sz) || sz != size) return false;
                var st = new SegmentState { Size = size };
                var s = new List<long>(); var e = new List<long>(); var p = new List<long>();
                long expect = 0;
                foreach (string line in lines.Skip(1))
                {
                    if (line.Length == 0) continue;
                    string[] f = line.Split(' ');
                    if (f.Length != 3 || !long.TryParse(f[0], out long a) || !long.TryParse(f[1], out long b) ||
                        !long.TryParse(f[2], out long c) || a != expect || b < a || c < a || c > b + 1)
                    {
                        return false;
                    }
                    s.Add(a); e.Add(b); p.Add(c);
                    expect = b + 1;
                }
                if (expect != size) return false;
                st.Starts = s.ToArray(); st.Ends = e.ToArray(); st.Pos = p.ToArray();
                state = st;
                return true;
            }
            catch
            {
                return false;
            }
        }

        public void Save(string path)
        {
            var sb = new System.Text.StringBuilder();
            sb.Append(Size).Append('\n');
            for (int i = 0; i < Starts.Length; i++)
            {
                sb.Append(Starts[i]).Append(' ').Append(Ends[i]).Append(' ').Append(Interlocked.Read(ref Pos[i])).Append('\n');
            }
            string tmp = path + ".tmp";
            File.WriteAllText(tmp, sb.ToString());
            File.Move(tmp, path, overwrite: true);
        }
    }

    private static SegmentState? ReadTransferState(string path, long size)
    {
        if (size <= 0 || !File.Exists(path)) return null;
        long length = new FileInfo(path).Length;
        if (length > size || !SegmentState.TryLoad(path + PartialStateSuffix, size, out var state)) return null;
        for (int i = 0; i < state!.Pos.Length; i++)
        {
            if (state.Pos[i] > state.Starts[i] && state.Pos[i] > length) return null;
        }
        return state;
    }

    private static string ResolveStagingDir()
    {
        string localAppData = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        string dir = Path.Combine(localAppData, "Suzu", "staging", "downloads");
        Directory.CreateDirectory(dir);
        return dir;
    }

    /// <summary>
    /// 名录里的 id、文件名会拼进本地路径和下载地址，只接受单个普通文件名：
    /// 不含路径分隔符、“..”、非法字符，防止写到暂存目录以外。
    /// </summary>
    public static bool IsSafeFileName(string? name)
    {
        if (string.IsNullOrWhiteSpace(name) || name.Length > 200) return false;
        if (name == "." || name == ".." || name.Contains("..", StringComparison.Ordinal)) return false;
        if (name.Any(c => c < ' ' || "/\\:\"<>|?*".Contains(c))) return false;
        return name.Trim() == name;
    }

    /// <summary>删掉以前留下的下载目录（已安装完的、失败或取消后不再继续的），保留最近几天内的以便接着下。</summary>
    private static void CleanupStaleRuns(string stagingDir)
    {
        try
        {
            foreach (string dir in Directory.EnumerateDirectories(stagingDir))
            {
                try
                {
                    if (LastTouchedUtc(dir) < DateTime.UtcNow.AddDays(-PartialKeepDays))
                    {
                        Directory.Delete(dir, recursive: true);
                    }
                }
                catch
                {
                    // 正在被别的进程使用，下次再清
                }
            }
        }
        catch
        {
            // 清理失败不影响下载
        }
    }

    /// <summary>目录里最近一次写入的时间（写文件不会更新目录本身的时间）。</summary>
    private static DateTime LastTouchedUtc(string dir)
    {
        DateTime t = Directory.GetLastWriteTimeUtc(dir);
        foreach (string f in Directory.EnumerateFiles(dir))
        {
            DateTime ft = File.GetLastWriteTimeUtc(f);
            if (ft > t) t = ft;
        }
        return t;
    }

    public async Task<(string ModelPath, string VocabPath)> DownloadAiModelAsync(
        ModelCatalogItem item,
        IProgress<double>? progress,
        CancellationToken cancellationToken)
    {
        if (string.IsNullOrWhiteSpace(item.Repo) || string.IsNullOrWhiteSpace(item.Revision))
        {
            throw new InvalidOperationException("模型名录缺少仓库或修订版本信息，无法在线下载。");
        }

        // 远端词表：名录写了就用它（几个模型共用一份词表），缺省为模型文件名 + ".vocab.txt"
        string vocabRemote = string.IsNullOrEmpty(item.VocabFile) ? item.File + ".vocab.txt" : item.VocabFile;
        if (!IsSafeFileName(item.Id) || !IsSafeFileName(item.File) || !IsSafeFileName(vocabRemote))
        {
            throw new InvalidOperationException("模型名录里的模型名或文件名不合法，已拒绝下载。");
        }

        string stagingDir = StagingDir;
        CleanupStaleRuns(stagingDir);
        string runDir = ResumeDir(stagingDir, item);
        Directory.CreateDirectory(runDir);

        string modelPath = Path.Combine(runDir, item.File);
        string vocabPath = Path.Combine(runDir, item.File + ".vocab.txt");

        long totalExpected = Math.Max(1, item.SizeBytes + item.VocabSizeBytes);
        string[] hosts = _modelHosts ?? ModelHosts();
        if (ReadTransferState(modelPath, item.SizeBytes)?.Done != item.SizeBytes)
        {
            hosts = await OrderHostsBySpeedAsync(hosts, $"/{item.Repo}/resolve/{item.Revision}/{item.File}", cancellationToken);
        }

        Exception? lastError = null;
        foreach (string host in hosts)
        {
            try
            {
                string modelUrl = $"{host}/{item.Repo}/resolve/{item.Revision}/{item.File}";
                string vocabUrl = $"{host}/{item.Repo}/resolve/{item.Revision}/{vocabRemote}";

                await DownloadFileAsync(
                    modelUrl,
                    modelPath,
                    item.SizeBytes,
                    bytes => progress?.Report(Math.Clamp((double)bytes / totalExpected, 0, 0.98)),
                    cancellationToken,
                    resumable: true);

                await DownloadFileAsync(
                    vocabUrl,
                    vocabPath,
                    item.VocabSizeBytes,
                    bytes => progress?.Report(Math.Clamp((double)(item.SizeBytes + bytes) / totalExpected, 0, 1.0)),
                    cancellationToken,
                    resumable: true);

                progress?.Report(1.0);
                return (modelPath, vocabPath);
            }
            catch (OperationCanceledException) when (cancellationToken.IsCancellationRequested)
            {
                // 用户取消：已下的部分留在暂存目录，再点下载接着下（几天后自动清掉）
                throw;
            }
            catch (Exception ex)
            {
                lastError = ex;
            }
        }

        // 已下的部分留着，再点下载接着下
        throw new InvalidOperationException(
            $"从 HuggingFace 与镜像站下载均失败：{lastError?.Message ?? "网络异常"}。已下载的部分会保留，再点下载会接着下。", lastError);
    }

    /// <summary>语法模型参考大小：拿不到发布信息时用于进度和兜底的体积检查，安装程序也用它显示大小。</summary>
    public const long GrammarKnownSize = 398_357_548;

    public GrammarStatusInfo GetGrammarStatus(string userDir)
    {
        if (string.IsNullOrWhiteSpace(userDir))
        {
            return new GrammarStatusInfo(false, 0, "");
        }
        string target = Path.Combine(userDir, GrammarFileName);
        try
        {
            if (File.Exists(target))
            {
                var fi = new FileInfo(target);
                if (fi.Length > 0)
                {
                    return new GrammarStatusInfo(true, fi.Length, target);
                }
            }
        }
        catch
        {
            // ignore I/O race
        }
        return new GrammarStatusInfo(false, 0, target);
    }

    public async Task<GrammarStatusInfo> DownloadGrammarAsync(
        string userDir,
        IProgress<double>? progress,
        CancellationToken cancellationToken)
    {
        if (string.IsNullOrWhiteSpace(userDir))
        {
            throw new InvalidOperationException("尚未获取到 Suzu 用户目录，请确认 SuzuServer 在线后重试。");
        }

        string downloadUrl = GrammarDirectUrl;
        const long knownSize = GrammarKnownSize;
        long expectedSize = knownSize;
        string? expectedSha256 = null;

        try
        {
            using var req = new HttpRequestMessage(HttpMethod.Get, GrammarReleaseApiUrl);
            req.Headers.Accept.ParseAdd("application/vnd.github+json");
            using HttpResponseMessage metaResp = await Http.SendAsync(req, cancellationToken);
            if (metaResp.IsSuccessStatusCode)
            {
                string json = await metaResp.Content.ReadAsStringAsync(cancellationToken);
                using JsonDocument doc = JsonDocument.Parse(json);
                if (doc.RootElement.TryGetProperty("assets", out JsonElement assets) &&
                    assets.ValueKind == JsonValueKind.Array)
                {
                    foreach (JsonElement asset in assets.EnumerateArray())
                    {
                        string? name = asset.TryGetProperty("name", out var n) ? n.GetString() : null;
                        if (!string.Equals(name, GrammarFileName, StringComparison.Ordinal)) continue;

                        if (asset.TryGetProperty("browser_download_url", out var u) && !string.IsNullOrEmpty(u.GetString()))
                        {
                            downloadUrl = u.GetString()!;
                        }
                        if (asset.TryGetProperty("size", out var sz) && sz.TryGetInt64(out long s) && s > 0)
                        {
                            expectedSize = s;
                        }
                        if (asset.TryGetProperty("digest", out var dg))
                        {
                            string? d = dg.GetString();
                            if (!string.IsNullOrEmpty(d) && d.StartsWith("sha256:", StringComparison.OrdinalIgnoreCase))
                            {
                                expectedSha256 = d.Substring(7).ToLowerInvariant();
                            }
                        }
                        break;
                    }
                }
            }
        }
        catch (OperationCanceledException)
        {
            throw;
        }
        catch
        {
            // GitHub API 限流或离线时直接回退到固定 LTS 下载地址
        }

        Directory.CreateDirectory(userDir);
        string targetPath = Path.Combine(userDir, GrammarFileName);
        string tmpPath = targetPath + ".download.tmp";

        try
        {
            await DownloadFileAsync(
                downloadUrl,
                tmpPath,
                expectedSize,
                bytes => progress?.Report(Math.Clamp((double)bytes / Math.Max(1, expectedSize), 0, 1.0)),
                cancellationToken);

            if (!string.IsNullOrEmpty(expectedSha256))
            {
                string actualSha = await ComputeSha256Async(tmpPath, cancellationToken);
                if (!string.Equals(actualSha, expectedSha256, StringComparison.OrdinalIgnoreCase))
                {
                    throw new InvalidOperationException("万象语法模型 SHA-256 校验失败，请重试下载。");
                }
            }
            else
            {
                // GitHub 接口限流或离线时拿不到哈希。DownloadFileAsync 已核对 Content-Length，
                // 这里再挡住明显不对的文件（错误页、被截断的半截文件），不让它覆盖现有模型。
                long got = new FileInfo(tmpPath).Length;
                if (got < knownSize / 2)
                {
                    throw new InvalidOperationException("下载到的语法模型大小不对，已放弃，现有模型没有改动。请稍后重试。");
                }
            }

            File.Move(tmpPath, targetPath, overwrite: true);
            progress?.Report(1.0);
            return GetGrammarStatus(userDir);
        }
        finally
        {
            try
            {
                if (File.Exists(tmpPath)) File.Delete(tmpPath);
            }
            catch
            {
                // ignore cleanup error
            }
        }
    }

    public async Task<GrammarStatusInfo> ImportGrammarFileAsync(
        string sourcePath,
        string userDir,
        CancellationToken cancellationToken)
    {
        if (string.IsNullOrWhiteSpace(userDir))
        {
            throw new InvalidOperationException("尚未获取到 Suzu 用户目录，请确认 SuzuServer 在线后重试。");
        }
        if (!File.Exists(sourcePath))
        {
            throw new FileNotFoundException("所选语法模型文件不存在。", sourcePath);
        }

        Directory.CreateDirectory(userDir);
        string targetPath = Path.Combine(userDir, GrammarFileName);
        string tmpPath = targetPath + ".import.tmp";

        try
        {
            await using (var src = new FileStream(sourcePath, FileMode.Open, FileAccess.Read, FileShare.Read, 1024 * 1024, useAsync: true))
            await using (var dst = new FileStream(tmpPath, FileMode.Create, FileAccess.Write, FileShare.None, 1024 * 1024, useAsync: true))
            {
                await src.CopyToAsync(dst, cancellationToken);
            }
            File.Move(tmpPath, targetPath, overwrite: true);
            return GetGrammarStatus(userDir);
        }
        finally
        {
            try
            {
                if (File.Exists(tmpPath)) File.Delete(tmpPath);
            }
            catch
            {
                // ignore cleanup error
            }
        }
    }

    /// <summary>分段下载的段数。实测经代理访问 HuggingFace 单连接约 0.2 MB/s，8 段合计约 1.1 MB/s。</summary>
    private const int MaxSegments = 8;

    /// <summary>每段至少这么大；小文件（词表）不分段。</summary>
    private const long MinSegmentBytes = 4L * 1024 * 1024;

    /// <summary>
    /// 下载前给每个源取 1 MB 测速，快的排前面；测速失败的排最后但仍会尝试。
    /// 原来固定先连 huggingface.co，只有失败才换镜像，慢但没断时会一直慢下去。
    /// </summary>
    private static async Task<string[]> OrderHostsBySpeedAsync(
        string[] hosts, string pathOnHost, CancellationToken cancellationToken)
    {
        if (hosts.Length == 1) return hosts;

        async Task<double> ProbeAsync(string host)
        {
            using var cts = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
            cts.CancelAfter(TimeSpan.FromSeconds(5));
            var sw = System.Diagnostics.Stopwatch.StartNew();
            long got = 0;
            try
            {
                using var req = new HttpRequestMessage(HttpMethod.Get, host + pathOnHost);
                req.Headers.Range = new System.Net.Http.Headers.RangeHeaderValue(0, 1024 * 1024 - 1);
                using HttpResponseMessage resp = await Http.SendAsync(req, HttpCompletionOption.ResponseHeadersRead, cts.Token);
                if (!resp.IsSuccessStatusCode) return -1;
                await using Stream s = await resp.Content.ReadAsStreamAsync(cts.Token);
                byte[] buf = new byte[64 * 1024];
                int n;
                while (got < 1024 * 1024 && (n = await s.ReadAsync(buf, cts.Token)) > 0) got += n;
            }
            catch (OperationCanceledException) when (!cancellationToken.IsCancellationRequested)
            {
                // 5 秒没测完：按已收到的字节算速度
            }
            catch (HttpRequestException)
            {
                return -1;
            }
            double secs = Math.Max(sw.Elapsed.TotalSeconds, 0.001);
            return got / secs;
        }

        double[] speeds = await Task.WhenAll(hosts.Select(ProbeAsync));
        cancellationToken.ThrowIfCancellationRequested();
        return hosts
            .Select((h, i) => (h, speed: speeds[i]))
            .OrderByDescending(x => x.speed)
            .Select(x => x.h)
            .ToArray();
    }

    private static async Task DownloadFileAsync(
        string url,
        string destPath,
        long expectedSize,
        Action<long>? onBytes,
        CancellationToken cancellationToken,
        bool resumable = false)
    {
        cancellationToken.ThrowIfCancellationRequested();
        if (resumable && ReadTransferState(destPath, expectedSize)?.Done == expectedSize)
        {
            onBytes?.Invoke(expectedSize);
            return;
        }
        if (expectedSize >= MinSegmentBytes * 2 &&
            await TryDownloadSegmentedAsync(url, destPath, expectedSize, onBytes, cancellationToken, resumable))
        {
            return;
        }
        if (resumable) File.Delete(destPath + PartialStateSuffix);
        await DownloadSingleAsync(url, destPath, expectedSize, onBytes, cancellationToken);
        if (resumable && expectedSize > 0)
        {
            long actual = new FileInfo(destPath).Length;
            if (actual != expectedSize)
                throw new InvalidOperationException($"下载不完整：收到 {actual} 字节，应为 {expectedSize} 字节。");
            SegmentState complete = SegmentState.Fresh(expectedSize, 1);
            complete.Pos[0] = expectedSize;
            SaveTransferState(complete, destPath + PartialStateSuffix);
        }
    }

    private static void SaveTransferState(SegmentState state, string path)
    {
        try { state.Save(path); }
        catch (IOException) { }
        catch (UnauthorizedAccessException) { }
    }

    /// <summary>服务器不按 Range 返回 206 时抛出，改走单连接。</summary>
    private sealed class RangeNotSupportedException : Exception
    {
    }

    /// <summary>
    /// 按 Range 分段并行下载到同一个文件的不同位置。每段断线或卡住（StallTimeout 内没有数据）后从断点重连，
    /// 最多重试 3 次。resumable 时把各段进度存在文件旁边，失败、取消或进程被关后再下载从断点接着下。
    /// 服务器不支持分段时返回 false，由调用方改走单连接。
    /// </summary>
    private static async Task<bool> TryDownloadSegmentedAsync(
        string url,
        string destPath,
        long size,
        Action<long>? onBytes,
        CancellationToken cancellationToken,
        bool resumable)
    {
        string statePath = destPath + PartialStateSuffix;
        SegmentState? loaded = resumable ? ReadTransferState(destPath, size) : null;
        bool resume = loaded != null;
        SegmentState state = loaded ?? SegmentState.Fresh(size, (int)Math.Clamp(size / MinSegmentBytes, 1, MaxSegments));
        if (!resume) File.Delete(statePath);
        long done = state.Done;
        if (done > 0) onBytes?.Invoke(done);
        using var cts = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
        object saveLock = new();
        var saveClock = System.Diagnostics.Stopwatch.StartNew();
        void SaveState(bool force)
        {
            if (!resumable) return;
            lock (saveLock)
            {
                if (!force && saveClock.ElapsedMilliseconds < 1000) return;
                saveClock.Restart();
                SaveTransferState(state, statePath);
            }
        }

        bool finished = false;
        using (Microsoft.Win32.SafeHandles.SafeFileHandle handle = File.OpenHandle(
                   destPath, resume ? FileMode.OpenOrCreate : FileMode.Create, FileAccess.Write, FileShare.None,
                   FileOptions.Asynchronous, resume ? 0 : size))
        {
            SaveState(force: true);

            async Task SegmentAsync(int idx)
            {
                long end = state.Ends[idx];
                for (int attempt = 0; ; attempt++)
                {
                    long pos = Interlocked.Read(ref state.Pos[idx]);
                    if (pos > end) return;
                    try
                    {
                        using var req = new HttpRequestMessage(HttpMethod.Get, url);
                        req.Headers.Range = new System.Net.Http.Headers.RangeHeaderValue(pos, end);
                        using HttpResponseMessage resp = await SendWithStallAsync(req, cts.Token);
                        if (resp.StatusCode != System.Net.HttpStatusCode.PartialContent ||
                            resp.Content.Headers.ContentRange?.From != pos ||
                            resp.Content.Headers.ContentRange?.Length is long total && total != size)
                        {
                            if (resp.IsSuccessStatusCode) throw new RangeNotSupportedException();
                            throw new HttpRequestException($"服务器返回 HTTP {(int)resp.StatusCode}");
                        }
                        await using Stream src = await resp.Content.ReadAsStreamAsync(cts.Token);
                        byte[] buffer = new byte[128 * 1024];
                        int read;
                        while (pos <= end && (read = await ReadWithStallAsync(src, buffer, cts.Token)) > 0)
                        {
                            int take = (int)Math.Min(read, end - pos + 1);
                            await RandomAccess.WriteAsync(handle, buffer.AsMemory(0, take), pos, cts.Token);
                            pos += take;
                            Interlocked.Exchange(ref state.Pos[idx], pos);
                            onBytes?.Invoke(Interlocked.Add(ref done, take));
                            SaveState(force: false);
                        }
                        if (pos > end) return;
                        throw new IOException("连接中途断开");
                    }
                    catch (Exception ex) when (ex is HttpRequestException or IOException && attempt < 3 &&
                                               !cts.IsCancellationRequested)
                    {
                        await Task.Delay(TimeSpan.FromSeconds(1 + attempt), cts.Token);
                    }
                }
            }

            var tasks = new List<Task>();
            for (int i = 0; i < state.Starts.Length; i++) tasks.Add(SegmentAsync(i));
            try
            {
                Task all = Task.WhenAll(tasks);
                // 任何一段失败就取消其余各段，不必等它们跑完
                foreach (Task t in tasks)
                {
                    _ = t.ContinueWith(_ => cts.Cancel(), TaskContinuationOptions.OnlyOnFaulted);
                }
                await all;
                finished = true;
            }
            catch when (tasks.Any(t => t.Exception?.InnerException is RangeNotSupportedException) &&
                        !cancellationToken.IsCancellationRequested)
            {
                handle.Dispose();
                File.Delete(destPath);
                File.Delete(statePath);
                return false;
            }
            catch when (cts.IsCancellationRequested && !cancellationToken.IsCancellationRequested)
            {
                // 被兄弟段的失败取消：抛出真正的那个错误
                Exception? first = tasks.Select(t => t.Exception?.InnerException)
                    .FirstOrDefault(e => e is not null and not OperationCanceledException);
                if (first != null) throw first;
                throw;
            }
            finally
            {
                if (!finished) SaveState(force: true);
            }
        }

        if (state.Done != size)
        {
            throw new InvalidOperationException($"下载不完整：收到 {state.Done} 字节，应为 {size} 字节。");
        }
        if (resumable) SaveState(force: true);
        else File.Delete(statePath);
        return true;
    }

    /// <summary>发请求并等响应头，StallTimeout 内没有响应按断线处理（抛 IOException）。</summary>
    private static async Task<HttpResponseMessage> SendWithStallAsync(HttpRequestMessage req, CancellationToken cancellationToken)
    {
        using var t = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
        t.CancelAfter(StallTimeout);
        try
        {
            return await Http.SendAsync(req, HttpCompletionOption.ResponseHeadersRead, t.Token);
        }
        catch (OperationCanceledException) when (!cancellationToken.IsCancellationRequested)
        {
            throw new IOException($"服务器 {StallTimeout.TotalSeconds:0} 秒没有响应");
        }
    }

    /// <summary>读一块数据，StallTimeout 内没收到数据按断线处理（抛 IOException）。</summary>
    private static async Task<int> ReadWithStallAsync(Stream src, Memory<byte> buffer, CancellationToken cancellationToken)
    {
        using var t = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
        t.CancelAfter(StallTimeout);
        try
        {
            return await src.ReadAsync(buffer, t.Token);
        }
        catch (OperationCanceledException) when (!cancellationToken.IsCancellationRequested)
        {
            throw new IOException($"连接 {StallTimeout.TotalSeconds:0} 秒没有收到数据");
        }
    }

    private static async Task DownloadSingleAsync(
        string url,
        string destPath,
        long expectedSize,
        Action<long>? onBytes,
        CancellationToken cancellationToken)
    {
        using var request = new HttpRequestMessage(HttpMethod.Get, url);
        using HttpResponseMessage response = await SendWithStallAsync(request, cancellationToken);
        if (!response.IsSuccessStatusCode)
        {
            throw new HttpRequestException($"服务器返回 HTTP {(int)response.StatusCode}");
        }

        long? declared = response.Content.Headers.ContentLength;
        long total = declared ?? expectedSize;
        await using Stream src = await response.Content.ReadAsStreamAsync(cancellationToken);
        await using var dst = new FileStream(destPath, FileMode.Create, FileAccess.Write, FileShare.None, 128 * 1024, useAsync: true);

        byte[] buffer = new byte[128 * 1024];
        long written = 0;
        int read;
        while ((read = await ReadWithStallAsync(src, buffer, cancellationToken)) > 0)
        {
            await dst.WriteAsync(buffer.AsMemory(0, read), cancellationToken);
            written += read;
            if (total > 0 && written > total * 2 && total > 10_000_000)
            {
                throw new InvalidOperationException("下载文件体积超出预期，已中止。");
            }
            onBytes?.Invoke(written);
        }
        await dst.FlushAsync(cancellationToken);

        // 连接中途断开时 ReadAsync 也可能正常返回 0，必须核对长度，否则半截文件会被当成功。
        if (written == 0)
        {
            throw new InvalidOperationException("下载到的文件是空的。");
        }
        if (declared.HasValue && written != declared.Value)
        {
            throw new InvalidOperationException($"下载不完整：收到 {written} 字节，应为 {declared.Value} 字节。");
        }
    }

    private static void TryDeleteDirectory(string dir)
    {
        try
        {
            if (Directory.Exists(dir)) Directory.Delete(dir, recursive: true);
        }
        catch
        {
            // 下次下载时 CleanupStaleRuns 会再清
        }
    }

    private static async Task<string> ComputeSha256Async(string filePath, CancellationToken cancellationToken)
    {
        await using var stream = new FileStream(filePath, FileMode.Open, FileAccess.Read, FileShare.Read, 1024 * 1024, useAsync: true);
        byte[] hash = await SHA256.HashDataAsync(stream, cancellationToken);
        return Convert.ToHexString(hash).ToLowerInvariant();
    }
}
