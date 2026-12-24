using SuzuSettings.Models;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

public class ShellViewModelTests
{
    private readonly FakeSettingsService _service = new();

    [Fact]
    public async Task Refresh_status_sets_badge_and_warns_when_disconnected()
    {
        var shell = new ShellViewModel(_service);

        await shell.RefreshStatusAsync();
        Assert.Equal("服务在线", shell.ConnectionBadge);
        Assert.NotNull(shell.CurrentStatus);
        Assert.False(shell.IsBusy);

        _service.Status = (ControlStatus.ConnectFailed, null);
        await shell.RefreshStatusAsync();

        Assert.Equal("服务未连接", shell.ConnectionBadge);
        Assert.Null(shell.CurrentStatus);
        Assert.True(shell.IsFeedbackOpen);
        Assert.Equal(FeedbackSeverity.Warning, shell.FeedbackSeverity);
        Assert.Equal("输入法服务未运行", shell.FeedbackTitle);
    }

    [Fact]
    public async Task Offline_warning_survives_page_switch_and_page_feedback_is_a_toast()
    {
        var shell = new ShellViewModel(_service);
        var page = new ProbePage(shell, shell);
        shell.RegisterSections(new[] { new NavSection("p", "页", "s", page) });

        _service.Status = (ControlStatus.ConnectFailed, null);
        await shell.RefreshStatusAsync();
        await shell.SelectSectionAsync("p");
        Assert.True(shell.IsFeedbackOpen);
        Assert.Equal("输入法服务未运行", shell.FeedbackTitle);

        _service.Status = (ControlStatus.Ok, FakeSettingsService.Info("writer"));
        await shell.RefreshStatusAsync();
        shell.Show(FeedbackSeverity.Success, "页面提示", "");
        Assert.Equal("页面提示", shell.ToastText);
        Assert.Equal(1, shell.ToastSerial);
        await shell.SelectSectionAsync("p");
        Assert.False(shell.IsFeedbackOpen);
    }

    [Fact]
    public async Task Read_only_role_shows_session_badge()
    {
        _service.Status = (ControlStatus.Ok, FakeSettingsService.Info("reader"));
        var shell = new ShellViewModel(_service);

        await shell.RefreshStatusAsync();

        Assert.Equal("只读会话", shell.ConnectionBadge);
    }

    [Fact]
    public void Busy_is_reference_counted()
    {
        var shell = new ShellViewModel(_service);
        IDisposable a = shell.Begin();
        IDisposable b = shell.Begin();
        Assert.True(shell.IsBusy);
        Assert.False(shell.RefreshCommand.CanExecute(null));

        a.Dispose();
        a.Dispose();
        Assert.True(shell.IsBusy);

        b.Dispose();
        Assert.False(shell.IsBusy);
        Assert.True(shell.RefreshCommand.CanExecute(null));
    }

    [Fact]
    public async Task Selecting_a_section_sets_title_page_and_cancels_previous_activation()
    {
        var shell = new ShellViewModel(_service);
        var slow = new ProbePage(shell, shell) { WaitForGate = true };
        var fast = new ProbePage(shell, shell);
        shell.RegisterSections(new[]
        {
            new NavSection("slow", "慢页", "s", slow),
            new NavSection("fast", "快页", "f", fast),
        });

        Task first = shell.SelectSectionAsync("slow");
        Assert.Same(slow, shell.CurrentPage);
        Assert.Equal("慢页", shell.PageTitle);

        await shell.SelectSectionAsync("fast");
        Assert.Same(fast, shell.CurrentPage);

        slow.Gate.SetResult();
        await first;
        Assert.True(slow.WasCanceled);
        Assert.False(fast.WasCanceled);
    }

    [Fact]
    public async Task Page_exception_during_activation_becomes_feedback()
    {
        var shell = new ShellViewModel(_service);
        var boom = new ProbePage(shell, shell) { Throw = new InvalidOperationException("加载失败") };
        shell.RegisterSections(new[] { new NavSection("boom", "t", "s", boom) });

        await shell.SelectSectionAsync("boom");

        Assert.Equal(FeedbackSeverity.Error, shell.ToastSeverity);
        Assert.Contains("加载失败", shell.ToastText);
        Assert.False(shell.IsFeedbackOpen);   // 一次性的操作提示走浮动通知，不占横幅
    }

    private sealed class ProbePage : PageViewModelBase
    {
        public ProbePage(Services.IFeedbackService feedback, Services.IBusyService busy) : base(feedback, busy) { }

        public TaskCompletionSource Gate { get; } = new();
        public bool WaitForGate { get; init; }
        public bool WasCanceled { get; private set; }
        public Exception? Throw { get; init; }

        protected override async Task OnActivateAsync(CancellationToken cancellationToken)
        {
            if (Throw != null) throw Throw;
            if (WaitForGate) await Gate.Task;
            WasCanceled = cancellationToken.IsCancellationRequested;
        }
    }
}
