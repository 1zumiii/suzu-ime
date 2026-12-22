using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

public class CanvasViewTests
{
    // 1.25 倍屏幕上的一张图：候选框 500×50 DIP，四周有光影
    private static CanvasPanel Panel(double scale) => new(100 * scale, 60 * scale, 500 * scale, 50 * scale, scale);
    private static (double Left, double Top, double Unit) Place(CanvasView v, double w, double h, double scale) =>
        v.Place(w, h, 700 * scale, 170 * scale, Panel(scale), 1.25);

    /// <summary>候选框左边缘在画布上的位置和它显示出来的宽度。</summary>
    private static (double X, double W) Shown(CanvasView v, double w, double h)
    {
        double scale = 1.25 * v.RenderScale;
        var (left, _, unit) = Place(v, w, h, scale);
        return (left + Panel(scale).X * unit, Panel(scale).W * unit);
    }

    [Fact]
    public void Presets_really_change_the_size_even_when_it_no_longer_fits()
    {
        var v = new CanvasView();
        Assert.Equal(500, Shown(v, 900, 400).W, 3);
        Assert.InRange(Shown(v, 420, 300).W, 1, 320);   // 窄画布：自动缩到放得下
        Assert.True(v.IsFit && v.Zoom < 0.7);
        foreach (double z in new[] { 0.5, 1, 1.5, 2, 3, 4 })
        {
            v.SetZoom(z);
            Assert.Equal(500 * z, Shown(v, 420, 300).W, 3);
            Assert.Equal(z, v.Zoom);
            Assert.InRange(v.RenderScale, 1, 2);
        }
        v.Fit();
        Assert.True(Shown(v, 420, 300).W < 320);
    }

    [Fact]
    public void Wheel_keeps_the_point_under_the_cursor()
    {
        var v = new CanvasView();
        Shown(v, 900, 400);
        double At(double stageX) { var (x, w) = Shown(v, 900, 400); return (stageX - x) / w; }   // 光标落在候选框的几分之几处
        double before = At(600);
        for (int i = 0; i < 6; i++) v.ZoomBy(1.15, 600 - 450, 0);
        Assert.InRange(At(600), before - 0.003, before + 0.003);   // 位置对齐到整像素，差不到一个像素
        Assert.True(v.Zoom > 2);
        for (int i = 0; i < 60; i++) v.ZoomBy(1.15, 0, 0);
        Assert.Equal(CanvasView.Max, v.Zoom);
        for (int i = 0; i < 90; i++) v.ZoomBy(1 / 1.15, 0, 0);
        Assert.Equal(CanvasView.Min, v.Zoom);
    }

    [Fact]
    public void Panning_moves_from_where_it_is_and_cannot_lose_the_panel()
    {
        var v = new CanvasView();
        double x = Shown(v, 900, 400).X;
        v.PanBy(40, 0);   // 从适合窗口直接拖，不跳
        Assert.Equal(x + 40, Shown(v, 900, 400).X, 0);
        v.PanBy(-5000, 5000);
        var (left, w) = Shown(v, 900, 400);
        Assert.Equal(48, left + w, 0);
        v.PanBy(30, 0);   // 拖过头的部分不攒着
        Assert.Equal(78, Shown(v, 900, 400).X + 500, 0);
    }

    [Fact]
    public void Zoomed_in_view_can_reach_both_ends_of_the_panel()
    {
        var v = new CanvasView();
        v.SetZoom(3.4);   // 候选框 1700 宽，画布只有 640
        v.PanBy(5000, 0);
        Assert.True(Shown(v, 640, 380).X > 320);
        v.PanBy(-9000, 0);
        var (left, w) = Shown(v, 640, 380);
        Assert.True(left + w < 320);
    }
}
