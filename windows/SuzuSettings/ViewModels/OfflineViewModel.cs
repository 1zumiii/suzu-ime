using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.Services.Offline;

namespace SuzuSettings.ViewModels;

/// <summary>
/// 同步页里的 WebDAV 同步（ime-303），照 macOS 的 OfflineStore。不依赖界面：页面打开时每 5 秒调用一次
/// <see cref="RefreshAsync"/>，状态变了发 <see cref="Changed"/>。离开页面后同步继续做。
/// </summary>
public sealed class OfflineViewModel(OfflineActions actions, IFeedbackService feedback)
{
    private OfflineRunner? _runner;
    private string _shown = "";
    private bool _reading;

    public OfflineActions Actions { get; } = actions;
    /// <summary>null：还没读到。</summary>
    public OfflineState? State { get; private set; }
    public RemoteService? Service { get; private set; } = RemoteService.Load(actions.UserDir);
    public OfflineTask? Working { get; private set; }
    public bool NeedsPassword { get; private set; }
    public bool Auto { get; private set; } = OfflineAuto.Load(actions.UserDir).On;

    public event EventHandler? Changed;
    /// <summary>这些设备的内容还没有合并，等用户决定要不要继续。</summary>
    public event Action<OfflineTask, IReadOnlyList<OfflineDevice>>? Blocked;

    /// <summary>本机没有存地址或密码，例如换了电脑账号。</summary>
    public bool Incomplete => State is { Joined: true, Phase: not OfflinePhase.Moved } && (Service == null || NeedsPassword);

    /// <summary>可以把设置发给别的设备。</summary>
    public bool CanOffer => State is { Joined: true, Phase: not OfflinePhase.Moved } && Service != null && !NeedsPassword;

    private void Notify(bool always = true)
    {
        string now = string.Join("|", State?.Source, State == null ? "" : OfflineText.Detail(State, Auto, DateTimeOffset.Now), Service, Working, NeedsPassword, Auto);
        if (!always && now == _shown) return;   // 没变就不重画，免得关掉开着的菜单
        _shown = now;
        Changed?.Invoke(this, EventArgs.Empty);
    }

    private OfflineState? Read()
    {
        try
        {
            return Actions.Core.State();
        }
        catch (Exception e) when (e is OfflineFailure or System.Text.Json.JsonException)
        {
            return null;
        }
    }

    public async Task RefreshAsync()
    {
        if (_reading) return;
        _reading = true;
        try
        {
            var (state, service, auto) = await Task.Run(() => (Read(), RemoteService.Load(Actions.UserDir), OfflineAuto.Load(Actions.UserDir).On));
            if (state != null) State = state;
            (Service, Auto) = (service, auto);
            Notify(always: false);
        }
        catch (Exception e)
        {
            ErrorLog.Write(nameof(OfflineViewModel), e);
        }
        finally
        {
            _reading = false;
        }
    }

    public void SetAuto(bool on)
    {
        try
        {
            Actions.Change(s => s with { On = on });
            Auto = on;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            feedback.Show(FeedbackSeverity.Error, "设置没有保存", "");
        }
        Notify();
    }

    // ------------------------------------------------------------------ 同步

    public async Task RunAsync(OfflineTask task, bool force = false)
    {
        if (Working != null) return;
        Working = task;
        Notify();
        OfflineOutcome? r = null;
        OfflineState? next = null;
        bool failed = false;
        try
        {
            (r, next) = await Task.Run(() => (Actions.Perform(task, force, x => _runner = x), Read()));
        }
        catch (Exception e)
        {
            ErrorLog.Write(nameof(OfflineViewModel), e);
            failed = true;
        }
        Working = null;
        _runner = null;
        if (next != null) State = next;
        if (failed)
        {
            feedback.Show(FeedbackSeverity.Error, "没有完成，请稍后再试", "");
            Notify();
            return;
        }
        NeedsPassword = r == null;
        Notify();
        if (r == null) return;
        var slots = r.Blocked.Split('\n', StringSplitOptions.RemoveEmptyEntries).ToHashSet();
        if (slots.Count > 0) Blocked?.Invoke(task, (State?.Devices ?? []).Where(d => slots.Contains(d.Slot)).ToList());
        else if (r.Ok) feedback.Show(FeedbackSeverity.Success, OfflineText.Done(task), "");
        else if (r.Busy) Fail(OfflineText.Core(next == null ? OfflineStatus.NoConnection : OfflineStatus.Busy));
        else if (r.Failure == "busy" && r.RetryAfter > 0) Fail($"服务器限制了访问次数，请 {(r.RetryAfter + 59) / 60} 分钟后再试");
        else if (r.Failure != "cancelled" && !r.Moved) Fail(OfflineText.Reason(r.Failure.Length > 0 ? r.Failure : r.Error));
    }

    public void Tell(string what) => feedback.Show(FeedbackSeverity.Success, what, "");

    public void Fail(string why) => feedback.Show(FeedbackSeverity.Error, why, "");

    public void Cancel()
    {
        try
        {
            _runner?.Cancel();
        }
        catch (ObjectDisposedException)
        {
        }
    }

    // ------------------------------------------------------------------ 设置

    public Task<(OfflineDraft Draft, string? Problem)> LocateAsync(OfflineDraft draft) => Task.Run(() => Actions.Locate(draft));

    public async Task<string?> TestAsync(OfflineDraft draft)
    {
        try
        {
            return await Task.Run(() => Actions.Test(draft, x => _runner = x));
        }
        finally
        {
            _runner = null;
        }
    }

    /// <summary>检查并保存，成功后接着同步一次。</summary>
    public async Task<OfflineSetupResult> SetUpAsync(OfflineDraft draft, OfflineSetupKind kind, string code)
    {
        OfflineSetupResult r;
        try
        {
            r = await Task.Run(() => Actions.SetUp(draft, kind, code, x => _runner = x));
        }
        finally
        {
            _runner = null;
        }
        if (r.Problem != null || r.Found) return r;
        Service = RemoteService.Load(Actions.UserDir);
        NeedsPassword = false;
        if (r.Note != null) feedback.Show(FeedbackSeverity.Informational, r.Note, "");
        _ = RunAsync(OfflineTask.Sync);
        return r;
    }

    /// <summary>关掉的一类马上从服务器上拿掉，所以接着同步一次。</summary>
    public async Task SetPartAsync(string part, bool on)
    {
        if (await ActAsync(() => Actions.SetPart(part, on))) await RunAsync(OfflineTask.Sync);
    }

    public Task LeaveAsync() => ActAsync(Actions.Leave);

    private async Task<bool> ActAsync(Action body)
    {
        string? problem = null;
        try
        {
            await Task.Run(body);
        }
        catch (OfflineFailure e)
        {
            problem = OfflineText.Core(e.Status);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            problem = OfflineText.Core(OfflineStatus.Io);
        }
        State = await Task.Run(Read) ?? State;
        Service = RemoteService.Load(Actions.UserDir);
        Notify();   // 没成功时开关要拨回去
        if (problem != null) Fail(problem);
        return problem == null;
    }

    // ------------------------------------------------------------------ 经蓝牙传设置

    /// <summary>准备好要发的内容。发不了时已经提示过原因。</summary>
    public async Task<string?> MakeOfferAsync()
    {
        var (offer, problem) = await Task.Run(Actions.MakeOffer);
        if (offer == null) Fail(problem);
        return offer?.Text;
    }

    /// <summary>看看收到的设置能不能用。不能时已经提示过原因。</summary>
    public async Task<OfflineOffer?> CheckOfferAsync(SyncOffer got)
    {
        if (OfflineOffer.Parse(got.Text) is not { } offer)
        {
            Fail($"“{got.Name}”发来的设置读不了，请把两台设备都更新到最新版本");
            return null;
        }
        try
        {
            if (!await Task.Run(() => Actions.Conflicts(offer))) return offer;
            Fail($"“{got.Name}”发来了 WebDAV 设置，但本机正在用另一个 WebDAV 同步，请先停用");
        }
        catch (OfflineFailure e)
        {
            Fail(OfflineText.Core(e.Status));
        }
        return null;
    }

    /// <summary>读同步码或加入信息，只在用户点了查看或复制时调用。</summary>
    public async Task<string?> SecretAsync(Func<OfflineCore, string> read)
    {
        try
        {
            string s = await Task.Run(() => read(Actions.Core));
            if (s.Length > 0) return s;
            Fail("没有完成，请稍后再试");
        }
        catch (OfflineFailure e)
        {
            Fail(OfflineText.Core(e.Status));
        }
        return null;
    }
}
