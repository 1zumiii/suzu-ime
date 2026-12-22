using System.Diagnostics;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Models;
using SuzuSettings.Views;
using Windows.Foundation;

namespace SuzuSettings.Services;

/// <summary>
/// 点击监视：查“动画在动、但哪里都点不动”。后台线程看鼠标左键，在窗口内容上按下后 1 秒界面还没收到，
/// 就往诊断日志记一行现场：鼠标下是哪个窗口和控件、谁占着鼠标、开着哪些弹出层、消息队列里积着什么。
/// 界面收到了、却送给了别处的控件，也记一行。只记类型和状态，不记文字内容；只看不改，不影响点击。
/// 窗口在前台时才细看，在后台或最小化时只偶尔看一眼前台换成了谁。
/// </summary>
public static class ClickWatch
{
    private const int PollMs = 20, IdleMs = 200, TimeoutMs = 1000, SlackMs = 250, QuietMs = 3000, MaxLines = 60, PopupMs = 200;
    private const double TitleBarHeight = 40;

    private static readonly ClickTracker Tracker = new(TimeoutMs, SlackMs);
    private static readonly ConditionalWeakTable<UIElement, object> Attached = new();
    private static readonly Dictionary<string, long> LastWritten = new();
    private static readonly object Gate = new();
    private static int s_started, s_lines, s_swallowed;
    private static volatile string s_page = "";
    private static string s_back = "一直在前台";   // 最近一次从哪个程序切回来，只在后台线程用
    private static long s_backAt;
    private static DispatcherQueueTimer? s_popups;
    private static bool s_closed;   // 窗口已关，界面线程上不能再读它

    /// <summary>当前页，切页时更新。</summary>
    public static string Page { set => s_page = value; }

    public static void Start(Window window, IntPtr hwnd)
    {
        if (Interlocked.Exchange(ref s_started, 1) != 0) return;
        window.Content.AddHandler(UIElement.PointerPressedEvent,
            new PointerEventHandler((_, e) => OnContentPressed(window, e)), true);
        s_popups = window.DispatcherQueue.CreateTimer();
        s_popups.Interval = TimeSpan.FromMilliseconds(PopupMs);
        s_popups.Tick += (_, _) => { if (HasPopup(window)) Tracker.PopupSeen(RequestLog.NowMs); };
        s_popups.Start();
        window.Closed += (_, _) =>
        {
            s_closed = true;
            s_popups.Stop();
        };
        window.Activated += (_, e) =>
        {
            if (s_closed || e.WindowActivationState == WindowActivationState.Deactivated) s_popups.Stop();
            else s_popups.Start();
        };
        new Thread(() => Run(window, window.DispatcherQueue, hwnd))
        {
            IsBackground = true,
            Name = "SuzuSettings.ClickWatch",
        }.Start();
    }

    // ---------------------------------------------------------------- 后台线程

    private static void Run(Window window, DispatcherQueue ui, IntPtr hwnd)
    {
        int button = GetSystemMetrics(23) != 0 ? 2 : 1;   // SM_SWAPBUTTON：左右键互换时看另一个键
        bool wasDown = true;
        NativePoint at = default;
        (string What, long At)? blocked = null;
        IntPtr front = hwnd;
        while (IsWindow(hwnd))
        {
            Thread.Sleep(front == hwnd ? PollMs : IdleMs);
            try
            {
                short s = GetAsyncKeyState(button);
                bool down = s < 0;
                long now = RequestLog.NowMs;
                IntPtr top = GetForegroundWindow();
                if (top != front && top != IntPtr.Zero)
                {
                    if (top == hwnd)
                    {
                        GetWindowThreadProcessId(front, out uint from);
                        s_back = ProcessName(from);
                        s_backAt = now;
                    }
                    front = top;
                    // 刚切过来的这一下按得多早说不准，不算；从下一次按下开始看
                    wasDown = true;
                }
                bool pressed = front == hwnd && !wasDown && (down || (s & 1) != 0);
                wasDown = down;
                if (pressed && GetCursorPos(out NativePoint p))
                {
                    switch (Locate(hwnd, p, out string what))
                    {
                        case Spot.Content:
                            at = p;
                            Tracker.Down(now);
                            break;
                        case Spot.Blocked:
                            blocked = (what, now);
                            break;
                    }
                }
                // 点了挡在前面的窗口，1 秒后前台仍是设置窗口，说明那个窗口没有接手
                if (blocked is { } b && now - b.At >= TimeoutMs)
                {
                    if (GetForegroundWindow() == hwnd) Write("click-blocked", $"{b.What}｜页 {s_page}");
                    blocked = null;
                }
                if (Tracker.Check(now) is int lost)
                {
                    string native = DescribeNative(hwnd, at);
                    NativePoint point = at;
                    long pressedMs = now - TimeoutMs;
                    if (!ui.TryEnqueue(DispatcherQueuePriority.High, () => OnLost(window, hwnd, point, pressedMs, lost, native))) return;
                }
            }
            catch (Exception ex)
            {
                Write("click-watch", ErrorLog.FirstLine(ex.Message));
            }
        }
    }

    private enum Spot { Elsewhere, Content, Blocked }

    private static Spot Locate(IntPtr hwnd, NativePoint p, out string what)
    {
        what = "";
        NativePoint c = p;
        if (!IsWindowVisible(hwnd) || IsIconic(hwnd) || !ScreenToClient(hwnd, ref c) || !GetClientRect(hwnd, out NativeRect r)) return Spot.Elsewhere;
        double scale = Math.Max(96, GetDpiForWindow(hwnd)) / 96.0;
        // 标题栏和窗口边缘归系统处理，界面本来就收不到
        if (c.X < 8 || c.X >= r.Right - 8 || c.Y < TitleBarHeight * scale || c.Y >= r.Bottom - 8) return Spot.Elsewhere;
        bool front = GetForegroundWindow() == hwnd;
        if (!IsWindowEnabled(hwnd))
        {
            IntPtr dialog = GetWindow(hwnd, 6);   // GW_ENABLEDPOPUP：文件选择器等开着时，禁用是正常的
            if (!front || (dialog != IntPtr.Zero && dialog != hwnd)) return Spot.Elsewhere;
            what = "窗口被禁用";
            return Spot.Blocked;
        }
        IntPtr hit = WindowFromPoint(p);
        if (GetAncestor(hit, 2) == hwnd) return Spot.Content;
        GetWindowThreadProcessId(hit, out uint pid);
        if (!front || pid == Environment.ProcessId) return Spot.Elsewhere;   // 自己的下拉框、菜单是独立窗口
        what = $"被别的窗口挡住：{ClassOf(hit)}（{ProcessName(pid)}）";
        return Spot.Blocked;
    }

    private static string DescribeNative(IntPtr hwnd, NativePoint p)
    {
        var g = new GuiThreadInfo { Size = Marshal.SizeOf<GuiThreadInfo>() };
        GetGUIThreadInfo(GetWindowThreadProcessId(hwnd, out _), ref g);
        string keys = string.Join("+", new (int Key, string Name)[]
                { (0x25, "左"), (0x26, "上"), (0x27, "右"), (0x28, "下"), (0x10, "Shift"), (0x11, "Ctrl"), (0x12, "Alt"), (0x5B, "Win"), (0x02, "右键"), (0x04, "中键") }
            .Where(k => GetAsyncKeyState(k.Key) < 0).Select(k => k.Name));
        return $"窗口 {ClassOf(WindowFromPoint(p))}，占用鼠标 {ClassOf(g.Capture)}，焦点 {ClassOf(g.Focus)}，" +
               $"前台 {(GetForegroundWindow() == hwnd ? "是" : "否")}，菜单标志 {g.Flags:X}，按住 {(keys.Length > 0 ? keys : "无")}，" +
               (s_backAt == 0 ? s_back : $"{(RequestLog.NowMs - s_backAt) / 1000.0:0.0} 秒前从 {s_back} 切回");
    }

    // ---------------------------------------------------------------- 界面线程

    private static void OnLost(Window window, IntPtr hwnd, NativePoint p, long pressedMs, int lost, string native)
    {
        if (s_closed) return;
        try
        {
            // 弹出层不在窗口内容里，第一次点到时才接上监听；接上之后再丢才算
            if (AttachPopups(window) || Tracker.ClosedPopup(pressedMs, HasPopup(window)))
            {
                Tracker.Forgive();
                return;
            }
            uint queue = GetQueueStatus(0x04FF) >> 16;
            ScreenToClient(hwnd, ref p);
            double scale = window.Content.XamlRoot?.RasterizationScale ?? 1.0;
            var hits = VisualTreeHelper.FindElementsInHostCoordinates(new Point(p.X / scale, p.Y / scale), window.Content).Take(4).ToList();
            object? focus = window.Content.XamlRoot is { } root ? FocusManager.GetFocusedElement(root) : null;
            Write("click-lost", $"连续 {lost} 次｜页 {s_page}｜{native}｜队列 {queue:X}｜" +
                $"控件 {(hits.Count > 0 ? string.Join(" < ", hits.Select(NameOf)) : "空白")}｜" +
                $"焦点控件 {(focus as UIElement is { } f ? NameOf(f) : "无")}｜{PopupGuard.Describe(window)}");
        }
        catch (Exception ex)
        {
            Write("click-lost", $"连续 {lost} 次｜页 {s_page}｜{native}｜{ErrorLog.FirstLine(ex.Message)}");
        }
    }

    private static void OnContentPressed(Window window, PointerRoutedEventArgs e)
    {
        s_swallowed = 0;
        Received();
        try
        {
            if (e.OriginalSource is not UIElement source || VisualTreeHelper.GetParent(source) is null) return;
            UIElement? top = VisualTreeHelper.FindElementsInHostCoordinates(e.GetCurrentPoint(null).Position, window.Content).FirstOrDefault();
            // 别的控件占着鼠标时，按下会送给它，而不是鼠标下面的控件
            if (top is null || IsWithin(top, source) || IsWithin(source, top)) return;
            Write("click-astray", $"鼠标下是 {NameOf(top)}，送给了 {NameOf(source)}｜页 {s_page}｜{PopupGuard.Describe(window)}");
        }
        catch (Exception ex)
        {
            Write("click-watch", ErrorLog.FirstLine(ex.Message));
        }
    }

    private static void Received()
    {
        if (Tracker.Received(RequestLog.NowMs) is { } back)
            Write("click-back", $"恢复，丢了 {back.Lost} 次，距第一次 {back.Ms} ms");
    }

    /// <summary>有没有菜单、浮出层开着；悬停提示不算，它不接点击。</summary>
    private static bool HasPopup(Window window) =>
        window.Content?.XamlRoot is { } root &&
        VisualTreeHelper.GetOpenPopupsForXamlRoot(root).Any(p => p.Child is not (null or ToolTip));

    private static bool AttachPopups(Window window)
    {
        bool added = false;
        if (window.Content.XamlRoot is not { } root) return false;
        foreach (var popup in VisualTreeHelper.GetOpenPopupsForXamlRoot(root))
        {
            if (popup.Child is not { } child || Attached.TryGetValue(child, out _)) continue;
            Attached.Add(child, new object());
            child.AddHandler(UIElement.PointerPressedEvent, new PointerEventHandler((_, e) => OnPopupPressed(window, child, e)), true);
            added = true;
        }
        return added;
    }

    /// <summary>没有对话框，却连着两次点在弹出层的底子上：多半有一层看不见的东西盖着。</summary>
    private static void OnPopupPressed(Window window, UIElement child, PointerRoutedEventArgs e)
    {
        Received();
        if (AppDialog.Current is not null || !ReferenceEquals(e.OriginalSource, child))
        {
            s_swallowed = 0;
            return;
        }
        if (++s_swallowed >= 2) Write("click-swallowed", $"连续 {s_swallowed} 次被弹出层 {NameOf(child)} 接走｜页 {s_page}｜{PopupGuard.Describe(window)}");
    }

    private static bool IsWithin(DependencyObject node, DependencyObject ancestor)
    {
        for (DependencyObject? n = node; n != null; n = VisualTreeHelper.GetParent(n))
        {
            if (ReferenceEquals(n, ancestor) || n.Equals(ancestor)) return true;
        }
        return false;
    }

    private static string NameOf(UIElement e)
    {
        string name = (e as FrameworkElement)?.Name ?? "";
        bool off = e is Microsoft.UI.Xaml.Controls.Control { IsEnabled: false };
        return e.GetType().Name + (name.Length > 0 ? "#" + name : "") + (off ? "（禁用）" : "");
    }

    // ---------------------------------------------------------------- 日志

    private static void Write(string kind, string message)
    {
        lock (Gate)
        {
            long now = RequestLog.NowMs;
            if (LastWritten.TryGetValue(kind, out long last) && now - last < QuietMs) return;
            if (s_lines >= MaxLines) return;
            s_lines++;
            LastWritten[kind] = now;
        }
        DiagnosticsLog.Write(kind, message);
    }

    private static string ClassOf(IntPtr h)
    {
        if (h == IntPtr.Zero) return "无";
        var name = new StringBuilder(128);
        return GetClassName(h, name, name.Capacity) > 0 ? name.ToString() : h.ToString("X");
    }

    private static string ProcessName(uint pid)
    {
        try
        {
            using Process p = Process.GetProcessById((int)pid);
            return p.ProcessName;
        }
        catch
        {
            return pid.ToString();
        }
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct NativePoint { public int X, Y; }

    [StructLayout(LayoutKind.Sequential)]
    private struct NativeRect { public int Left, Top, Right, Bottom; }

    [StructLayout(LayoutKind.Sequential)]
    private struct GuiThreadInfo
    {
        public int Size;
        public uint Flags;
        public IntPtr Active, Focus, Capture, MenuOwner, MoveSize, Caret;
        public NativeRect CaretRect;
    }

    [DllImport("user32.dll")] private static extern short GetAsyncKeyState(int key);
    [DllImport("user32.dll")] private static extern int GetSystemMetrics(int index);
    [DllImport("user32.dll")] private static extern bool GetCursorPos(out NativePoint p);
    [DllImport("user32.dll")] private static extern IntPtr WindowFromPoint(NativePoint p);
    [DllImport("user32.dll")] private static extern IntPtr GetAncestor(IntPtr h, uint flags);
    [DllImport("user32.dll")] private static extern IntPtr GetWindow(IntPtr h, uint command);
    [DllImport("user32.dll")] private static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] private static extern bool ScreenToClient(IntPtr h, ref NativePoint p);
    [DllImport("user32.dll")] private static extern bool GetClientRect(IntPtr h, out NativeRect r);
    [DllImport("user32.dll")] private static extern bool IsWindow(IntPtr h);
    [DllImport("user32.dll")] private static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] private static extern bool IsWindowEnabled(IntPtr h);
    [DllImport("user32.dll")] private static extern bool IsIconic(IntPtr h);
    [DllImport("user32.dll")] private static extern uint GetDpiForWindow(IntPtr h);
    [DllImport("user32.dll")] private static extern uint GetQueueStatus(uint flags);
    [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] private static extern bool GetGUIThreadInfo(uint thread, ref GuiThreadInfo info);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern int GetClassName(IntPtr h, StringBuilder name, int size);
}
