using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;

namespace SuzuSettings.Views;

/// <summary>
/// 输入框的焦点。WinUI 默认点说明文字或空白不会移走输入框的焦点，弹窗打开时还会自动聚焦第一个输入框。
/// 主窗口和弹窗共用这里的规则。
/// </summary>
public static class EditorFocus
{
    private static bool IsEditor(object? o) => o is TextBox or NumberBox or PasswordBox or RichEditBox;

    /// <summary>点在 root 里的空白处时，把焦点从输入框移到 rest。</summary>
    public static void LeaveOnBlank(PointerRoutedEventArgs e, UIElement root, ScrollViewer rest)
    {
        if (root.XamlRoot == null || !e.GetCurrentPoint(null).Properties.IsLeftButtonPressed ||
            !IsEditor(FocusManager.GetFocusedElement(root.XamlRoot))) return;

        // NumberBox 的编辑区、步进按钮和文本选择手柄都属于编辑器。
        // 其他交互控件自己处理焦点，避免先转向页面再跳回控件。
        for (var node = e.OriginalSource as DependencyObject; node != null; node = VisualTreeHelper.GetParent(node))
        {
            if (IsEditor(node) || node is Control { IsTabStop: true } and not (ScrollViewer or UserControl or Page or Frame)) return;
            if (node == rest || node == root) break;
        }
        rest.Focus(FocusState.Pointer);
    }

    /// <summary>打开后先不聚焦输入框。要直接输入的弹窗用 <see cref="StartWith"/>。</summary>
    public static void Attach(ContentDialog dialog)
    {
        dialog.Opened += (_, _) =>
        {
            if (Direct.TryGetValue(dialog, out _) || dialog.XamlRoot == null || !IsEditor(FocusManager.GetFocusedElement(dialog.XamlRoot))) return;
            Rest(dialog)?.Focus(FocusState.Programmatic);
        };
        dialog.AddHandler(UIElement.PointerPressedEvent, new PointerEventHandler((_, e) =>
        {
            if (Rest(dialog) is { } rest) LeaveOnBlank(e, dialog, rest);
        }), handledEventsToo: true);
    }

    /// <summary>只为填一个名字的弹窗：打开后直接选中，马上能输入。</summary>
    public static void StartWith(ContentDialog dialog, TextBox box)
    {
        Direct.AddOrUpdate(dialog, box);
        dialog.Opened += (_, _) =>
        {
            box.SelectAll();
            box.Focus(FocusState.Programmatic);
        };
    }

    private static readonly System.Runtime.CompilerServices.ConditionalWeakTable<ContentDialog, TextBox> Direct = new();

    /// <summary>弹窗里放焦点的地方：内容外层的滚动区，不显示焦点框。</summary>
    private static ScrollViewer? Rest(ContentDialog dialog)
    {
        var rest = DialogSheet.FindByName<ScrollViewer>(dialog, "ContentScrollViewer");
        if (rest == null) return null;
        rest.IsTabStop = true;
        rest.UseSystemFocusVisuals = false;
        return rest;
    }
}
