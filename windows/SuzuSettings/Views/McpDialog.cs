using System.Diagnostics;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.Services.ThemeKit;
using Windows.ApplicationModel.DataTransfer;
using Windows.Storage;
using Windows.Storage.FileProperties;

namespace SuzuSettings.Views;

/// <summary>绘境右上角的“MCP”：总开关，以及本机装了的 AI 应用，点一下就能让它做主题。与 Mac 的 AIConnectSheet.swift 对应。</summary>
public sealed class McpDialog
{
    private sealed record Row(AIApp App, TextBlock Added, Button Action);

    private readonly string _userDir;
    private readonly IReadOnlyList<AIApp> _apps;
    private readonly AIConnect _connect;
    private readonly List<Row> _rows = new();
    private readonly ToggleSwitch _switch = new() { OnContent = "", OffContent = "", MinWidth = 0, VerticalAlignment = VerticalAlignment.Center };
    private readonly TextBlock _note = new() { TextWrapping = TextWrapping.Wrap, FontSize = 12, MinHeight = 18 };
    private readonly StackPanel _body = new() { Spacing = 12, Width = 420 };
    private bool _loading;

    private McpDialog(string userDir, IReadOnlyList<AIApp> apps)
    {
        (_userDir, _apps) = (userDir, apps);
        _connect = new(AIConnect.DefaultProgram, Environment.GetFolderPath(Environment.SpecialFolder.UserProfile),
            apps.FirstOrDefault(a => a.Client == AIClient.Codex)?.Tool);
        _body.Children.Add(Styled(AIConnect.About, "CardDescriptionStyle"));

        const string title = "启用 MCP 服务";
        var words = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
        words.Children.Add(Styled(title, "CardTitleStyle"));
        words.Children.Add(Styled("关闭后，已添加的应用保持不变。", "CardDescriptionStyle"));
        AutomationProperties.SetName(_switch, title);
        _switch.Toggled += (_, _) => { if (!_loading) Act(() => { ThemeAccess.Allow(_switch.IsOn, _userDir); return ""; }); };
        _body.Children.Add(Card(Line(null, words, _switch)));

        var list = new StackPanel { Spacing = 10 };
        foreach (AIApp app in _apps.Where(a => a.Client != AIClient.VSCode)) list.Children.Add(AppLine(app));
        list.Children.Add(Line(new FontIcon { Glyph = "\uE712", FontSize = 18, Width = 28 }, Styled("其他应用", "CardTitleStyle"), More()));
        _body.Children.Add(Card(list));
        _body.Children.Add(_note);
    }

    public static async Task ShowAsync(FrameworkElement owner, string userDir)
    {
        IReadOnlyList<AIApp> apps = await Task.Run(AIApp.Installed);
        var view = new McpDialog(userDir, apps);
        ContentDialog dialog = AppDialog.Create(owner, "MCP", view._body);
        dialog.CloseButtonText = "完成";
        dialog.DefaultButton = ContentDialogButton.Close;
        _ = view.RefreshAsync();
        await AppDialog.ShowAsync(dialog);
    }

    private static TextBlock Styled(string text, string style) =>
        new() { Text = text, Style = (Style)Application.Current.Resources[style], VerticalAlignment = VerticalAlignment.Center };

    private static Border Card(UIElement content) => new() { Style = (Style)Application.Current.Resources["SettingsCardStyle"], Child = content };

    private static Grid Line(FrameworkElement? icon, FrameworkElement middle, FrameworkElement right)
    {
        var line = new Grid { ColumnSpacing = 12, MinHeight = 36 };
        line.ColumnDefinitions.Add(new() { Width = GridLength.Auto });
        line.ColumnDefinitions.Add(new() { Width = new GridLength(1, GridUnitType.Star) });
        line.ColumnDefinitions.Add(new() { Width = GridLength.Auto });
        if (icon != null) line.Children.Add(icon);
        Grid.SetColumn(middle, 1);
        Grid.SetColumn(right, 2);
        line.Children.Add(middle);
        line.Children.Add(right);
        return line;
    }

    private Grid AppLine(AIApp app)
    {
        var icon = new Image { Width = 28, Height = 28 };
        _ = LoadIconAsync(icon, app.Exe);
        var added = new TextBlock { Text = "已添加", FontSize = 12, VerticalAlignment = VerticalAlignment.Center, Visibility = Visibility.Collapsed };
        var button = new Button { Content = "添加" };
        AutomationProperties.SetName(button, "添加 " + AIConnect.Title(app.Client));
        var right = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 10 };
        right.Children.Add(added);
        right.Children.Add(button);
        var row = new Row(app, added, button);
        button.Click += async (_, _) =>
        {
            bool remove = added.Visibility == Visibility.Visible;
            await ActAsync(button, () => remove ? Remove(app.Client) : Add(app));
        };
        _rows.Add(row);
        return Line(icon, Styled(AIConnect.Title(app.Client), "CardTitleStyle"), right);
    }

    private static async Task LoadIconAsync(Image image, string exe)
    {
        try
        {
            StorageFile file = await StorageFile.GetFileFromPathAsync(exe);
            using StorageItemThumbnail icon = await file.GetThumbnailAsync(ThumbnailMode.SingleItem, 64);
            var source = new BitmapImage();
            await source.SetSourceAsync(icon);
            image.Source = source;
        }
        catch (Exception ex)
        {
            ErrorLog.Write(nameof(McpDialog), ex);   // 没有图标不影响使用
        }
    }

    private DropDownButton More()
    {
        var menu = new MenuFlyout();
        void Put(string text, Action run)
        {
            var item = new MenuFlyoutItem { Text = text };
            item.Click += (_, _) => run();
            menu.Items.Add(item);
        }
        if (_apps.FirstOrDefault(a => a.Client == AIClient.VSCode) is { } code)
        {
            Put("添加到 VS Code", () => Act(() => Add(code)));
            menu.Items.Add(new MenuFlyoutSeparator());
        }
        Put("复制 MCP 配置", () => Copy(_connect.ConfigText));
        Put("复制 Claude Code 命令", () => Copy(_connect.ClaudeCodeCommand));
        Put("复制 Codex 命令", () => Copy(_connect.CodexCommand));
        return new DropDownButton { Content = "更多", Flyout = menu };
    }

    // ---------------------------------------------------------------- 动作

    /// <summary>点“添加”或复制配置时一并打开总开关，免得加完用不了。移除应用不关它。</summary>
    private void Allow()
    {
        if (!ThemeAccess.Allowed(_userDir)) ThemeAccess.Allow(true, _userDir);
    }

    /// <summary>可以在后台线程上调用，返回要显示的话。</summary>
    private string Add(AIApp app)
    {
        string title = AIConnect.Title(app.Client);
        switch (app.Client)
        {
            case AIClient.Codex:
                _connect.SetCodex(true);
                break;
            case AIClient.Antigravity:
                _connect.SetAntigravity(true);
                break;
            case AIClient.Claude:
                string icon = Path.Combine(AppContext.BaseDirectory, "Assets", "suzu.png");
                string version = UpdateService.InstalledVersion() is { } v ? $"{v.Major}.{v.Minor}.{v.Patch}" : "1.0.0";
                string file = _connect.ClaudePackage(Path.Combine(Path.GetTempPath(), "suzu-connect"), version, File.ReadAllBytes(icon));
                Open(title, new ProcessStartInfo(app.Launch, new[] { file }) { UseShellExecute = false });
                break;
            default:
                Open(title, new ProcessStartInfo(_connect.Link(app.Client)!) { UseShellExecute = true });
                break;
        }
        Allow();
        return app.Client is AIClient.Codex or AIClient.Antigravity ? $"已添加。请在 {title} 中新建对话后使用。" : $"请在 {title} 中确认";
    }

    private static void Open(string title, ProcessStartInfo start)
    {
        try
        {
            Process.Start(start)?.Dispose();
        }
        catch (System.ComponentModel.Win32Exception)
        {
            throw new ThemeFailure($"无法打开 {title}");
        }
    }

    private string Remove(AIClient client)
    {
        if (client == AIClient.Codex) _connect.SetCodex(false);
        else _connect.SetAntigravity(false);
        return $"已从 {AIConnect.Title(client)} 移除";
    }

    private void Copy(string text) => Act(() =>
    {
        var data = new DataPackage();
        data.SetText(text);
        Clipboard.SetContent(data);
        Clipboard.Flush();
        Allow();
        return "已复制";
    });

    private static bool Expected(Exception ex) =>
        ex is ThemeFailure or IOException or UnauthorizedAccessException or System.Runtime.InteropServices.COMException;

    private void Act(Func<string> work)
    {
        try
        {
            Say(work(), failed: false);
        }
        catch (Exception ex) when (Expected(ex))
        {
            Say(ex.Message, failed: true);
        }
        _ = RefreshAsync();
    }

    /// <summary>Codex 的命令行要一两秒，放到后台。</summary>
    private async Task ActAsync(Button button, Func<string> work)
    {
        button.IsEnabled = false;
        try
        {
            Say(await Task.Run(work), failed: false);
        }
        catch (Exception ex) when (Expected(ex))
        {
            Say(ex.Message, failed: true);
        }
        await RefreshAsync();
        button.IsEnabled = true;
    }

    private void Say(string text, bool failed)
    {
        _note.Text = text;
        _note.Foreground = (Brush)Application.Current.Resources[failed ? "SystemFillColorCautionBrush" : "TextFillColorSecondaryBrush"];
    }

    private async Task RefreshAsync()
    {
        _loading = true;
        _switch.IsOn = ThemeAccess.Allowed(_userDir);
        _loading = false;
        foreach (Row row in _rows)
        {
            AIConnectState state = row.App.Client switch
            {
                AIClient.Codex => await Task.Run(_connect.CodexState),
                AIClient.Antigravity => _connect.AntigravityState(),
                _ => AIConnectState.Absent,   // 其余的读不到有没有加过
            };
            string action = state switch { AIConnectState.Added => "移除", AIConnectState.Outdated => "更新", _ => "添加" };
            row.Added.Visibility = state == AIConnectState.Added ? Visibility.Visible : Visibility.Collapsed;
            row.Action.Content = action;
            AutomationProperties.SetName(row.Action, $"{action} {AIConnect.Title(row.App.Client)}");
        }
    }
}
