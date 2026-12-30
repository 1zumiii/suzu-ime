using System.Text.Json.Serialization;

namespace SuzuSettings.Services.Offline;

/// <summary>
/// 自动同步的记录，存在 suzu_sync 里，不含密码。时间是 Unix 秒。设置程序写，SuzuServer 读，
/// 什么时候该同步由那边判断（windows/SuzuServer/src/offline_auto.h）。
/// </summary>
public sealed record OfflineAuto
{
    [JsonPropertyName("on")] public bool On { get; init; } = true;
    /// <summary>上次完整同步。</summary>
    [JsonPropertyName("last")] public double? Last { get; init; }
    /// <summary>上次失败的代号，成功后清空。</summary>
    [JsonPropertyName("failure")] public string Failure { get; init; } = "";
    /// <summary>连续失败几次。</summary>
    [JsonPropertyName("failures")] public int Failures { get; init; }
    /// <summary>这之前不自动重试。</summary>
    [JsonPropertyName("not_before")] public double? NotBefore { get; init; }
    /// <summary>等用户处理，不再自动同步。</summary>
    [JsonPropertyName("needs_user")] public bool NeedsUser { get; init; }
    /// <summary>Uploads 是哪一天的。</summary>
    [JsonPropertyName("day")] public string Day { get; init; } = "";
    /// <summary>当天自动上传了几次。</summary>
    [JsonPropertyName("uploads")] public int Uploads { get; init; }

    public const double Hour = 3600;
    private const string FileName = "offline_auto.json";

    public static OfflineAuto Load(string userDir) => SyncFiles.Read<OfflineAuto>(userDir, FileName) ?? new OfflineAuto();
    public void Save(string userDir) => SyncFiles.Write(userDir, FileName, this);
    public static double Now => DateTimeOffset.UtcNow.ToUnixTimeMilliseconds() / 1000.0;
    public static string DayOf(DateTime d) => $"{d.Year}-{d.Month}-{d.Day}";

    public OfflineAuto Cleared() => this with { Failure = "", Failures = 0, NotBefore = null, NeedsUser = false };
}

/// <summary>同一时间只有一个搬运任务。后开始的任务会让核心作废前一个，所以整个任务期间都要拿着这把锁。进程退出时系统会放开。</summary>
public sealed class OfflineLock : IDisposable
{
    private readonly FileStream _file;
    private OfflineLock(FileStream file) => _file = file;
    public void Dispose() => _file.Dispose();

    private static string Yield(string userDir) => SyncFiles.Path(userDir, "offline_transport.yield");

    /// <summary>别的任务拿着时返回 null。</summary>
    public static OfflineLock? Take(string userDir)
    {
        string path = SyncFiles.Path(userDir, "offline_transport.lock");
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(path)!);
            return new OfflineLock(new FileStream(path, FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None));
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            return null;
        }
    }

    /// <summary>用户的操作优先：请后台任务让路，等它放开。</summary>
    public static OfflineLock? ForUser(string userDir, double seconds = 5)
    {
        double deadline = OfflineAuto.Now + seconds;
        try
        {
            while (true)
            {
                if (Take(userDir) is { } held) return held;
                if (OfflineAuto.Now >= deadline) return null;
                try
                {
                    File.WriteAllText(Yield(userDir), "");
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException)
                {
                }
                Thread.Sleep(100);
            }
        }
        finally
        {
            StopAsking(userDir);
        }
    }

    public static bool IsAsked(string userDir) => File.Exists(Yield(userDir));

    public static void StopAsking(string userDir)
    {
        try
        {
            if (IsAsked(userDir)) File.Delete(Yield(userDir));
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
        }
    }
}

/// <summary>用户填的服务设置，还没有保存。Password 只改别的时可以留空，沿用已存的。</summary>
public sealed record OfflineDraft(string Service = "", string Address = "", string Account = "", string Password = "", bool AllowsHttp = false)
{
    private Uri? Url => RemoteAddress.Normalize(Address);

    [JsonIgnore]
    public RemoteService Remote => new(Service, Url?.AbsoluteUri ?? Address, Account.Trim(), AllowsHttp && UsesHttp);

    public bool UsesHttp => Url?.Scheme == Uri.UriSchemeHttp;
    /// <summary>只有内网才显示 http 开关。没写协议时也显示，可能只有 http 能连上。</summary>
    public bool OffersHttp => (UsesHttp || !Address.Contains("://")) && Url is { } u && RemoteAddress.MayUseHttp(u.Host);

    /// <summary>联网之前就看得出的问题。beforeFinding：地址还没找过，先不管用的是 http 还是 https。</summary>
    public string? Problem(bool hasPassword, bool beforeFinding = false)
    {
        if (string.IsNullOrWhiteSpace(Address)) return "请填写地址";
        if (Url == null) return "地址的格式不对";
        if (string.IsNullOrWhiteSpace(Account)) return "请填写账号";
        if (Password.Length == 0 && !hasPassword) return "请填写密码";
        if (UsesHttp && !OffersHttp) return "只能使用 https 地址";
        if (UsesHttp && !AllowsHttp && !beforeFinding) return "请先允许不加密的连接";
        return null;
    }
}

public enum OfflineSetupKind { Create, CreateAnyway, Join, Edit }

/// <summary>Found：目录里已经有 Suzu 同步。否则 Problem 为 null 表示成功，Note 是要顺带告诉用户的话。</summary>
public sealed record OfflineSetupResult(string? Problem = null, string? Note = null, bool Found = false);

/// <summary>退出码，SuzuServer 照它决定下一步（offline_auto.cpp）。</summary>
public enum OfflineBackground { Done = 0, Failed = 1, Skipped = 2, NeedsUser = 3 }

/// <summary>离线同步的动作（ime-303）：把核心、网络、密码和本机设置合在一起。都会阻塞，在后台线程调用。</summary>
public sealed class OfflineActions(string userDir, OfflineCore core, ISecretStore secrets, RemoteHttpOptions? options = null)
{
    public string UserDir { get; } = userDir;
    public OfflineCore Core { get; } = core;

    public static string DefaultUserDir =>
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Suzu", "rime");

    // ------------------------------------------------------------------ 设置

    public static bool HasPassword(OfflineDraft draft, RemoteService? saved) => saved != null && saved.SecretKey == draft.Remote.SecretKey;

    /// <summary>地址没写全时先找到完整的，不带账号。主机还是用户写的那个，所以找到后可以接着登录。</summary>
    public (OfflineDraft Draft, string? Problem) Locate(OfflineDraft draft, RemoteHttpOptions? quick = null)
    {
        var (url, why) = RemoteFinder.Find(draft.Address, quick);
        if (url == null) return (draft, OfflineText.Reason(why));
        draft = draft with { Address = url.AbsoluteUri };
        return (draft, draft.UsesHttp && !draft.AllowsHttp ? "这个地址只能用不加密的连接，请先允许" : null);
    }

    private (OfflineRunner? Runner, string? Password, string? Problem) Open(OfflineDraft draft, bool known)
    {
        if (draft.Problem(known) is { } problem) return (null, null, problem);
        RemoteService next = draft.Remote;
        if (next.Root is not { } root) return (null, null, "地址的格式不对");
        string? password = draft.Password.Length > 0 ? draft.Password : secrets.Read(next.SecretKey);
        return password == null ? (null, null, "请填写密码") : (new OfflineRunner(next, root, password, Core, options), password, null);
    }

    /// <summary>登录并试一遍读写，什么也不保存。返回问题，没有问题时为 null。</summary>
    public string? Test(OfflineDraft draft, Action<OfflineRunner>? handle = null)
    {
        var (runner, _, problem) = Open(draft, HasPassword(draft, RemoteService.Load(UserDir)));
        if (runner == null) return problem;
        using (runner)
        {
            handle?.Invoke(runner);
            OfflineProbe p = runner.Probe();
            return p.Error.Length == 0 && !runner.IsCancelled ? null : OfflineText.Probe(p);
        }
    }

    /// <summary>检查通过后才保存。用 handle 交出正在做的检查，供界面取消。</summary>
    public OfflineSetupResult SetUp(OfflineDraft draft, OfflineSetupKind kind, string code = "", Action<OfflineRunner>? handle = null)
    {
        RemoteService? saved = RemoteService.Load(UserDir);
        RemoteService next = draft.Remote;
        bool known = HasPassword(draft, saved);
        var (runner, password, problem) = Open(draft, known);
        if (runner == null) return new(problem);
        using (runner)
        {
            using OfflineLock? held = OfflineLock.ForUser(UserDir);
            if (held == null) return new(OfflineText.Core(OfflineStatus.Busy));
            handle?.Invoke(runner);
            OfflineProbe p = runner.Probe();
            if (p.Error.Length > 0 || runner.IsCancelled) return new(OfflineText.Probe(p));
            if (kind == OfflineSetupKind.Create && p.Spaces > 0) return new(Found: true);

            if (draft.Password.Length > 0 && !secrets.Write(next.SecretKey, password!)) return new("密码没能存入 Windows 凭据管理器");
            try
            {
                if (kind == OfflineSetupKind.Join) Core.Join(code);
                else if (kind != OfflineSetupKind.Edit) Core.Create();
            }
            catch (OfflineFailure e) when (e.Status == OfflineStatus.Already)
            {
                // 已经在同步了，只更新服务设置
            }
            catch (OfflineFailure e)
            {
                if (!known) secrets.Remove(next.SecretKey);
                return new(OfflineText.Core(e.Status));
            }
            try
            {
                next.Save(UserDir);
                Change(s => s.Cleared());
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException)
            {
                return new("设置没有保存");
            }
            if (saved != null && saved.SecretKey != next.SecretKey) secrets.Remove(saved.SecretKey);
            return new(Note: p.LeftOver ? "服务器上留下了一个检查用的小文件，可以删除" : null);
        }
    }

    /// <summary>没有服务设置或密码时返回 null。</summary>
    public (OfflineRunner Runner, string Server)? Runner()
    {
        if (RemoteService.Load(UserDir) is not { } s || s.Root is not { } root || secrets.Read(s.SecretKey) is not { } password) return null;
        return (new OfflineRunner(s, root, password, Core, options), s.Identity);
    }

    /// <summary>改核心里的记录时，后台任务要先停下。</summary>
    private void Exclusively(Action body)
    {
        using OfflineLock? held = OfflineLock.ForUser(UserDir);
        if (held == null) throw new OfflineFailure(OfflineStatus.Busy);
        body();
    }

    public void SetPart(string part, bool on) => Exclusively(() => Core.Set(part, on));

    public void Leave()
    {
        Exclusively(Core.Leave);
        if (RemoteService.Load(UserDir) is { } s) secrets.Remove(s.SecretKey);
        RemoteService.Remove(UserDir);
    }

    // ------------------------------------------------------------------ 经蓝牙传设置

    /// <summary>本机正在用的设置，发给另一台设备。发不了时 Offer 为 null。</summary>
    public (OfflineOffer? Offer, string Problem) MakeOffer()
    {
        if (RemoteService.Load(UserDir) is not { } s || RemoteAddress.Normalize(s.Address) is not { } url || secrets.Read(s.SecretKey) is not { } password)
            return (null, "本机没有存 WebDAV 的地址或密码");
        if (RemoteAddress.IsLoopback(url)) return (null, "这个地址只有本机能用，请先在设置里换成局域网地址");
        try
        {
            string code = Core.Code();
            return code.Length > 0 ? (new(s.Service, s.Address, s.Account, password, code, s.AllowsHttp), "") : (null, OfflineText.Core(OfflineStatus.Busy));
        }
        catch (OfflineFailure e)
        {
            return (null, OfflineText.Core(e.Status));
        }
    }

    /// <summary>本机正在用另一个同步。这时不加入，免得两边的内容混在一起。</summary>
    public bool Conflicts(OfflineOffer offer) => Core.State() is { Joined: true, Phase: not OfflinePhase.Moved } && Core.Code() != offer.Code;

    // ------------------------------------------------------------------ 同步

    /// <summary>用户发起的任务。没有服务设置或密码时返回 null。</summary>
    public OfflineOutcome? Perform(OfflineTask task, bool force = false, Action<OfflineRunner>? handle = null)
    {
        if (Runner() is not var (runner, server)) return null;
        using (runner)
        {
            handle?.Invoke(runner);
            OfflineAuto auto = OfflineAuto.Load(UserDir);
            double rest = (auto.NotBefore ?? 0) - OfflineAuto.Now;
            if (auto.Failure == "busy" && rest > 0) return new OfflineOutcome { Failure = "busy", RetryAfter = (int)Math.Ceiling(rest) };
            using OfflineLock? held = OfflineLock.ForUser(UserDir);
            if (held == null) return new OfflineOutcome { Busy = true };
            OfflineOutcome r = runner.Run(task, server, force);
            Record(r);
            return r;
        }
    }

    /// <summary>后台做一次普通同步，由 SuzuServer 启动。</summary>
    public OfflineBackground Background(double limitSeconds = 300)
    {
        using OfflineLock? held = OfflineLock.Take(UserDir);
        if (held == null) return OfflineBackground.Skipped;
        OfflineLock.StopAsking(UserDir);
        OfflineAuto before = OfflineAuto.Load(UserDir);
        if (!before.On || before.NeedsUser || RemoteService.Load(UserDir) == null) return OfflineBackground.Skipped;
        if (Runner() is not var (runner, server))
        {
            Change(s => s with { NotBefore = OfflineAuto.Now + OfflineAuto.Hour });   // 凭据暂时读不了，或用户删了密码
            return OfflineBackground.Failed;
        }
        using (runner)
        {
            bool asked = false;
            DateTimeOffset? uploaded = UploadTime();
            using var over = new ManualResetEventSlim();
            double deadline = OfflineAuto.Now + limitSeconds;
            var watch = new Thread(() =>
            {
                while (!over.Wait(100))
                {
                    asked = OfflineLock.IsAsked(UserDir);
                    if (!asked && OfflineAuto.Now < deadline) continue;
                    runner.Cancel();
                    return;
                }
            }) { IsBackground = true };
            watch.Start();
            OfflineOutcome r = runner.Run(OfflineTask.Sync, server);
            over.Set();
            watch.Join();
            if (r.Failure == "cancelled")
            {
                if (asked) return OfflineBackground.Skipped;
                r = r with { Failure = "network" };
            }
            if (r.Busy) return OfflineBackground.Skipped;
            Record(r, uploaded: UploadTime() != uploaded);
            OfflineAuto after = OfflineAuto.Load(UserDir);
            return after.NeedsUser ? OfflineBackground.NeedsUser
                : after.Failure.Length == 0 && r.Error.Length == 0 ? OfflineBackground.Done : OfflineBackground.Failed;
        }
    }

    private DateTimeOffset? UploadTime()
    {
        try
        {
            return Core.State().Current.FirstOrDefault(d => d.IsSelf)?.Uploaded;
        }
        catch (OfflineFailure)
        {
            return null;
        }
    }

    public void Change(Func<OfflineAuto, OfflineAuto> body) => body(OfflineAuto.Load(UserDir)).Save(UserDir);

    /// <summary>uploaded：自动同步这次上传了。</summary>
    private void Record(OfflineOutcome r, bool uploaded = false)
    {
        if (r.Busy || r.Failure == "cancelled") return;
        double now = OfflineAuto.Now;
        Change(s =>
        {
            if (uploaded)
            {
                string today = OfflineAuto.DayOf(DateTime.Now);
                s = s with { Day = today, Uploads = s.Day == today ? s.Uploads + 1 : 1 };
            }
            if (r.Moved) return s with { Failure = "moved", NeedsUser = true };
            if (r.Failure.Length > 0)
            {
                int wait = RemoteBridge.Retry(r.Failure, r.RetryAfter, s.Failures + 1);
                return s with { Failures = s.Failures + 1, Failure = r.Failure, NeedsUser = wait < 0, NotBefore = wait < 0 ? null : now + wait };
            }
            if (r.Error.Length > 0) return s with { NotBefore = now + 300 };   // 本机的原因，例如服务正在重启
            return s.Cleared() with { Last = now };
        });
    }
}
