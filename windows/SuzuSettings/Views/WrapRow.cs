using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Windows.Foundation;

namespace SuzuSettings.Views;

/// <summary>从左往右排，放不下就换行。</summary>
public sealed class WrapRow : Panel
{
    public double Spacing { get; set; } = 6;

    protected override Size MeasureOverride(Size available)
    {
        foreach (UIElement child in Children) child.Measure(new Size(available.Width, double.PositiveInfinity));
        return Walk(available.Width, null);
    }

    protected override Size ArrangeOverride(Size final)
    {
        Walk(final.Width, (child, at) => child.Arrange(new Rect(at, child.DesiredSize)));
        return final;
    }

    private Size Walk(double width, Action<UIElement, Point>? place)
    {
        double x = 0, y = 0, line = 0, widest = 0;
        foreach (UIElement child in Children)
        {
            Size size = child.DesiredSize;
            if (x > 0 && x + size.Width > width + 0.5)
            {
                x = 0;
                y += line + Spacing;
                line = 0;
            }
            place?.Invoke(child, new Point(x, y));
            widest = Math.Max(widest, x + size.Width);
            x += size.Width + Spacing;
            line = Math.Max(line, size.Height);
        }
        return new Size(widest, y + line);
    }
}
