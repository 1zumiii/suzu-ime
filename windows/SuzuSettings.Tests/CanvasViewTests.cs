using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using Xunit;

namespace SuzuSettings.Tests;

public class CanvasViewTests
{
    // 1.25 倍屏幕上的一张图：候选框 500×50 DIP，四周有光影
    private static CanvasPanel Panel(double scale) => new(100 * scale, 60 * scale, 500 * scale, 50 * scale, scale);
    private static (double Left, double Top, double Unit) Place(CanvasView v, double w, double h, double scale) =>
        v.Place(w, h, Panel(scale), 1.25);

    /// <summary>候选框左边缘在画布上的位置和它显示出来的宽度。</summary>
    private static (double X, double W) Shown(CanvasView v, double w, double h)
    {
        double scale = 1.25 * v.RenderScaleFor(1.25);
        var (left, _, unit) = Place(v, w, h, scale);
        return (left + Panel(scale).X * unit, Panel(scale).W * unit);
    }

    [Fact]
    public void Presets_really_change_the_size_even_when_it_no_longer_fits()
    {
        var v = new CanvasView();
        Assert.Equal(420 * 0.84, Shown(v, 420, 300).W, 3);   // 窄画布：自动缩到放得下
        Assert.True(v.IsFit && v.Zoom < 0.71);
        foreach (double z in new[] { 0.5, 1, 1.5, 2, 3, 4 })
        {
            v.SetZoom(z);
            Assert.Equal(500 * z, Shown(v, 420, 300).W, 3);
            Assert.Equal(z, v.Zoom);
            Assert.InRange(1.25 * v.RenderScaleFor(1.25), 1.25, 4);
        }
        v.Fit();
        Assert.Equal(420 * 0.84, Shown(v, 420, 300).W, 3);
    }

    [Theory]
    [InlineData(1.0, 4.0)]
    [InlineData(1.25, 3.2)]
    [InlineData(1.5, 4.0 / 1.5)]
    [InlineData(2.0, 2.0)]
    public void High_zoom_stays_sharp_up_to_4x_physical_pixels(double raster, double expectedScale)
    {
        var v = new CanvasView();
        v.SetZoom(4);
        Assert.Equal(expectedScale, v.RenderScaleFor(raster), 6);
        Assert.Equal(4.0, raster * v.RenderScaleFor(raster), 6);
    }

    [Theory]
    [InlineData(500, 50, 856, 540, 856 * 0.84 / 500)]   // 横排：按宽度放大
    [InlineData(200, 300, 856, 540, (540 - 144) / 300.0)]   // 竖排：按高度，避开工具栏
    [InlineData(120, 50, 856, 540, 2)]                  // 很短的候选框不会放得过大
    public void Fit_sizes_and_centers_the_panel_itself(double w, double h, double stageW, double stageH, double zoom)
    {
        // 左边的光影再宽，也不影响大小和位置
        foreach (double ring in new[] { 0.0, 360 })
        {
            var v = new CanvasView();
            var panel = new CanvasPanel(ring, 40, w, h, 1);
            var (left, top, unit) = v.Place(stageW, stageH, panel, 1);
            Assert.Equal(zoom, v.Zoom, 6);
            Assert.InRange(left + (panel.X + w / 2) * unit, stageW / 2 - 0.5, stageW / 2 + 0.5);
            Assert.InRange(top + (panel.Y + h / 2) * unit, stageH / 2 - 0.5, stageH / 2 + 0.5);
            Assert.InRange(v.RenderScale, zoom - 0.02, 2);
        }
    }

    [Fact]
    public void Fit_centers_the_panel_together_with_what_sticks_out()
    {
        // “投币梦游”：左边的摇杆伸出去 38，右边 3
        var reach = new CanvasReach(38, 14, 3, 11);
        var v = new CanvasView();
        var panel = new CanvasPanel(60, 40, 399, 39, 1, reach);
        var (left, top, unit) = v.Place(685, 433, panel, 1);
        double x0 = left + (panel.X - reach.Left) * unit, x1 = left + (panel.X + panel.W + reach.Right) * unit;
        double y0 = top + (panel.Y - reach.Top) * unit, y1 = top + (panel.Y + panel.H + reach.Bottom) * unit;
        Assert.InRange(x0 - (685 - x1), -1, 1);   // 两边留白一样
        Assert.InRange(y0 - (433 - y1), -1, 1);
        Assert.True(x0 > 685 * 0.03);
        v.PanBy(10, 0);   // 从适合窗口直接拖，不跳
        Assert.Equal(left + 10, v.Place(685, 433, panel, 1).Left, 0);

        // 放得下时，装置不影响大小
        v.Fit();
        v.Place(685, 433, panel with { Reach = new(10, 5, 10, 5) }, 1);
        Assert.Equal(685 * 0.84 / 399, v.Zoom, 6);
    }

    /// <summary>窗口变窄时先收起大纲，再窄就上下排；记住的大小不变，窗口宽回来就恢复。</summary>
    [Theory]
    [InlineData(1320, 900, 244, true, 460, 380)]
    [InlineData(1000, 900, 244, true, 416, 380)]
    [InlineData(820, 900, 190, true, 290, 380)]
    [InlineData(819, 900, 0, true, 460, 380)]
    [InlineData(629, 300, 0, false, 629, 150)]
    public void Studio_panes_give_way_to_the_stage(double width, double height, double outliner, bool side, double inspector, double drawer)
    {
        var layout = new StudioLayout { Inspector = 900, Drawer = 900, DrawerOpen = true };
        Assert.Equal(new StudioPanes(outliner, side, inspector, drawer), layout.Arrange(width, height));
        layout.DrawerOpen = false;
        Assert.Equal((0, 900), (layout.Arrange(width, height).Drawer, layout.Inspector));
    }

    [Theory]
    [InlineData("{\"Outliner\":224,\"Inspector\":328}", 244, 344)]
    [InlineData("{\"Outliner\":260,\"Inspector\":300}", 260, 300)]
    public void Old_default_widths_follow_the_new_ones(string saved, double outliner, double inspector)
    {
        string dir = Directory.CreateTempSubdirectory("suzu-layout-").FullName;
        try
        {
            File.WriteAllText(Path.Combine(dir, "studio_layout.json"), saved);
            StudioLayout layout = StudioLayout.Load(dir);
            Assert.Equal((outliner, inspector), (layout.Outliner, layout.Inspector));
        }
        finally
        {
            Directory.Delete(dir, recursive: true);
        }
    }

    [Fact]
    public void Fit_settles_on_one_render_scale()
    {
        // 出图倍数变了，候选框像素取整会让倍数微动，不能因此来回重画
        for (double stage = 300; stage < 1400; stage += 0.5)
        {
            var v = new CanvasView();
            double scale = v.RenderScale;
            for (int i = 0; i < 4; i++)
            {
                double s = 1.25 * v.RenderScale;
                scale = v.RenderScale;
                v.Place(stage, 540, new CanvasPanel(0, 0, Math.Round(501.3 * s), Math.Round(50.4 * s), s), 1.25);
            }
            Assert.Equal(scale, v.RenderScale);
        }
    }

    [Fact]
    public void Label_shows_the_zoom()
    {
        var v = new CanvasView();
        Shown(v, 856, 540);
        Assert.True(v.IsFit);
        v.ZoomBy(1.15, 0, 0);
        Assert.Equal("165%", v.Label);
        v.SetZoom(1);
        Assert.Equal("100%", v.Label);
        v.Fit();
        Assert.True(v.IsFit);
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
        Assert.Equal(78, Shown(v, 900, 400).X + w, 0);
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
