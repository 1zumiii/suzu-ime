using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>页面视图模型基类：统一的“忙碌 + 异常转反馈”封装。</summary>
public abstract class PageViewModelBase : ObservableObject
{
    protected PageViewModelBase(IFeedbackService feedback, IBusyService busy)
    {
        Feedback = feedback;
        Busy = busy;
    }

    protected IFeedbackService Feedback { get; }
    protected IBusyService Busy { get; }

    /// <summary>页面被导航到（或用户点击刷新）时调用；异常会转为反馈条，不会向外抛出。</summary>
    public Task ActivateAsync(CancellationToken cancellationToken) =>
        GuardedAsync(() => OnActivateAsync(cancellationToken));

    protected abstract Task OnActivateAsync(CancellationToken cancellationToken);

    /// <summary>执行操作并把意外异常转为错误反馈。取消不视为错误。</summary>
    protected async Task GuardedAsync(Func<Task> body)
    {
        try
        {
            await body();
        }
        catch (OperationCanceledException)
        {
        }
        catch (Exception ex)
        {
            ErrorLog.Write(GetType().Name, ex);
            Feedback.Show(FeedbackSeverity.Error, "操作未能完成", ErrorLog.FirstLine(ex.Message));
        }
    }

    /// <summary>在忙碌状态下执行操作；忙碌计数始终会被释放。</summary>
    protected Task BusyAsync(Func<Task> body) =>
        GuardedAsync(async () =>
        {
            using (Busy.Begin())
            {
                await body();
            }
        });
}
