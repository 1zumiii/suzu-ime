using Windows.Foundation;

namespace SuzuSettings.Models;

public static class PopupPlace
{
    /// <summary>不让弹出框跑出窗口；窗口放不下时靠左上，标题栏总够得着。</summary>
    public static Point Keep(Point to, Size box, Size window) => new(
        Math.Max(0, Math.Min(to.X, window.Width - box.Width)), Math.Max(0, Math.Min(to.Y, window.Height - box.Height)));
}
