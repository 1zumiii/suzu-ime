using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Markup;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;
using SuzuSettings.Services;
using Path = Microsoft.UI.Xaml.Shapes.Path;

namespace SuzuSettings.Views;

/// <summary>24×24 网格上的线框图标：线条颜色取 Foreground。</summary>
public abstract class PleromaGlyph : UserControl
{
    private readonly List<(Path Path, double Opacity)> _paths = new();

    protected PleromaGlyph()
    {
        IsTabStop = false;
        Width = Height = 16;
        var canvas = new Canvas { Width = 24, Height = 24 };
        foreach ((string data, double opacity, double thickness) in Strokes())
        {
            var p = new Path
            {
                Data = (Geometry)XamlBindingHelper.ConvertValue(typeof(Geometry), data),
                StrokeThickness = thickness,
                StrokeLineJoin = PenLineJoin.Round,
                StrokeStartLineCap = PenLineCap.Round,
                StrokeEndLineCap = PenLineCap.Round,
                Opacity = opacity,
            };
            _paths.Add((p, opacity));
            canvas.Children.Add(p);
        }
        Content = new Viewbox { Child = canvas, Stretch = Stretch.Uniform };
        RegisterPropertyChangedCallback(ForegroundProperty, (_, _) => ApplyStroke());
        Loaded += (_, _) => ApplyStroke();
        AutomationProperties_Hide();
    }

    /// <summary>Thickness 为 0 时填实，不描边。</summary>
    protected abstract IEnumerable<(string Data, double Opacity, double Thickness)> Strokes();

    private void ApplyStroke()
    {
        foreach ((Path p, _) in _paths)
        {
            if (p.StrokeThickness > 0) p.Stroke = Foreground;
            else p.Fill = Foreground;
        }
    }

    private void AutomationProperties_Hide() =>
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetAccessibilityView(
            this, Microsoft.UI.Xaml.Automation.Peers.AccessibilityView.Raw);
}

/// <summary>Syzygy 双环标识（两环相交）。</summary>
public sealed class SyzygyRingsGlyph : PleromaGlyph
{
    // r = 0.29 × 24，两环圆心各偏 0.62 r
    protected override IEnumerable<(string, double, double)> Strokes()
    {
        yield return ("M14.65,12 A6.96,6.96 0 1 1 0.73,12 A6.96,6.96 0 1 1 14.65,12 Z", 1, 1.8);
        yield return ("M23.27,12 A6.96,6.96 0 1 1 9.35,12 A6.96,6.96 0 1 1 23.27,12 Z", 1, 1.8);
    }
}

/// <summary>原初（Arche）的标识：四角星。</summary>
public sealed class ArcheGlyph : PleromaGlyph
{
    protected override IEnumerable<(string, double, double)> Strokes()
    {
        yield return ("M12,0.7 L14.7,9.3 L23.3,12 L14.7,14.7 L12,23.3 L9.3,14.7 L0.7,12 L9.3,9.3 Z", 1, 0);
    }
}

/// <summary>汇流（Henosis）的标识：同心环。</summary>
public sealed class HenosisGlyph : PleromaGlyph
{
    protected override IEnumerable<(string, double, double)> Strokes()
    {
        yield return ("M1.2,12 A10.8,10.8 0 1 1 22.8,12 A10.8,10.8 0 1 1 1.2,12 Z", 1, 1.6);
        yield return ("M5,12 A7,7 0 1 1 19,12 A7,7 0 1 1 5,12 Z", 1, 1.6);
        yield return ("M8.9,12 A3.1,3.1 0 1 1 15.1,12 A3.1,3.1 0 1 1 8.9,12 Z", 1, 0);
    }
}

/// <summary>“精排模型”图标：两条交错的椭圆轨道，中间一点。</summary>
public sealed class RefinerModelGlyph : PleromaGlyph
{
    protected override IEnumerable<(string, double, double)> Strokes()
    {
        yield return ("M4.34,18.43 A10,4.6 -40 1 1 19.66,5.57 A10,4.6 -40 1 1 4.34,18.43 Z", 1, 1.5);
        yield return ("M4.34,5.57 A10,4.6 40 1 1 19.66,18.43 A10,4.6 40 1 1 4.34,5.57 Z", 1, 1.5);
        yield return ("M10,12 A2,2 0 1 1 14,12 A2,2 0 1 1 10,12 Z", 1, 0);
    }
}

/// <summary>“基础模型”图标：线框四面体，背面的棱较淡。</summary>
public sealed class BaseModelGlyph : PleromaGlyph
{
    protected override IEnumerable<(string, double, double)> Strokes()
    {
        yield return ("M12,2.5 L3,16.5 L11,21.5 L21,16.5 Z M12,2.5 L11,21.5", 1, 1.5);
        yield return ("M3,16.5 L21,16.5", 0.4, 1.5);
    }
}

/// <summary>“协同模型”图标：八芒星（四长四短）。</summary>
public sealed class PartnerModelGlyph : PleromaGlyph
{
    protected override IEnumerable<(string, double, double)> Strokes()
    {
        yield return ("M12,2 L12.88,9.88 L16.1,7.9 L14.12,11.12 L22,12 L14.12,12.88 L16.1,16.1 L12.88,14.12 " +
                      "L12,22 L11.12,14.12 L7.9,16.1 L9.88,12.88 L2,12 L9.88,11.12 L7.9,7.9 L11.12,9.88 Z", 1, 1.5);
    }
}

/// <summary>
/// 组合下拉框里的模型名：展开的列表里是“短名（说明）”，选中后框里只显示短名（同 Mac 的 chip）。
/// ComboBox 的列表项和选中框共用 ItemTemplate，这里按自己是否在 ComboBoxItem 里决定显示哪个。
/// </summary>
public sealed class ModelChoiceLabel : UserControl
{
    private readonly TextBlock _text = new() { VerticalAlignment = VerticalAlignment.Center, TextTrimming = TextTrimming.CharacterEllipsis };
    private PleromaModel? _model;
    private bool _inList;

    public ModelChoiceLabel()
    {
        IsTabStop = false;
        Content = _text;
        Loaded += (_, _) =>
        {
            _inList = false;
            for (DependencyObject? p = VisualTreeHelper.GetParent(this); p != null; p = VisualTreeHelper.GetParent(p))
            {
                if (p is ComboBoxItem) { _inList = true; break; }
                if (p is ComboBox) break;
            }
            Refresh();
        };
    }

    public PleromaModel? Model
    {
        get => _model;
        set
        {
            _model = value;
            Refresh();
        }
    }

    private void Refresh() => _text.Text = _model == null ? "" : _inList ? _model.DisplayTitle : _model.ShortTitle;
}
