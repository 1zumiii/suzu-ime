using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.Views;

/// <summary>
/// 设置程序的对话框组件。页面只说弹什么，挂到哪个窗口、跟随主题、排队和日志都在这里：
/// <list type="bullet">
/// <item><see cref="Create(FrameworkElement, object?, object)"/> 建一个对话框；</item>
/// <item><see cref="ConfirmAsync"/> 弹常见的“确认 / 取消”；</item>
/// <item><see cref="ShowAsync"/> 弹出任何对话框（XAML 里声明的、自定义子类也走这里）。</item>
/// </list>
/// WinUI 同一时间只能开一个对话框，两个撞在一起时第二个会抛异常，有时还留下一层看不见的遮罩，
/// 整个窗口点不动。这里保证同一时间只开一个，并在诊断日志里记下每次开关，PopupGuard 据此巡检。
/// </summary>
public static class AppDialog
{
    private static readonly SemaphoreSlim Slot = new(1, 1);
    private static readonly System.Runtime.CompilerServices.ConditionalWeakTable<ContentDialog, UIElement> FooterLeftMap = new();

    /// <summary>当前开着的对话框。</summary>
    public static ContentDialog? Current { get; private set; }

    /// <summary>把辅助操作（例如“测试连接”与状态反馈）放到对话框底部操作栏左侧。</summary>
    public static void SetFooterLeft(ContentDialog dialog, UIElement content)
    {
        FooterLeftMap.Remove(dialog);
        FooterLeftMap.Add(dialog, content);
    }

    /// <summary>建一个挂在 owner 所在窗口、跟随 owner 主题的对话框。content 是字符串时自动换行。</summary>
    public static ContentDialog Create(FrameworkElement owner, object? title, object content) =>
        Create(owner.XamlRoot, title, content, owner.ActualTheme);

    public static ContentDialog Create(XamlRoot root, object? title, object content,
                                       ElementTheme theme = ElementTheme.Default) => new()
    {
        XamlRoot = root,
        Title = title,
        Content = content is string text ? new TextBlock { Text = text, TextWrapping = TextWrapping.Wrap } : content,
        RequestedTheme = theme,
        Language = "zh-CN",
    };

    /// <summary>表单对话框：主按钮 primary（默认焦点）加“取消”，内容由调用方填。</summary>
    public static ContentDialog CreateForm(FrameworkElement owner, object? title, object content, string primary) =>
        CreateForm(owner.XamlRoot, title, content, primary, owner.ActualTheme);

    public static ContentDialog CreateForm(XamlRoot root, object? title, object content, string primary,
                                           ElementTheme theme = ElementTheme.Default)
    {
        ContentDialog dialog = Create(root, title, content, theme);
        dialog.PrimaryButtonText = primary;
        dialog.CloseButtonText = "取消";
        dialog.DefaultButton = ContentDialogButton.Primary;
        return dialog;
    }

    /// <summary>
    /// 确认框：按下 confirm 返回 true。danger 时确认按钮标红；默认焦点在“取消”，
    /// 除非 defaultConfirm（不会丢数据的操作）。
    /// </summary>
    public static async Task<bool> ConfirmAsync(FrameworkElement owner, string title, string message, string confirm,
                                                bool danger = false, bool defaultConfirm = false) =>
        await ConfirmAsync(owner.XamlRoot, title, message, confirm, danger, defaultConfirm, owner.ActualTheme);

    public static async Task<bool> ConfirmAsync(XamlRoot root, string title, string message, string confirm,
                                                bool danger = false, bool defaultConfirm = false,
                                                ElementTheme theme = ElementTheme.Default)
    {
        ContentDialog dialog = Create(root, title, message, theme);
        dialog.PrimaryButtonText = confirm;
        dialog.CloseButtonText = "取消";
        dialog.DefaultButton = defaultConfirm ? ContentDialogButton.Primary : ContentDialogButton.Close;
        if (danger) dialog.PrimaryButtonStyle = DangerButtonStyle();
        return await ShowAsync(dialog) == ContentDialogResult.Primary;
    }

    /// <summary>
    /// 弹出对话框。queue=false（用户点击弹出的）：已有对话框开着就不弹，返回 None；
    /// queue=true（启动时自动弹的引导、更新）：排队等前一个关掉。
    /// </summary>
    public static async Task<ContentDialogResult> ShowAsync(ContentDialog dialog, bool queue = false)
    {
        string title = TitleOf(dialog);
        if (queue)
        {
            await Slot.WaitAsync();
        }
        else if (!Slot.Wait(0))
        {
            DiagnosticsLog.Write("dialog-skip", $"{title}（{TitleOf(Current)} 还开着）");
            return ContentDialogResult.None;
        }

        Current = dialog;
        FooterLeftMap.TryGetValue(dialog, out UIElement? footerLeft);
        DialogSheet.ApplyChrome(dialog, footerLeft);
        long t0 = RequestLog.NowMs;
        DiagnosticsLog.Write("dialog-open", title);
        var result = ContentDialogResult.None;
        try
        {
            result = await dialog.ShowAsync();
            return result;
        }
        finally
        {
            Current = null;
            Slot.Release();
            DiagnosticsLog.Write("dialog-close", $"{title} {result} {RequestLog.NowMs - t0} ms");
        }
    }

    /// <summary>把“取消”放到主按钮左边。已由 <see cref="DialogSheet.ApplyChrome"/> 全局统一处理，保留此方法兼容旧调用。</summary>
    public static void PutCancelFirst(ContentDialog dialog)
    {
    }

    /// <summary>红色的确认按钮，用于删除等不可撤销的操作。</summary>
    public static Style DangerButtonStyle()
    {
        var style = new Style(typeof(Button)) { BasedOn = (Style)Application.Current.Resources["DefaultButtonStyle"] };
        style.Setters.Add(new Setter(Control.BackgroundProperty, ThemeBrushes.Get("SystemFillColorCriticalBrush")));
        style.Setters.Add(new Setter(Control.ForegroundProperty, new SolidColorBrush(Microsoft.UI.Colors.White)));
        return style;
    }

    public static string TitleOf(ContentDialog? dialog) => dialog?.Title switch
    {
        null => dialog == null ? "无" : dialog.GetType().Name,
        string s => s,
        FrameworkElement { Tag: string tag } when tag.Length > 0 => tag,
        object o => o.ToString() ?? dialog.GetType().Name,
    };
}
