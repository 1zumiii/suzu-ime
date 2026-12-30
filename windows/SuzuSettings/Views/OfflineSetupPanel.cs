using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Services;
using SuzuSettings.Services.Offline;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Views;

/// <summary>开启、加入或修改 WebDAV 设置（ime-303），照 macOS 的 OfflineSetupSheet 与方案 A 分组卡片规范。</summary>
public sealed class OfflineSetupPanel : StackPanel
{
    private const double ControlWidth = 380;

    private readonly OfflineViewModel _vm;
    private readonly ElementTheme _theme;

    // 加入模式卡片
    private readonly DialogSheet.GroupCard _joinCard;
    private readonly TextBox _pasted = new() { PlaceholderText = "粘贴加入信息或同步码", CornerRadius = new CornerRadius(6) };
    private readonly TextBlock _pastedNote;

    // 主表单容器（分组 1：服务器连接；分组 2：账号凭证；路径胶囊）
    private readonly StackPanel _server = new() { Spacing = 16 };
    private readonly DialogSheet.GroupCard _connCard;
    private readonly Grid _serviceRow;
    private readonly ComboBox _service = new() { HorizontalAlignment = HorizontalAlignment.Stretch, CornerRadius = new CornerRadius(6) };
    private readonly TextBox _address = new() { PlaceholderText = "https://", CornerRadius = new CornerRadius(6) };
    private readonly TextBox _port = new() { PlaceholderText = "默认", Width = 80, CornerRadius = new CornerRadius(6), TextAlignment = TextAlignment.Center };
    private readonly TextBlock _addressLabel;
    private readonly UIElement _placeRow;
    private readonly TextBlock _placeNote;
    private readonly UIElement _httpRow;
    private readonly ToggleSwitch _allows = new() { MinWidth = 0, OnContent = "", OffContent = "" };

    private readonly DialogSheet.GroupCard _authCard;
    private readonly TextBlock _accountLabel;
    private readonly TextBox _account = new() { CornerRadius = new CornerRadius(6) };
    private readonly TextBlock _passwordLabel;
    private readonly PasswordBox _password = new() { CornerRadius = new CornerRadius(6), PasswordRevealMode = PasswordRevealMode.Peek };
    private readonly HyperlinkButton _help = new() { Content = "如何获取应用密码", Padding = new Thickness(0), FontSize = 13 };

    private readonly Border _wherePill;
    private readonly TextBlock _where;
    private readonly TextBlock _notice;

    // 底部左侧：测试连接 + 状态反馈（挂载到 Dialog Footer 左侧）
    private readonly Grid _footerStatus;
    private readonly Button _test = new() { Content = "测试连接", CornerRadius = new CornerRadius(6), Padding = new Thickness(12, 6, 12, 7) };
    private readonly ProgressRing _ring = new() { Width = 15, Height = 15, IsActive = true };
    private readonly FontIcon _icon = new() { FontSize = 13 };
    private readonly TextBlock _result;

    private OfflineSetupKind _kind;
    private OfflineInvite? _invite;
    private readonly OfflineOffer? _offer;   // 另一台设备经蓝牙发来的，用它时不用粘贴
    private readonly string _from;
    private string _checked = "";     // 已经找过的地址，免得每次都重新找
    private bool _filling, _working, _cancelled;
    private ContentDialog? _dialog;

    public OfflineSetupPanel(OfflineViewModel vm, OfflineSetupKind kind, ElementTheme theme, OfflineOffer? offer = null, string from = "")
    {
        _offer = offer;
        _from = from;
        _vm = vm;
        _kind = kind;
        _theme = theme;
        Width = 580;
        Spacing = 16;

        // 1. 加入信息分组卡（Join 模式显示）
        _joinCard = new DialogSheet.GroupCard(_theme);
        _pastedNote = Caption("");
        var pasteBox = new StackPanel { Spacing = 6, Padding = new Thickness(18, 14, 18, 14) };
        pasteBox.Children.Add(new TextBlock { Text = "加入信息", FontSize = 14, Foreground = Brush("TextFillColorPrimaryBrush") });
        pasteBox.Children.Add(_pasted);
        pasteBox.Children.Add(_pastedNote);
        _joinCard.AddRow(pasteBox);

        // 2. 服务器连接分组卡
        _connCard = new DialogSheet.GroupCard(_theme);
        foreach (RemoteAdapter a in RemoteAdapter.All) _service.Items.Add(a.Name);
        _serviceRow = DialogSheet.Row("服务", _service, _theme, controlWidth: ControlWidth);
        Show(_serviceRow, RemoteAdapter.All.Count > 1);
        _connCard.AddRow(_serviceRow);

        // 地址 + 端口同行，下方紧跟实时错误提示
        _addressLabel = RowLabel("地址");
        _placeNote = Caption("");
        _placeNote.Foreground = Brush("SystemFillColorCautionBrush");
        var addrInputRow = new Grid { ColumnSpacing = 6, Width = ControlWidth };
        addrInputRow.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        addrInputRow.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        addrInputRow.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        addrInputRow.Children.Add(_address);
        var colon = new TextBlock { Text = ":", VerticalAlignment = VerticalAlignment.Center, Foreground = Brush("TextFillColorTertiaryBrush") };
        Grid.SetColumn(colon, 1);
        addrInputRow.Children.Add(colon);
        Grid.SetColumn(_port, 2);
        addrInputRow.Children.Add(_port);

        var placeTop = new Grid { ColumnSpacing = 14 };
        placeTop.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        placeTop.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        placeTop.Children.Add(_addressLabel);
        Grid.SetColumn(addrInputRow, 1);
        placeTop.Children.Add(addrInputRow);

        var placeStack = new StackPanel { Spacing = 5, Padding = new Thickness(18, 14, 18, 14) };
        placeStack.Children.Add(placeTop);
        placeStack.Children.Add(_placeNote);
        _placeRow = placeStack;
        _connCard.AddRow(_placeRow);

        _httpRow = DialogSheet.Row(
            "允许不加密的连接",
            _allows,
            _theme,
            description: "同一网络里的人可能看到 WebDAV 密码，词库内容仍是加密的");
        _connCard.AddRow(_httpRow);

        // 3. 账号凭证分组卡
        _authCard = new DialogSheet.GroupCard(_theme);
        _accountLabel = RowLabel("账号");
        _authCard.AddRow(LabelControlRow(_accountLabel, _account, ControlWidth));

        _passwordLabel = RowLabel("密码");
        var pwStack = new StackPanel { Spacing = 4, Padding = new Thickness(18, 14, 18, 14) };
        pwStack.Children.Add(LabelControlRow(_passwordLabel, _password, ControlWidth, padded: false));
        _help.HorizontalAlignment = HorizontalAlignment.Right;
        pwStack.Children.Add(_help);
        _authCard.AddRow(pwStack);

        // 4. 路径预览胶囊条
        _where = Caption("");
        _where.IsTextSelectionEnabled = true;
        _where.FontFamily = new FontFamily("Consolas, Segoe UI Variable Text, Microsoft YaHei UI");
        _where.Foreground = Brush("TextFillColorPrimaryBrush");
        _wherePill = DialogSheet.InfoPill("\uE8B7", _where, _theme);

        _notice = Caption("本机已有的词频、最近用词、小黑屋和候选映射会加密上传，并与其他设备合并，包括从蓝牙收到的内容。");
        _notice.Margin = new Thickness(2, 0, 2, 0);

        _server.Children.Add(_connCard);
        _server.Children.Add(_authCard);
        _server.Children.Add(_wherePill);

        // 5. 底部左侧：测试连接 + 状态指示（挂载到 Dialog Footer 左侧，不再飘在表单里）
        _result = Caption("");
        _result.MaxLines = 2;
        _result.TextTrimming = TextTrimming.CharacterEllipsis;
        _result.VerticalAlignment = _ring.VerticalAlignment = _icon.VerticalAlignment = VerticalAlignment.Center;

        _footerStatus = new Grid { ColumnSpacing = 8 };
        _footerStatus.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        _footerStatus.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        _footerStatus.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        _footerStatus.Children.Add(_test);
        Grid.SetColumn(_ring, 1);
        _footerStatus.Children.Add(_ring);
        Grid.SetColumn(_icon, 1);
        _footerStatus.Children.Add(_icon);
        Grid.SetColumn(_result, 2);
        _footerStatus.Children.Add(_result);

        Children.Add(_joinCard);
        Children.Add(_server);
        Children.Add(_notice);

        Load();
        _pasted.TextChanged += (_, _) => Paste();
        _service.SelectionChanged += (_, _) => PickService();
        _address.TextChanged += (_, _) => AddressChanged();
        _address.LostFocus += (_, _) => FullAddress = FullAddress;   // 连着端口一起粘贴的，分到两格里
        _port.TextChanged += (_, _) => AddressChanged();
        _port.BeforeTextChanging += (_, e) => e.Cancel = !e.NewText.All(char.IsAsciiDigit);
        _account.TextChanged += (_, _) => Refresh();
        _allows.Toggled += (_, _) => Refresh();
        _test.Click += (_, _) => _ = SubmitAsync(testing: true);
        Say();
        Refresh();
    }

    /// <summary>目录里已经有别的同步，弹窗关掉后由页面问用户要不要加入。</summary>
    public bool Found { get; private set; }

    public string Title => _kind switch
    {
        OfflineSetupKind.Join when _offer != null => $"使用“{_from}”的 WebDAV 同步",
        OfflineSetupKind.Join => "加入 WebDAV 同步",
        OfflineSetupKind.Edit => "配置 WebDAV 同步",
        _ => "开启 WebDAV 同步",
    };

    private string Subtitle => _kind switch
    {
        OfflineSetupKind.Join when _offer == null => "粘贴另一台设备的加入信息或同步码",
        _ => "词库与词频将加密后存入你的网盘",
    };

    /// <summary>再弹一次前调用。填过的内容都还在。</summary>
    public void Continue(OfflineSetupKind kind)
    {
        _kind = kind;
        Found = false;
        Say();
        Refresh();
    }

    public void Attach(ContentDialog dialog)
    {
        _dialog = dialog;
        _cancelled = false;
        dialog.Title = DialogSheet.Header("\uE753", Title, Subtitle, () =>
        {
            _cancelled = true;
            if (_working) _vm.Cancel();
            dialog.Hide();
        }, _theme);
        dialog.Resources["ContentDialogMaxWidth"] = 720.0;   // 系统默认最宽 548、最高 756，放不下
        dialog.Resources["ContentDialogMaxHeight"] = 960.0;
        DialogSheet.ScrollWhenShort(dialog);
        AppDialog.SetFooterLeft(dialog, _footerStatus);
        dialog.PrimaryButtonText = _kind switch
        {
            OfflineSetupKind.Join => "加入",
            OfflineSetupKind.Edit => "保存",
            _ => "开启",
        };
        dialog.PrimaryButtonClick += (sender, e) =>
        {
            e.Cancel = true;   // 检查通过后再关
            _ = SubmitAsync(testing: false);
        };
        dialog.CloseButtonClick += (_, _) =>
        {
            _cancelled = true;
            if (_working) _vm.Cancel();
        };
        Refresh();
    }

    // ------------------------------------------------------------------ 内容

    private RemoteAdapter? Adapter => _service.SelectedIndex is >= 0 and var i ? RemoteAdapter.All[i] : null;
    private string Preset => Adapter?.Field("url")?.Preset ?? "";
    /// <summary>两格合起来的地址。保存、检查和加入信息都只用这一个。</summary>
    private string FullAddress
    {
        get => RemoteAddress.JoinPort(_address.Text, _port.Text);
        set
        {
            var (address, port) = RemoteAddress.SplitPort(value);
            bool filling = _filling;
            _filling = true;
            if (_address.Text != address) _address.Text = address;
            if (_port.Text != port) _port.Text = port;
            _filling = filling;
        }
    }

    private void AddressChanged()
    {
        if (_filling) return;
        if (FullAddress != _checked) Say();
        Refresh();
    }

    /// <summary>不用等提交就看得出的输入错误。</summary>
    private string? AddressProblem()
    {
        if (RemoteAddress.BadCharacter(_address.Text) is { } c) return char.IsWhiteSpace(c) ? "地址里不能有空格" : $"地址里不能有“{c}”";
        string port = RemoteAddress.SplitPort(FullAddress).Port;
        return port.Length > 0 && !RemoteAddress.IsPort(port) ? "端口应为 1～65535" : null;
    }

    private OfflineDraft Draft => new(Adapter?.Id ?? "", FullAddress, _account.Text, _password.Password, _allows.IsOn);
    private bool HasPassword => OfflineActions.HasPassword(Draft, _vm.Service) && !_vm.NeedsPassword;

    private void Fill(string service, string address, string? account = null)
    {
        _filling = true;
        for (int i = 0; i < RemoteAdapter.All.Count; i++)
            if (RemoteAdapter.All[i].Id == service) _service.SelectedIndex = i;
        FullAddress = _checked = address;
        if (account != null) _account.Text = account;
        _filling = false;
    }

    /// <summary>已有设置时先填上；重新加入时密码不用再填。</summary>
    private void Load()
    {
        _service.SelectedIndex = RemoteAdapter.All.Count > 0 ? 0 : -1;
        if (_offer is { } o)
        {
            Fill(o.Service, o.Address, o.Account);
            _password.Password = o.Password;
            _allows.IsOn = o.AllowsHttp;
        }
        else if (_vm.Service is { } s)
        {
            Fill(s.Service, s.Address, s.Account);
            _allows.IsOn = s.AllowsHttp;
        }
        else
        {
            Fill(Adapter?.Id ?? "", Preset);
        }
    }

    private void Paste()
    {
        _invite = OfflineInvite.Parse(_pasted.Text);
        Say();
        if (_invite is { Address.Length: > 0 } v)
        {
            if (FullAddress != v.Address) _allows.IsOn = false;   // 每台设备各自确认
            Fill(v.Service, v.Address, v.Account);
        }
        Refresh();
    }

    private void PickService()
    {
        if (_filling) return;
        bool wasPreset = RemoteAdapter.All.Any(a => a.Field("url")?.Preset is { Length: > 0 } p && p == FullAddress);
        if (Preset.Length > 0 || wasPreset) FullAddress = Preset;
        Say();
        Refresh();
    }

    private void Refresh()
    {
        bool join = _kind == OfflineSetupKind.Join && _offer == null, ready = !join || _invite != null;
        Show(_joinCard, join);
        bool bad = _pasted.Text.Length > 0 && _invite == null;
        _pastedNote.Text = bad ? "没有认出来，请检查是否复制完整" : "在已开启的设备上点“复制加入信息”";
        _pastedNote.Foreground = Brush(bad ? "SystemFillColorCautionBrush" : "TextFillColorSecondaryBrush");
        Show(_server, ready);
        Show(_notice, _kind != OfflineSetupKind.Edit);

        OfflineDraft d = Draft;
        bool place = Preset.Length == 0 || FullAddress != Preset;   // 地址固定的服务不必显示
        string? wrong = AddressProblem();
        Show(_placeRow, place);
        Show(_placeNote, place && wrong != null);
        _placeNote.Text = wrong ?? "";
        Show(_httpRow, d.OffersHttp);
        _connCard.RefreshDividers();

        _addressLabel.Text = Adapter?.Field("url")?.Label ?? "地址";
        _accountLabel.Text = Adapter?.Field("account")?.Label ?? "账号";
        _passwordLabel.Text = Adapter?.Field("password")?.Label ?? "密码";
        _password.PlaceholderText = HasPassword ? "不修改时留空" : "";
        Uri? root = d.Remote.Root;
        Show(_wherePill, root != null);
        _where.Text = root == null ? "" : "同步目录：" + Uri.UnescapeDataString(root.AbsoluteUri);
        string help = Adapter?.Field("password")?.HelpUrl ?? "";
        Show(_help, help.Length > 0);
        if (help.Length > 0) _help.NavigateUri = new Uri(help);

        foreach (Control c in new Control[] { _pasted, _service, _address, _port, _allows, _account, _password }) c.IsEnabled = !_working;
        _test.IsEnabled = !_working && ready && wrong == null;
        if (_dialog != null) _dialog.IsPrimaryButtonEnabled = !_working && ready && wrong == null;
    }

    /// <summary>按钮右侧的结果。什么都不给就清空。</summary>
    private void Say(string? problem = null, string? note = null)
    {
        Show(_ring, _working);
        Show(_icon, !_working && (problem ?? note) != null);
        _icon.Glyph = problem != null ? "\uE7BA" : "\uE73E";
        _icon.Foreground = Brush(problem != null ? "SystemFillColorCautionBrush" : "SystemFillColorSuccessBrush");
        _result.Text = _working ? "正在检查…" : problem ?? note ?? "";
        _result.Foreground = Brush(!_working && problem != null ? "SystemFillColorCautionBrush"
            : !_working && note != null ? "SystemFillColorSuccessBrush"
            : "TextFillColorSecondaryBrush");
        ToolTipService.SetToolTip(_result, problem);
    }

    // ------------------------------------------------------------------ 提交

    public async Task SubmitAsync(bool testing)
    {
        if (_working) return;
        if (Draft.Problem(HasPassword, beforeFinding: true) is { } early)
        {
            Say(early);
            return;
        }
        _working = true;
        Say();
        Refresh();
        string? problem = null, note = null;
        bool close = false;
        try
        {
            problem = await CheckAddressAsync() ?? Draft.Problem(HasPassword);
            if (problem != null || _cancelled) return;
            if (testing)
            {
                problem = await _vm.TestAsync(Draft);
                if (problem == null) note = "连接正常";
                return;
            }
            OfflineSetupResult r = await _vm.SetUpAsync(Draft, _kind, _offer?.Code ?? _invite?.Code ?? "");
            problem = r.Problem;
            Found = r.Found;
            close = problem == null;
        }
        catch (Exception e)
        {
            Models.ErrorLog.Write(nameof(OfflineSetupPanel), e);
            problem = "没有完成，请稍后再试";
        }
        finally
        {
            _working = false;
            Say(problem, note);
            Refresh();
            if (close && !_cancelled) _dialog?.Hide();
        }
    }

    /// <summary>只写了主机时补全地址，找到后直接接着做。返回问题。</summary>
    private async Task<string?> CheckAddressAsync()
    {
        if (_checked == FullAddress || !RemoteFinder.Needed(FullAddress)) return null;
        var (found, problem) = await _vm.LocateAsync(Draft);
        if (_cancelled) return null;   // 点了取消，不再接着登录
        _filling = true;
        FullAddress = _checked = found.Address;
        _filling = false;
        return problem;
    }

    // ------------------------------------------------------------------ 小部件

    private static void Show(UIElement e, bool on) => e.Visibility = on ? Visibility.Visible : Visibility.Collapsed;

    private Brush? Brush(string key) => ThemeBrushes.Lookup(key, _theme) as Brush;

    private TextBlock RowLabel(string text) => new()
    {
        Text = text,
        FontSize = 14,
        VerticalAlignment = VerticalAlignment.Center,
        Foreground = Brush("TextFillColorPrimaryBrush"),
    };

    private static Grid LabelControlRow(TextBlock label, FrameworkElement control, double controlWidth, bool padded = true)
    {
        var g = new Grid { ColumnSpacing = 14 };
        if (padded) g.Padding = new Thickness(18, 14, 18, 14);
        g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        g.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        g.Children.Add(label);
        control.Width = controlWidth;
        control.VerticalAlignment = VerticalAlignment.Center;
        Grid.SetColumn(control, 1);
        g.Children.Add(control);
        return g;
    }

    private TextBlock Caption(string text) => new()
    {
        Text = text,
        FontSize = 13,
        TextWrapping = TextWrapping.Wrap,
        Foreground = Brush("TextFillColorSecondaryBrush"),
    };
}
