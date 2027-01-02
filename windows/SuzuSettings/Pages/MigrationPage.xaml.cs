using Microsoft.UI.Dispatching;
using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Navigation;
using SuzuSettings.Views;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Pages;

/// <summary>
/// “同步与迁移”页。上半部分是设备同步（ime-201），照 macOS 的 SyncView：本机、已配对的设备（每台一张卡片，
/// 同步选项默认折叠）、附近的设备（开关默认关）。同步服务在 SuzuServer 里，本页打开时每秒读一次状态，
/// 状态变了才重画。下半部分是从小狼毫迁移，收在折叠面板里。
/// </summary>
public sealed partial class MigrationPage : Page
{
    private DispatcherQueueTimer? _timer;
    private readonly HashSet<string> _expanded = new();
    private readonly Dictionary<string, bool> _asHost = new();   // 附近设备的“本机角色”选择，默认主机
    private ContentDialog? _pairDialog;
    private string _pairDialogPeer = "";
    private bool _dialogOpen;

    public MigrationPage()
    {
        InitializeComponent();
    }

    public MigrationViewModel? ViewModel { get; private set; }

    private SyncViewModel? Sync => ViewModel?.Sync;

    protected override void OnNavigatedTo(NavigationEventArgs e)
    {
        base.OnNavigatedTo(e);
        ViewModel = e.Parameter as MigrationViewModel;
        Bindings.Update();
        if (Sync != null)
        {
            Sync.StateChanged += OnSyncStateChanged;
            Sync.PropertyChanged += OnSyncPropertyChanged;
            // 卡片在代码里拼，颜色不会随主题自动换：切换外观后按新主题重画
            ActualThemeChanged += (_, _) => { Render(); RenderOffline(); };
            Render();
            _ = Sync.AppearAsync();
            _timer = DispatcherQueue.CreateTimer();
            _timer.Interval = TimeSpan.FromSeconds(1);
            _timer.Tick += (_, _) =>
            {
                _ = Sync?.RefreshAsync();
                TickOffline();
            };
            _timer.Start();
            OpenOffline();
        }
    }

    // Frame 每次导航都会新建页面，而视图模型是同一个。离开时停掉 x:Bind 的监听，
    // 否则已卸载的旧页面仍会响应视图模型的变更（外观页因此出现过越界崩溃）。
    protected override void OnNavigatedFrom(NavigationEventArgs e)
    {
        _timer?.Stop();
        _timer = null;
        if (Sync != null)
        {
            Sync.StateChanged -= OnSyncStateChanged;
            Sync.PropertyChanged -= OnSyncPropertyChanged;
            CloseOffline();
        }
        _pairDialog?.Hide();
        Bindings.StopTracking();
        base.OnNavigatedFrom(e);
    }

    private void OnSyncStateChanged(object? sender, EventArgs e)
    {
        if (_timer != null) _timer.Interval = TimeSpan.FromMilliseconds(Sync?.State.Busy.Count > 0 ? 200 : 1000);
        Render();
        UpdatePairDialog();
    }

    private void OnSyncPropertyChanged(object? sender, System.ComponentModel.PropertyChangedEventArgs e)
    {
        if (e.PropertyName == nameof(SyncViewModel.Notice)) Render();
    }

    // ------------------------------------------------------------------ 画界面

    private void Render()
    {
        s_theme = PageTheme;
        SyncViewModel? vm = Sync;
        SyncHost.Children.Clear();
        if (vm == null) return;
        SyncState s = vm.State;

        SyncHost.Children.Add(SectionTitle("设备同步"));
        if (!vm.Available)
        {
            SyncHost.Children.Add(Card(Caption(vm.Error)));
            return;
        }

        // 本机
        var self = new StackPanel { Spacing = 4 };
        self.Children.Add(Row(new TextBlock { Text = "设备名称", VerticalAlignment = VerticalAlignment.Center },
            new TextBlock { Text = s.Name, Foreground = Brush("TextFillColorSecondaryBrush"), VerticalAlignment = VerticalAlignment.Center }));
        if (s.Busy.Count == 0 && vm.Notice.Length > 0) self.Children.Add(Caption(vm.Notice));
        if (s.BluetoothOff)
        {
            self.Children.Add(Divider(new Thickness(0, 8, 0, 8)));
            var open = new Button { Content = "蓝牙设置" };
            open.Click += (_, _) => _ = Windows.System.Launcher.LaunchUriAsync(new Uri("ms-settings:bluetooth"));
            self.Children.Add(Row(new TextBlock { Text = "蓝牙已关闭，打开后可以同步", VerticalAlignment = VerticalAlignment.Center }, open));
        }
        SyncHost.Children.Add(Card(self));

        // 已配对的设备
        SyncHost.Children.Add(SectionTitle("已配对的设备"));
        if (s.Peers.Count == 0)
        {
            var empty = Caption("暂无已配对的设备");
            empty.HorizontalAlignment = HorizontalAlignment.Center;
            empty.Margin = new Thickness(0, 10, 0, 10);
            SyncHost.Children.Add(Card(empty));
        }
        for (int i = 0; i < s.Peers.Count; i++)
        {
            UIElement card = PeerCard(vm, s.Peers[i]);
            if (i > 0) ((FrameworkElement)card).Margin = new Thickness(0, 10, 0, 0);
            SyncHost.Children.Add(card);
        }

        // 附近的设备
        SyncHost.Children.Add(SectionTitle("附近的设备"));
        SyncHost.Children.Add(NearbyCard(vm, s));
        if (!s.NearbyOn) return;
        var foot = Caption("两台设备都要使用 3.0 或更高版本，并打开同步页面。");
        foot.Margin = new Thickness(16, 10, 16, 0);
        SyncHost.Children.Add(foot);
    }

    private UIElement PeerCard(SyncViewModel vm, SyncPeer p)
    {
        var root = new StackPanel { Spacing = 0 };

        // 第一行：图标、名称与角色、状态；右边“立即同步”
        var head = new Grid { ColumnSpacing = 12 };
        head.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        head.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        head.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        var icon = new FontIcon { Glyph = Glyph(p.Platform), FontSize = 20, Foreground = Brush("AccentTextFillColorPrimaryBrush"), VerticalAlignment = VerticalAlignment.Center };
        head.Children.Add(icon);
        var title = new StackPanel { Spacing = 2, VerticalAlignment = VerticalAlignment.Center };
        var nameRow = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6 };
        nameRow.Children.Add(new TextBlock { Text = p.Name.Length > 0 ? p.Name : p.Id, VerticalAlignment = VerticalAlignment.Center });
        nameRow.Children.Add(RoleBadge(p.Host));
        title.Children.Add(nameRow);
        title.Children.Add(Caption(SyncViewModel.StatusText(p, vm.IsLinked(p), DateTimeOffset.Now)));
        Grid.SetColumn(title, 1);
        head.Children.Add(title);
        UIElement action;
        if (vm.State.Busy.Contains(p.Id))
        {
            var busy = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, VerticalAlignment = VerticalAlignment.Center };
            busy.Children.Add(new ProgressRing { IsActive = true, Width = 16, Height = 16 });
            busy.Children.Add(Caption(vm.State.Progress.GetValueOrDefault(p.Id) switch
            {
                "connect" => "正在连接…",
                "offer" => "正在发送…",
                "prepare" => "正在准备数据…",
                "transfer" => "正在传输…",
                "merge" => "正在合并数据…",
                "wait" => "等待对方完成…",
                _ => "正在同步…",
            }));
            action = busy;
        }
        else
        {
            var btn = new Button { Content = "立即同步", VerticalAlignment = VerticalAlignment.Center, IsEnabled = vm.IsLinked(p) };
            btn.Click += (_, _) => _ = vm.SyncNowAsync(p.Id);
            action = btn;
        }
        Grid.SetColumn((FrameworkElement)action, 2);
        head.Children.Add(action);
        root.Children.Add(head);

        // 同步选项（默认折叠，点整行展开）
        bool open = _expanded.Contains(p.Id);
        root.Children.Add(Divider(new Thickness(0, 12, 0, 0)));
        var optHead = new Grid { Padding = new Thickness(0, 10, 0, 10), Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent) };
        optHead.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        optHead.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        optHead.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        optHead.Children.Add(new TextBlock { Text = "同步选项", VerticalAlignment = VerticalAlignment.Center });
        var summary = Caption(SyncViewModel.OptionsSummary(p));
        summary.VerticalAlignment = VerticalAlignment.Center;
        summary.Margin = new Thickness(0, 0, 10, 0);
        Grid.SetColumn(summary, 1);
        optHead.Children.Add(summary);
        var chevron = new FontIcon { Glyph = open ? "" : "", FontSize = 12, VerticalAlignment = VerticalAlignment.Center };
        Grid.SetColumn(chevron, 2);
        optHead.Children.Add(chevron);
        optHead.Tapped += (_, _) =>
        {
            if (!_expanded.Remove(p.Id)) _expanded.Add(p.Id);
            Render();
        };
        AutomationName(optHead, "同步选项");
        root.Children.Add(optHead);
        if (open)
        {
            root.Children.Add(Divider());
            root.Children.Add(ToggleRow("同步词频", "", p.Userdb, on => vm.SetUserdbAsync(p.Id, on)));
            root.Children.Add(Divider());
            root.Children.Add(ToggleRow("同步小黑屋", "包括删词、隐藏与置顶", p.Cold, on => vm.SetColdAsync(p.Id, on)));
            root.Children.Add(Divider());
            root.Children.Add(ToggleRow("同步最近用词", "", p.Recent, on => vm.SetRecentAsync(p.Id, on)));
            root.Children.Add(ToggleRow("同步候选映射", "删除的映射也会同步", p.Mapping, on => vm.SetMappingAsync(p.Id, on)));
            root.Children.Add(Divider());
            if (p.Host)
            {
                root.Children.Add(ToggleRow("同步配置到对方", $"本机是主机，本机的配置会整份覆盖 {p.Name}", p.Config, on => vm.SetConfigAsync(p.Id, on)));
            }
            else
            {
                var row = Row(new TextBlock { Text = "同步配置", VerticalAlignment = VerticalAlignment.Center }, Caption($"由主机 {p.Name} 决定"));
                row.Padding = new Thickness(0, 10, 0, 10);
                root.Children.Add(row);
            }
        }

        // 解除配对，右边是“更多”
        root.Children.Add(Divider());
        Brush critical = Brush("SystemFillColorCriticalBrush");
        var forget = new HyperlinkButton
        {
            Content = "解除配对",
            Foreground = critical,
            // 悬停底色四周留白，再用负外边距让文字和上面的“同步选项”左对齐
            Padding = new Thickness(8, 4, 8, 4),
            Margin = new Thickness(-8, 0, 0, 0),
            HorizontalAlignment = HorizontalAlignment.Left,
            VerticalAlignment = VerticalAlignment.Center,
        };
        // 只设 Foreground 时，悬停、按下会换回超链接默认的主题色
        forget.Resources["HyperlinkButtonForegroundPointerOver"] = critical;
        forget.Resources["HyperlinkButtonForegroundPressed"] = critical;
        forget.Click += async (_, _) => await ConfirmForgetAsync(vm, p);
        FrameworkElement last = PeerMore(vm, p) is { } more ? Row(forget, more) : forget;
        var foot = new Border { Child = last, Margin = new Thickness(0, 4, 0, 0) };
        root.Children.Add(foot);
        return Card(root);
    }

    private UIElement NearbyCard(SyncViewModel vm, SyncState s)
    {
        var root = new StackPanel { Spacing = 0 };
        root.Children.Add(ToggleRow("发现附近的设备", "通过蓝牙连接，不需要网络。关闭后本机不会被发现", s.NearbyOn, on => vm.SetNearbyAsync(on), padTop: false));
        if (!s.NearbyOn)
        {
            ((Grid)root.Children[0]).Padding = new Thickness(0);
            return Card(root);
        }
        root.Children.Add(Divider(new Thickness(0, 0, 0, 8)));
        var paired = s.Peers.Select(p => p.Id).ToHashSet();
        var others = s.Nearby.Where(n => !paired.Contains(n.Id)).ToList();
        foreach (SyncNearby n in others)
        {
            var row = new Grid { ColumnSpacing = 12, Padding = new Thickness(0, 8, 0, 8) };
            row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            row.Children.Add(new FontIcon { Glyph = Glyph(n.Platform), FontSize = 18, VerticalAlignment = VerticalAlignment.Center });
            var name = new TextBlock { Text = n.Name, VerticalAlignment = VerticalAlignment.Center, TextTrimming = TextTrimming.CharacterEllipsis };
            Grid.SetColumn(name, 1);
            row.Children.Add(name);
            bool asHost = !_asHost.TryGetValue(n.Id, out bool h) || h;
            var role = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 4, VerticalAlignment = VerticalAlignment.Center };
            string group = "role-" + n.Id;
            var hostRadio = new RadioButton { Content = "主机", GroupName = group, IsChecked = asHost, IsEnabled = !s.Pairing, MinWidth = 0 };
            var clientRadio = new RadioButton { Content = "连接方", GroupName = group, IsChecked = !asHost, IsEnabled = !s.Pairing, MinWidth = 0 };
            hostRadio.Checked += (_, _) => _asHost[n.Id] = true;
            clientRadio.Checked += (_, _) => _asHost[n.Id] = false;
            role.Children.Add(hostRadio);
            role.Children.Add(clientRadio);
            AutomationName(role, "本机角色");
            Grid.SetColumn(role, 2);
            row.Children.Add(role);
            var pair = new Button { Content = s.Pairing ? "正在连接…" : "配对", IsEnabled = !s.Pairing, VerticalAlignment = VerticalAlignment.Center };
            pair.Click += (_, _) => _ = vm.PairAsync(n.Id, !_asHost.TryGetValue(n.Id, out bool v) || v);
            Grid.SetColumn(pair, 3);
            row.Children.Add(pair);
            root.Children.Add(row);
            root.Children.Add(Divider());
        }

        // 离开页面前一直在找。找一会儿没有就不再转圈，之后有设备出现仍会列出来
        if (others.Count == 0)
        {
            var hint = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, Padding = new Thickness(0, 4, 0, 4) };
            if (s.Searching) hint.Children.Add(new ProgressRing { IsActive = true, Width = 16, Height = 16 });
            hint.Children.Add(Caption(s.Searching ? "正在查找附近的设备…"
                : s.BluetoothOff ? "打开蓝牙后开始查找"
                : s.BluetoothOn ? "没有找到其他设备"
                : "这台电脑没有可用的蓝牙"));
            root.Children.Add(hint);
        }
        else
        {
            root.Children.RemoveAt(root.Children.Count - 1);   // 最后一条分隔线
        }
        if (s.HiddenFromWindows)
        {
            root.Children.Add(Divider(new Thickness(0, 8, 0, 8)));
            root.Children.Add(Caption("受蓝牙适配器限制，可能连不上另一台 Windows 电脑"));
        }
        return Card(root);
    }

    // ------------------------------------------------------------------ 弹窗

    private void UpdatePairDialog()
    {
        SyncPrompt? p = Sync?.State.Prompt;
        if (p == null)
        {
            // 对方取消或超时：关掉还开着的核码弹窗
            if (_dialogOpen) _pairDialog?.Hide();
            return;
        }
        if (_dialogOpen && _pairDialogPeer == p.Peer) return;
        if (_dialogOpen) return;   // 同时只开一个弹窗
        _ = ShowPairDialogAsync(p);
    }

    private async Task ShowPairDialogAsync(SyncPrompt p)
    {
        s_theme = PageTheme;
        SyncViewModel? vm = Sync;
        if (vm == null || XamlRoot == null) return;
        var root = new StackPanel { Spacing = 14, HorizontalAlignment = HorizontalAlignment.Center, MinWidth = 320 };
        root.Children.Add(new FontIcon { Glyph = "", FontSize = 32, Foreground = Brush("AccentTextFillColorPrimaryBrush") });
        var titleRow = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, HorizontalAlignment = HorizontalAlignment.Center };
        titleRow.Children.Add(new TextBlock { Text = "确认配对码", FontSize = 18, FontWeight = FontWeights.SemiBold });
        titleRow.Children.Add(RoleBadge(p.Host));
        root.Children.Add(titleRow);
        root.Children.Add(new TextBlock
        {
            Text = SyncViewModel.FormatCode(p.Code),
            FontSize = 40,
            FontWeight = FontWeights.Bold,
            HorizontalAlignment = HorizontalAlignment.Center,
            IsTextSelectionEnabled = false,
        });
        var hint = Caption($"请核对 {p.Name} 上的配对码是否一致，两边都要确认。");
        hint.TextAlignment = TextAlignment.Center;
        hint.HorizontalAlignment = HorizontalAlignment.Center;
        root.Children.Add(hint);

        var dialog = AppDialog.CreateForm(this, null, root, "确认配对");
        _pairDialog = dialog;
        _pairDialogPeer = p.Peer;
        _dialogOpen = true;
        ContentDialogResult result;
        try
        {
            result = await AppDialog.ShowAsync(dialog);
        }
        catch (Exception)
        {
            // 已有别的弹窗开着：不抢，等下次状态刷新再弹
            _dialogOpen = false;
            _pairDialog = null;
            return;
        }
        _dialogOpen = false;
        _pairDialog = null;
        // 弹窗被关掉时配对已经结束（对方取消、超时）就不必再回复
        if (vm.State.Prompt?.Peer == p.Peer) await vm.ConfirmAsync(result == ContentDialogResult.Primary);
    }

    private async Task ConfirmForgetAsync(SyncViewModel vm, SyncPeer p)
    {
        if (XamlRoot == null || _dialogOpen) return;
        _dialogOpen = true;
        try
        {
            if (await AppDialog.ConfirmAsync(this, "解除配对", $"之后与“{p.Name}”不再同步，要同步得重新配对。", "解除配对"))
                await vm.ForgetAsync(p.Id);
        }
        catch (Exception)
        {
        }
        finally
        {
            _dialogOpen = false;
        }
        UpdatePairDialog();
    }

    // ------------------------------------------------------------------ 小部件

    // 页面实际显示的外观。还没进可视树时（构造里第一次画）ActualTheme 只是程序启动时的系统主题，改用窗口记下的外观
    private ElementTheme PageTheme => IsLoaded ? ActualTheme : ThemeBrushes.Current;

    private static ElementTheme s_theme = ElementTheme.Default;

    // 不能用 Application.Current.Resources[key]：它只按启动时的系统主题解析，左下角切到相反外观后会拿到另一套颜色
    private static Brush Brush(string key)
    {
        try
        {
            return ThemeBrushes.Lookup(key, s_theme) is Brush brush ? brush : new SolidColorBrush(Microsoft.UI.Colors.Gray);
        }
        catch (Exception)
        {
            return new SolidColorBrush(Microsoft.UI.Colors.Gray);
        }
    }

    private static TextBlock Caption(string text) => new()
    {
        Text = text,
        FontSize = 12,
        TextWrapping = TextWrapping.Wrap,
        Foreground = Brush("TextFillColorSecondaryBrush"),
    };

    private static TextBlock SectionTitle(string text)
    {
        var t = new TextBlock { Text = text, Style = (Style)Application.Current.Resources["SectionTitleStyle"] };
        return t;
    }

    private static Border Card(UIElement child) => new()
    {
        Style = (Style)Application.Current.Resources["SettingsCardStyle"],
        Child = child,
    };

    private static Border Divider(Thickness? margin = null) => new()
    {
        Height = 1,
        Background = Brush("SettingsLineBrush"),
        Margin = margin ?? new Thickness(0),
    };

    private static Grid Row(FrameworkElement left, FrameworkElement right)
    {
        var g = new Grid();
        g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        g.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        g.Children.Add(left);
        Grid.SetColumn(right, 1);
        right.VerticalAlignment = VerticalAlignment.Center;
        g.Children.Add(right);
        return g;
    }

    private static Grid ToggleRow(string title, string desc, bool on, Func<bool, Task> changed, bool padTop = true)
    {
        var text = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
        text.Children.Add(new TextBlock { Text = title });
        if (desc.Length > 0) text.Children.Add(new TextBlock
        {
            Text = desc,
            FontSize = 12,
            TextWrapping = TextWrapping.Wrap,
            Foreground = Brush("TextFillColorSecondaryBrush"),
            Margin = new Thickness(0, 3, 0, 0),
        });
        var toggle = new ToggleSwitch { MinWidth = 0, OnContent = "", OffContent = "", IsOn = on };
        AutomationName(toggle, title);
        toggle.Toggled += (_, _) => _ = changed(toggle.IsOn);   // 先设 IsOn 再挂事件，画界面时不触发
        var row = Row(text, toggle);
        row.Padding = new Thickness(0, padTop ? 10 : 0, 0, 10);
        return row;
    }

    private static Border RoleBadge(bool host)
    {
        string key = host ? "AccentTextFillColorPrimaryBrush" : "TextFillColorSecondaryBrush";
        Brush fg = Brush(key);
        Brush bg = fg is SolidColorBrush sc
            ? new SolidColorBrush(Windows.UI.Color.FromArgb(36, sc.Color.R, sc.Color.G, sc.Color.B))
            : Brush("SubtleFillColorSecondaryBrush");
        return new Border
        {
            CornerRadius = new CornerRadius(10),
            Padding = new Thickness(8, 1, 8, 2),
            Background = bg,
            VerticalAlignment = VerticalAlignment.Center,
            Child = new TextBlock { Text = host ? "主机" : "连接方", FontSize = 12, FontWeight = FontWeights.SemiBold, Foreground = fg },
        };
    }

    private static string Glyph(string platform) => platform switch
    {
        "android" => "",               // 手机
        "macos" or "windows" => "",    // 笔记本
        _ => "",                       // 台式机
    };

    private static void AutomationName(DependencyObject d, string name) =>
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(d, name);
}
