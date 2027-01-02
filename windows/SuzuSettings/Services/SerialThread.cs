using System.Collections.Concurrent;

namespace SuzuSettings.Services;

/// <summary>一个一直开着的后台线程，按顺序做排进来的事。给只能在同一个线程上用的原生对象。</summary>
public sealed class SerialThread
{
    private readonly BlockingCollection<Action> _jobs = new();
    private readonly Thread _thread;

    public SerialThread(string name)
    {
        _thread = new Thread(Loop) { IsBackground = true, Name = name };
        _thread.Start();
    }

    private void Loop()
    {
        foreach (Action job in _jobs.GetConsumingEnumerable())
        {
            try { job(); }
            catch { }   // 一件事失败不能让后面的都做不了
        }
    }

    /// <summary>排队，不等。</summary>
    public void Post(Action job) => _jobs.Add(job);

    /// <summary>做完排着的事就结束线程，之后不能再排。</summary>
    public void Finish() => _jobs.CompleteAdding();

    /// <summary>排队并等结果；出错时在调用处抛出。</summary>
    public T Run<T>(Func<T> job)
    {
        if (Thread.CurrentThread == _thread) return job();
        var done = new TaskCompletionSource<T>(TaskCreationOptions.RunContinuationsAsynchronously);
        Post(() =>
        {
            try { done.SetResult(job()); }
            catch (Exception ex) { done.SetException(ex); }
        });
        return done.Task.GetAwaiter().GetResult();
    }
}
