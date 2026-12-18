using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.ViewModels;
using Windows.UI;

namespace SuzuSettings.Views;

/// <summary>
/// 方寸绘境预览里候选框的阴影，放在候选框后面、与它同格同大。
/// 用几层逐渐外扩、各自半透明的圆角矩形近似模糊：每层透明度相同，叠在一起时中间最深、边缘渐淡。
/// 自定义阴影按 <see cref="PanelLook"/> 的大小、模糊和偏移画；系统默认画一圈固定的淡阴影；“无”时不画。
/// </summary>
/// <remarks>
/// TODO(windows): 这只是近似，模糊较大时能看出分层。要和候选框一致，可改用 Composition 的
/// DropShadow（Compositor.CreateDropShadow，BlurRadius、Color、Offset）挂在一个 SpriteVisual 上，
/// 其 Mask 取候选框形状；DropShadow 不支持“大小”（外扩），需先把 SpriteVisual 放大 spread。
/// </remarks>
public sealed class SoftShadow : Grid
{
    public static readonly DependencyProperty LookProperty = DependencyProperty.Register(
        nameof(Look), typeof(PanelLook), typeof(SoftShadow), new PropertyMetadata(null, (d, _) => ((SoftShadow)d).Rebuild()));

    public static readonly DependencyProperty RadiusProperty = DependencyProperty.Register(
        nameof(Radius), typeof(double), typeof(SoftShadow), new PropertyMetadata(0.0, (d, _) => ((SoftShadow)d).Rebuild()));

    private const int MaxLayers = 8;

    public SoftShadow()
    {
        IsHitTestVisible = false;
    }

    public PanelLook? Look
    {
        get => (PanelLook?)GetValue(LookProperty);
        set => SetValue(LookProperty, value);
    }

    /// <summary>候选框的圆角半径。</summary>
    public double Radius
    {
        get => (double)GetValue(RadiusProperty);
        set => SetValue(RadiusProperty, value);
    }

    private void Rebuild()
    {
        Children.Clear();
        PanelLook? look = Look;
        if (look == null) return;
        Color color;
        double spread, blur, x, y;
        if (look.HasCustomShadow)
        {
            color = UiConverters.HexColor(look.ShadowColor);
            (spread, blur, x, y) = (look.ShadowSpread, look.ShadowRadius, look.ShadowX, look.ShadowY);
        }
        else if (look.SystemShadow)
        {
            // 系统默认：接近 Windows 弹出菜单的淡阴影。
            color = Color.FromArgb(0x30, 0, 0, 0);
            (spread, blur, x, y) = (0, 8, 0, 2);
        }
        else
        {
            return;
        }
        if (color.A == 0) return;

        int layers = blur <= 0 ? 1 : Math.Clamp((int)Math.Ceiling(blur / 2), 2, MaxLayers);
        byte alpha = (byte)Math.Max(1, Math.Round(color.A / (double)layers));
        var brush = new SolidColorBrush(Color.FromArgb(alpha, color.R, color.G, color.B));
        for (int i = 0; i < layers; i++)
        {
            // 半强度落在 spread 处：各层外扩从 spread - blur/2 到 spread + blur/2 均匀分布。
            double outset = blur <= 0 ? spread : spread - blur / 2 + blur * (i + 0.5) / layers;
            Children.Add(new Border
            {
                Background = brush,
                Margin = new Thickness(-outset + x, -outset + y, -outset - x, -outset - y),
                CornerRadius = new CornerRadius(Math.Max(0, Radius + outset)),
            });
        }
    }
}
