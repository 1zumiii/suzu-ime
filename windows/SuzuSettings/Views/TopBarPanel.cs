using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Windows.Foundation;

namespace SuzuSettings.Views;

/// <summary>绘境顶栏的左中右三段。中间的尽量在整窗居中，窗口窄了就让到空着的地方，不压住两边；再窄就缩左边的。</summary>
public sealed class TopBarPanel : Panel
{
    private const double Gap = 12;

    /// <summary>右边给窗口按钮让出多宽。</summary>
    public double RightInset
    {
        get => _rightInset;
        set
        {
            if (_rightInset == value) return;
            _rightInset = value;
            InvalidateMeasure();
        }
    }
    private double _rightInset;

    /// <summary>排过一遍，按钮的位置可能变了。</summary>
    public event Action? Arranged;

    protected override Size MeasureOverride(Size room)
    {
        if (Children.Count != 3) return new(0, 0);
        var free = new Size(double.PositiveInfinity, room.Height);
        Children[1].Measure(free);
        Children[2].Measure(free);
        double left = room.Width - RightInset - Children[1].DesiredSize.Width - Children[2].DesiredSize.Width - Gap * 2;
        Children[0].Measure(new Size(Math.Max(0, left), room.Height));
        double height = Children.Max(c => c.DesiredSize.Height);
        return new(double.IsFinite(room.Width) ? room.Width : Children.Sum(c => c.DesiredSize.Width) + Gap * 2 + RightInset, height);
    }

    protected override Size ArrangeOverride(Size size)
    {
        if (Children.Count != 3) return size;
        double end = size.Width - RightInset;
        double left = Children[0].DesiredSize.Width, middle = Children[1].DesiredSize.Width, right = Children[2].DesiredSize.Width;
        double x = Math.Max(left + Gap, Math.Min(size.Width / 2 - middle / 2, end - right - Gap - middle));
        Children[0].Arrange(new Rect(0, 0, left, size.Height));
        Children[1].Arrange(new Rect(x, 0, middle, size.Height));
        Children[2].Arrange(new Rect(Math.Max(0, end - right), 0, right, size.Height));
        Arranged?.Invoke();
        return size;
    }
}
