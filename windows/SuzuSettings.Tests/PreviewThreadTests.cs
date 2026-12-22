using SuzuSettings.Models;
using SuzuSettings.Services;
using Xunit;

namespace SuzuSettings.Tests;

public class PreviewThreadTests
{
    [Fact]
    public void Jobs_run_in_order_on_one_other_thread_and_survive_errors()
    {
        var worker = new SerialThread("test");
        var order = new List<int>();
        var threads = new HashSet<int>();
        for (int i = 0; i < 50; i++)
        {
            int n = i;
            worker.Post(() =>
            {
                order.Add(n);
                threads.Add(Environment.CurrentManagedThreadId);
                if (n % 7 == 0) throw new InvalidOperationException();
            });
        }
        Assert.Equal(5, worker.Run(() => 5));
        Assert.Equal(Enumerable.Range(0, 50), order);
        Assert.DoesNotContain(Environment.CurrentManagedThreadId, threads);
        Assert.Single(threads);
        Assert.Throws<InvalidOperationException>(() => worker.Run<int>(() => throw new InvalidOperationException()));
        Assert.Equal(6, worker.Run(() => worker.Run(() => 6)));   // 在自己的线程上不会等自己
    }

    [Fact]
    public void Dpi_drops_until_it_fits_and_is_remembered_for_the_same_content()
    {
        var fit = new FitDpi<string>();
        var tried = new List<uint>();
        uint Draw(string key, uint wanted, uint room)
        {
            tried.Clear();
            return fit.Find(key, wanted, dpi =>
            {
                tried.Add(dpi);
                return (dpi, dpi <= room);
            });
        }
        Assert.Equal(192u, Draw("a", 192, 400));
        Assert.Equal(new uint[] { 192 }, tried);
        Assert.Equal(216u, Draw("b", 384, 220));
        Assert.Equal(new uint[] { 384, 288, 216 }, tried);
        Assert.Equal(216u, Draw("b", 384, 220));
        Assert.Equal(new uint[] { 216 }, tried);
        Assert.Equal(384u, Draw("c", 384, 400));   // 内容变了就从头试
        Assert.Equal(96u, Draw("d", 384, 10));     // 怎样都放不下，停在 96
        Assert.Equal(96u, tried[^1]);
        Assert.Equal(96u, Draw("d", 384, 10));
        Assert.Single(tried);
    }
}
