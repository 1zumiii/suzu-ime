using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Models;
using SuzuSettings.Views;

namespace SuzuSettings.Services;

/// <summary>
/// 遮罩巡检：界面线程每 2 秒看一眼开着的弹出层。对话框开着却看不见、或已不归 AppDialog 管时，
/// 它的遮罩会挡住整个窗口（界面线程空闲，看门狗抓不到）。连续两次这样就记日志并关掉它。
/// </summary>
public static class PopupGuard
{
    private const int IntervalMs = 2000;
    private static readonly StuckDialogDetector Detector = new();
    private static DispatcherQueueTimer? s_timer;

    public static void Start(Window window)
    {
        if (s_timer != null) return;
        s_timer = window.DispatcherQueue.CreateTimer();
        s_timer.Interval = TimeSpan.FromMilliseconds(IntervalMs);
        s_timer.IsRepeating = true;
        s_timer.Tick += (_, _) => Check(window);
        s_timer.Start();
        window.Closed += (_, _) => s_timer.Stop();   // 关掉的窗口不能再读，读了会让进程崩溃
    }

    /// <summary>一行描述当前开着的弹出层，切页时写进日志。</summary>
    public static string Describe(Window window)
    {
        IReadOnlyList<Popup> popups = OpenPopups(window);
        if (popups.Count == 0) return "无弹出层";
        return string.Join("，", popups.Select(p => FindDialog(p) is { } d
            ? $"对话框“{AppDialog.TitleOf(d)}”{(IsShown(d) ? "" : "（未显示）")}"
            : p.Child?.GetType().Name ?? "空弹出层"));
    }

    private static void Check(Window window)
    {
        try
        {
            var dialogs = new List<(ContentDialog Dialog, Popup Popup)>();
            foreach (Popup p in OpenPopups(window))
            {
                if (FindDialog(p) is { } d) dialogs.Add((d, p));
            }
            var stuck = Detector.Observe(dialogs.Select(x =>
                ((object)x.Dialog, ReferenceEquals(x.Dialog, AppDialog.Current), IsShown(x.Dialog))));
            foreach (var (obj, reason) in stuck)
            {
                var (dialog, popup) = dialogs.First(x => ReferenceEquals(x.Dialog, obj));
                DiagnosticsLog.Write("dialog-stuck",
                    $"对话框“{AppDialog.TitleOf(dialog)}”{reason}，遮罩挡住窗口，已强制关闭" +
                    $"（{dialog.ActualWidth:0}×{dialog.ActualHeight:0}，{dialog.Visibility}）");
                dialog.Hide();
                popup.IsOpen = false;
            }
        }
        catch (Exception ex)
        {
            DiagnosticsLog.Write("popup-guard", ErrorLog.FirstLine(ex.Message));
        }
    }

    private static IReadOnlyList<Popup> OpenPopups(Window window) =>
        window.Content?.XamlRoot is { } root ? VisualTreeHelper.GetOpenPopupsForXamlRoot(root) : Array.Empty<Popup>();

    private static bool IsShown(ContentDialog d) =>
        d.Visibility == Visibility.Visible && d.ActualWidth > 0 && d.ActualHeight > 0;

    /// <summary>弹出层里的对话框：本身就是，或在前几层子元素里。</summary>
    private static ContentDialog? FindDialog(Popup popup)
    {
        if (popup.Child is ContentDialog direct) return direct;
        return popup.Child is DependencyObject child ? Search(child, 3) : null;

        static ContentDialog? Search(DependencyObject node, int depth)
        {
            if (node is ContentDialog d) return d;
            if (depth == 0) return null;
            int n = VisualTreeHelper.GetChildrenCount(node);
            for (int i = 0; i < n; i++)
            {
                if (Search(VisualTreeHelper.GetChild(node, i), depth - 1) is { } found) return found;
            }
            return null;
        }
    }
}
