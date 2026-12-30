using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Services;
using SuzuSettings.Services.Offline;
using SuzuSettings.ViewModels;
using SuzuSettings.Views;
using Windows.ApplicationModel.DataTransfer;

namespace SuzuSettings.Pages;

// WebDAV 同步（ime-303），照 macOS 的 OfflineSection。状态变了才重画。
public sealed partial class MigrationPage
{
    private int _offlineTicks;
    private bool _showsParts, _showsDevices, _couldOffer;
    private SyncOffer? _received;   // 另一台设备发来的 WebDAV 设置，等别的弹窗关了再问

    private OfflineViewModel? Offline => ViewModel?.Offline;

    private void OpenOffline()
    {
        if (Offline is not { } vm || RemoteAdapter.All.Count == 0) return;
        vm.Changed += OnOfflineChanged;
        vm.Blocked += OnOfflineBlocked;
        if (Sync is { } sync)
        {
            sync.OfferReceived += OnOfferReceived;
            sync.OfferSent += OnOfferSent;
        }
        RenderOffline();
        _ = vm.RefreshAsync();
    }

    private void CloseOffline()
    {
        _received = null;
        if (Offline is not { } vm) return;
        vm.Changed -= OnOfflineChanged;
        vm.Blocked -= OnOfflineBlocked;
        if (Sync is not { } sync) return;
        sync.OfferReceived -= OnOfferReceived;
        sync.OfferSent -= OnOfferSent;
    }

    /// <summary>页面的计时器每秒来一次，这里每 5 秒读一次。</summary>
    private void TickOffline()
    {
        _ = ShowReceivedAsync();
        if (++_offlineTicks % 5 == 0 && RemoteAdapter.All.Count > 0) _ = Offline?.RefreshAsync();
    }

    private void OnOfflineChanged(object? sender, EventArgs e)
    {
        RenderOffline();
        if (Offline?.CanOffer != _couldOffer) Render();   // 设备卡片上的“发送设置”
    }

    // ------------------------------------------------------------------ 经蓝牙传设置

    /// <summary>设备卡片里的“WebDAV 同步”一行，本机已加入时才有。</summary>
    private Grid? OfferRow(SyncViewModel sync, SyncPeer p)
    {
        _couldOffer = Offline?.CanOffer == true;
        if (!_couldOffer || Offline is not { } vm) return null;
        var text = new StackPanel { Spacing = 2 };
        text.Children.Add(new TextBlock { Text = "WebDAV 同步" });
        text.Children.Add(Caption("对方确认后就能加入，不用再填"));
        Button send = Act("发送设置", () => _ = SendOfferAsync(sync, vm, p));
        send.IsEnabled = sync.IsLinked(p) && !sync.State.Busy.Contains(p.Id);
        Grid row = Row(text, send);
        row.Padding = new Thickness(0, 10, 0, 10);
        return row;
    }

    private static async Task SendOfferAsync(SyncViewModel sync, OfflineViewModel vm, SyncPeer p)
    {
        if (await vm.MakeOfferAsync() is { } text) await sync.SendOfferAsync(p.Id, text);
    }

    private void OnOfferSent(bool ok, string text)
    {
        if (ok) Offline?.Tell(text);
        else Offline?.Fail(text);
    }

    private void OnOfferReceived(SyncOffer offer)
    {
        _received = offer;
        _ = ShowReceivedAsync();
    }

    private async Task ShowReceivedAsync()
    {
        if (_received is not { } got || _dialogOpen || XamlRoot == null || Offline is not { } vm) return;
        _received = null;
        if (await vm.CheckOfferAsync(got) is not { } offer) return;
        if (_dialogOpen) _received ??= got;   // 检查的时候又开了别的弹窗，等它关了再来
        else await SetUpOfflineAsync(OfflineSetupKind.Join, offer, got.Name);
    }

    // ------------------------------------------------------------------ 画界面

    private void RenderOffline()
    {
        s_theme = PageTheme;
        OfflineHost.Children.Clear();
        if (Offline is not { } vm || RemoteAdapter.All.Count == 0) return;
        if (vm.State == null && Sync?.Available == false) return;   // 上面已经说明连不上服务
        OfflineHost.Children.Add(SectionTitle("WebDAV 同步"));
        OfflineHost.Children.Add(Card(vm.State switch
        {
            null => Caption("正在读取…"),
            { Joined: false } => OfflineStart(),
            { } s => OfflineJoined(vm, s),
        }));
    }

    private Grid OfflineStart()
    {
        var text = new StackPanel { Spacing = 2 };
        text.Children.Add(new TextBlock { Text = "通过 WebDAV 网盘同步" });
        text.Children.Add(Caption("设备不在一处时也能同步，内容加密后上传"));
        var buttons = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
        Button join = Act("加入…", () => _ = SetUpOfflineAsync(OfflineSetupKind.Join));
        ToolTipService.SetToolTip(join, "另一台设备已经开启时用");
        buttons.Children.Add(join);
        buttons.Children.Add(Act("开启…", () => _ = SetUpOfflineAsync(OfflineSetupKind.Create)));
        return Row(text, buttons);
    }

    private StackPanel OfflineJoined(OfflineViewModel vm, OfflineState s)
    {
        DateTimeOffset now = DateTimeOffset.Now;
        var root = new StackPanel();
        bool incomplete = vm.Incomplete;

        // 第一行：图标、状态，右边是现在该做的事
        var head = new Grid { ColumnSpacing = 12 };
        head.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        head.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        head.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        var (glyph, color) = incomplete ? ("\uE7BA", "SystemFillColorCautionBrush") : s.Phase switch
        {
            OfflinePhase.Ok => ("\uE930", "SystemFillColorSuccessBrush"),
            OfflinePhase.Waiting when s.Error is "" or "cancelled" => ("\uE898", "AccentTextFillColorPrimaryBrush"),
            _ => ("\uE7BA", "SystemFillColorCautionBrush"),
        };
        head.Children.Add(new FontIcon { Glyph = glyph, FontSize = 20, Foreground = Brush(color), VerticalAlignment = VerticalAlignment.Center });
        var text = new StackPanel { Spacing = 2, VerticalAlignment = VerticalAlignment.Center };
        text.Children.Add(new TextBlock { Text = vm.Working is { } w ? OfflineText.Progress(w) : incomplete ? "需要重新填写设置" : OfflineText.Title(s) });
        text.Children.Add(Caption(vm.Working != null ? OfflineText.LastCheck(s, now)
            : incomplete ? "本机没有存 WebDAV 的地址或密码" : OfflineText.Detail(s, vm.Auto, now)));
        Grid.SetColumn(text, 1);
        head.Children.Add(text);
        var actions = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, VerticalAlignment = VerticalAlignment.Center };
        if (vm.Working != null)
        {
            actions.Children.Add(new ProgressRing { IsActive = true, Width = 16, Height = 16 });
            actions.Children.Add(Act("取消", vm.Cancel));
        }
        else if (incomplete) actions.Children.Add(Act("填写…", () => _ = SetUpOfflineAsync(OfflineSetupKind.Edit)));
        else if (s.Phase == OfflinePhase.Moved) actions.Children.Add(Act("重新加入…", () => _ = SetUpOfflineAsync(OfflineSetupKind.Join)));
        else if (s is { Phase: OfflinePhase.Waiting, Error: "auth" }) actions.Children.Add(Act("修改设置…", () => _ = SetUpOfflineAsync(OfflineSetupKind.Edit)));
        else actions.Children.Add(Act("立即同步", () => _ = vm.RunAsync(OfflineTask.Sync)));
        actions.Children.Add(More(OfflineMenu(vm, s), vm.Working == null));
        Grid.SetColumn(actions, 2);
        head.Children.Add(actions);
        root.Children.Add(head);
        if (s.Phase == OfflinePhase.Moved) return root;

        root.Children.Add(Divider(new Thickness(0, 12, 0, 0)));
        root.Children.Add(ToggleRow("自动同步", "离开电脑时上传，回来时下载", vm.Auto, on => { vm.SetAuto(on); return Task.CompletedTask; }));
        root.Children.Add(Divider());
        string parts = string.Join("、", OfflineState.Parts.Where(p => s.On.Contains(p.Key)).Select(p => p.Title));
        root.Children.Add(Fold("同步选项", parts.Length > 0 ? parts : "未开启同步项", _showsParts, () => _showsParts = !_showsParts));
        if (_showsParts)
        {
            foreach (var (key, title) in OfflineState.Parts)
            {
                Grid row = ToggleRow(title, "", s.On.Contains(key), on => vm.SetPartAsync(key, on));
                foreach (ToggleSwitch t in row.Children.OfType<ToggleSwitch>()) t.IsEnabled = vm.Working == null;
                root.Children.Add(row);
            }
            TextBlock kept = Caption("关闭后，已经同步到其他设备的内容会保留");
            kept.Margin = new Thickness(0, 0, 0, 10);
            root.Children.Add(kept);
        }
        root.Children.Add(Divider());
        List<OfflineDevice> devices = s.Current.ToList();
        root.Children.Add(Fold("设备", $"{devices.Count} 台", _showsDevices, () => _showsDevices = !_showsDevices));
        if (_showsDevices) foreach (OfflineDevice d in devices) root.Children.Add(DeviceRow(vm, d, now));
        return root;
    }

    private Grid DeviceRow(OfflineViewModel vm, OfflineDevice d, DateTimeOffset now)
    {
        var left = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 12 };
        left.Children.Add(new FontIcon { Glyph = Glyph(d.Platform), FontSize = 18, Foreground = Brush("AccentTextFillColorPrimaryBrush"), VerticalAlignment = VerticalAlignment.Center });
        var text = new StackPanel { Spacing = 2 };
        text.Children.Add(new TextBlock { Text = d.IsSelf ? $"{OfflineText.Name(d)}（本机）" : OfflineText.Name(d) });
        text.Children.Add(Caption(d.Trouble.Length == 0 ? OfflineText.Uploaded(d, now) : OfflineText.Trouble(d)));
        left.Children.Add(text);
        FrameworkElement right = new Border();
        if (!d.IsSelf)
        {
            var menu = new MenuFlyout();
            menu.Items.Add(Item("清理…", () => _ = AskOfflineAsync($"清理“{OfflineText.Name(d)}”？",
                "合并它的内容后，删除它在服务器上的文件。它再次同步时会重新出现，要彻底移除请更换同步码。", "清理",
                () => vm.RunAsync(new OfflineTask(OfflineKind.Remove, d.Slot)))));
            right = More(menu, vm.Working == null);
        }
        Grid row = Row(left, right);
        row.Padding = new Thickness(0, 6, 0, 10);
        return row;
    }

    private MenuFlyout OfflineMenu(OfflineViewModel vm, OfflineState s)
    {
        var menu = new MenuFlyout();
        if (s.Phase != OfflinePhase.Moved)
        {
            MenuFlyoutItem copy = Item("复制加入信息", () => _ = CopyInviteAsync(vm));
            copy.IsEnabled = vm.Service != null;
            menu.Items.Add(copy);
            menu.Items.Add(Item("查看同步码…", () => _ = ShowCodeAsync(vm)));
            menu.Items.Add(new MenuFlyoutSeparator());
            menu.Items.Add(Item("更换同步码…", () => _ = AskOfflineAsync("更换同步码？",
                "其他设备要用新的加入信息重新加入。如果是因为泄露，请同时更换 WebDAV 密码。要移除一台设备，请先在那台设备上停用。", "更换",
                () => vm.RunAsync(new OfflineTask(OfflineKind.Rotate)))));
            if (s.OldSpaces > 0)
                menu.Items.Add(Item("清理旧文件…", () => _ = AskOfflineAsync("清理旧文件？",
                    "更换同步码前的文件会从服务器上删除，删除前会再合并一次。", "清理", () => vm.RunAsync(new OfflineTask(OfflineKind.CleanOld)))));
        }
        menu.Items.Add(Item("修改设置…", () => _ = SetUpOfflineAsync(OfflineSetupKind.Edit)));
        menu.Items.Add(new MenuFlyoutSeparator());
        menu.Items.Add(Item("停用…", () => _ = AskOfflineAsync("停用 WebDAV 同步？",
            "本机不再同步，已有的词频等内容保留，服务器上的文件不会删除。请先存好加入信息，所有设备都停用后就无法找回。", "停用", vm.LeaveAsync)));
        return menu;
    }

    // ------------------------------------------------------------------ 弹窗

    private async Task SetUpOfflineAsync(OfflineSetupKind kind, OfflineOffer? offer = null, string from = "")
    {
        if (Offline is not { } vm || XamlRoot == null || _dialogOpen) return;
        var panel = new OfflineSetupPanel(vm, kind, PageTheme, offer, from);
        while (true)
        {
            ContentDialog dialog = AppDialog.CreateForm(this, null, panel, "开启");
            panel.Attach(dialog);
            await ShowOfflineAsync(dialog);
            dialog.Content = null;   // 下一个弹窗接着用同一块内容
            if (!panel.Found) return;

            // 一次只能开一个弹窗，所以先收起设置，问完再打开
            ContentDialog ask = AppDialog.Create(this, "这里已经有 Suzu 同步，要加入吗？",
                "加入时要粘贴另一台设备上的加入信息。仍然新建的话，两边的内容不会互相同步。");
            ask.PrimaryButtonText = "加入已有同步";
            ask.SecondaryButtonText = "仍然新建";
            ask.CloseButtonText = "取消";
            ask.DefaultButton = ContentDialogButton.Primary;
            ContentDialogResult answer = await ShowOfflineAsync(ask);
            if (answer == ContentDialogResult.Primary) panel.Continue(OfflineSetupKind.Join);
            else if (answer == ContentDialogResult.Secondary)
            {
                panel.Continue(OfflineSetupKind.CreateAnyway);
                _ = panel.SubmitAsync(testing: false);
            }
            else panel.Continue(OfflineSetupKind.Create);
        }
    }

    private async Task<ContentDialogResult> ShowOfflineAsync(ContentDialog dialog)
    {
        if (_dialogOpen) return ContentDialogResult.None;
        _dialogOpen = true;
        try
        {
            return await AppDialog.ShowAsync(dialog);
        }
        finally
        {
            _dialogOpen = false;
            UpdatePairDialog();
        }
    }

    private async Task AskOfflineAsync(string title, string message, string confirm, Func<Task> then)
    {
        if (XamlRoot == null) return;
        ContentDialog dialog = AppDialog.Create(this, title, message);
        dialog.PrimaryButtonText = confirm;
        dialog.CloseButtonText = "取消";
        dialog.DefaultButton = ContentDialogButton.Close;
        if (await ShowOfflineAsync(dialog) == ContentDialogResult.Primary) await then();
    }

    private void OnOfflineBlocked(OfflineTask task, IReadOnlyList<OfflineDevice> devices)
    {
        bool rotate = task.Kind == OfflineKind.Rotate;
        _ = AskOfflineAsync("有内容还没合并",
            (rotate ? "下面的内容不会带到新的同步里，对应的旧文件会保留到清理为止：" : "继续后会失去下面的内容：") + "\n" + OfflineText.Loss(devices),
            rotate ? "仍然更换" : "仍然清理", () => Offline?.RunAsync(task, force: true) ?? Task.CompletedTask);
    }

    /// <summary>查看同步码：默认遮住。</summary>
    private async Task ShowCodeAsync(OfflineViewModel vm)
    {
        if (XamlRoot == null) return;
        s_theme = PageTheme;
        string masked = string.Join("-", Enumerable.Repeat("•••••", 5));
        var code = new TextBlock { Text = masked, FontSize = 16, FontFamily = new FontFamily("Consolas"), VerticalAlignment = VerticalAlignment.Center };
        var toggle = new Button { Content = "显示" };
        toggle.Click += async (_, _) =>
        {
            string? shown = code.Text == masked ? await vm.SecretAsync(c => c.Code()) : null;
            code.Text = shown ?? masked;
            toggle.Content = shown == null ? "显示" : "隐藏";
        };
        var root = new StackPanel { Spacing = 12, Width = 420 };
        root.Children.Add(Caption("请像密码一样保管，可以存进密码管理器"));
        var card = new DialogSheet.GroupCard(PageTheme);
        Grid codeRow = Row(code, toggle);
        codeRow.Padding = new Thickness(14, 12, 14, 12);
        card.AddRow(codeRow);
        root.Children.Add(card);
        ContentDialog dialog = AppDialog.Create(this, DialogSheet.Header("\uE8D7", "同步码", "用于在新设备上加入当前 WebDAV 同步", null, PageTheme), root);
        dialog.PrimaryButtonText = "复制";
        dialog.CloseButtonText = "完成";
        dialog.DefaultButton = ContentDialogButton.Close;
        if (await ShowOfflineAsync(dialog) != ContentDialogResult.Primary) return;
        if (await vm.SecretAsync(c => c.Code()) is { } s && CopySecret(s)) vm.Tell("已复制");
    }

    private static async Task CopyInviteAsync(OfflineViewModel vm)
    {
        if (vm.Service is not { } service) return;
        if (await vm.SecretAsync(c => c.Invite(service)) is { } s && CopySecret(s)) vm.Tell("已复制，请像密码一样保管，可以存进密码管理器");
    }

    /// <summary>不进剪贴板历史，也不同步到别的设备。</summary>
    private static bool CopySecret(string text)
    {
        try
        {
            var data = new DataPackage();
            data.SetText(text);
            return Clipboard.SetContentWithOptions(data, new ClipboardContentOptions { IsAllowedInHistory = false, IsRoamable = false });
        }
        catch (System.Runtime.InteropServices.COMException)
        {
            return false;   // 别的程序正占着剪贴板
        }
    }

    // ------------------------------------------------------------------ 小部件

    private static Button Act(string text, Action click)
    {
        var b = new Button { Content = text, VerticalAlignment = VerticalAlignment.Center };
        b.Click += (_, _) => click();
        return b;
    }

    private static MenuFlyoutItem Item(string text, Action click)
    {
        var item = new MenuFlyoutItem { Text = text };
        item.Click += (_, _) => click();
        return item;
    }

    private static Button More(MenuFlyout menu, bool enabled)
    {
        var b = new Button { Content = new FontIcon { Glyph = "\uE712", FontSize = 14 }, Flyout = menu, IsEnabled = enabled, Padding = new Thickness(8, 7, 8, 7) };
        AutomationName(b, "更多");
        return b;
    }

    /// <summary>点整行展开的折叠栏，与蓝牙同步的“同步选项”相同。</summary>
    private Grid Fold(string title, string summary, bool open, Action toggle)
    {
        var right = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 10 };
        TextBlock text = Caption(summary);
        text.VerticalAlignment = VerticalAlignment.Center;
        right.Children.Add(text);
        right.Children.Add(new FontIcon { Glyph = open ? "\uE70E" : "\uE70D", FontSize = 12 });
        Grid row = Row(new TextBlock { Text = title, VerticalAlignment = VerticalAlignment.Center }, right);
        row.Padding = new Thickness(0, 10, 0, 10);
        row.Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent);
        row.Tapped += (_, _) =>
        {
            toggle();
            RenderOffline();
        };
        AutomationName(row, title);
        return row;
    }
}
