using SuzuSettings.Models;
using Xunit;

namespace SuzuSettings.Tests;

/// <summary>预览装饰几何与候选框 skin_geometry.cpp 的约定一致（数值取自 skin_unit_tests.cpp 的同类用例）。</summary>
public class DecorGeometryTests
{
    [Fact]
    public void HeightFitAlignsAndRepeats()
    {
        // 200×40 的框，100×20 的图：普通图片放大到 40 高、宽 200，正好一段
        var one = DecorGeometry.BackgroundTiles(200, 40, 100, 20, "height", 0.5, false, false, false);
        Assert.Equal(new DecorRect(0, 0, 200, 40), Assert.Single(one));

        // 窄图居中、宽度不足时显示底色
        var narrow = DecorGeometry.BackgroundTiles(200, 40, 20, 20, "height", 0.5, false, false, false);
        Assert.Equal(new DecorRect(80, 0, 40, 40), Assert.Single(narrow));

        // 重复：保留居中那一段的位置，向两边补齐
        var repeat = DecorGeometry.BackgroundTiles(200, 40, 20, 20, "height", 0.5, true, false, false);
        Assert.Equal(0, repeat[0].X);
        Assert.Contains(repeat, r => r.X == 80);
        Assert.True(repeat[^1].X + repeat[^1].W >= 200);

        // 像素画按整数倍放大到不低于框高，多出的上下均分
        var pixel = DecorGeometry.BackgroundTiles(100, 30, 10, 16, "height", 0, false, false, true);
        DecorRect p = Assert.Single(pixel);
        Assert.Equal(32, p.H);
        Assert.Equal(-1, p.Y);
        Assert.Equal(20, p.W);

        // 滚动：从左边铺起，多铺一段
        var scroll = DecorGeometry.BackgroundTiles(200, 40, 20, 20, "height", 0.5, false, true, false);
        Assert.Equal(6, scroll.Count);
        Assert.Equal(0, scroll[0].X);
    }

    [Fact]
    public void FillFitAndTile()
    {
        DecorRect fill = Assert.Single(DecorGeometry.BackgroundTiles(200, 40, 100, 100, "fill", 0, false, false, false));
        Assert.Equal(new DecorRect(0, -80, 200, 200), fill);
        DecorRect fit = Assert.Single(DecorGeometry.BackgroundTiles(200, 40, 100, 100, "fit", 0, false, false, false));
        Assert.Equal(new DecorRect(80, 0, 40, 40), fit);
        var tile = DecorGeometry.BackgroundTiles(50, 30, 20, 20, "tile", 0, false, false, false);
        Assert.Equal(6, tile.Count);
        Assert.Empty(DecorGeometry.BackgroundTiles(2000, 2000, 1, 1, "tile", 0, false, false, false));
    }

    [Fact]
    public void FrameRunsMatchCandidateWindow()
    {
        Assert.Equal(new[] { (0.0, 100.0) }, DecorGeometry.FrameRuns(100, 30, stretch: true, pixelated: false));
        var even = DecorGeometry.FrameRuns(100, 30, stretch: false, pixelated: false);
        Assert.Equal(3, even.Count);
        Assert.Equal(100.0 / 3, even[1].Length, 6);
        var pixel = DecorGeometry.FrameRuns(100, 30, stretch: false, pixelated: true);
        Assert.Equal(4, pixel.Count);
        Assert.Equal(70, pixel[2].Start);
        Assert.Empty(DecorGeometry.FrameRuns(0, 30, false, false));
    }

    [Fact]
    public void PiecesSitOutsideTheBox()
    {
        Assert.Equal(new DecorRect(-6, -4, 6, 4), DecorGeometry.PieceRect("top_left", 6, 4, 100, 30, 0, 0));
        Assert.Equal(new DecorRect(0, 30, 100, 4), DecorGeometry.PieceRect("bottom", 6, 4, 100, 30, 0, 0));
        Assert.Equal(new DecorRect(102, -1, 6, 30), DecorGeometry.PieceRect("right", 6, 4, 100, 30, 2, -1));
        Assert.True(DecorGeometry.IsCorner("bottom_right"));
        Assert.True(DecorGeometry.IsHorizontalEdge("top"));
    }

    [Fact]
    public void SlicesClampLikeServer()
    {
        Assert.Equal(new DecorRect(0, 0, 10, 10), DecorGeometry.SliceRect("top_left", 30, 30, 10, 10, 10, 10));
        Assert.Equal(new DecorRect(10, 20, 10, 10), DecorGeometry.SliceRect("bottom", 30, 30, 10, 10, 10, 10));
        // 与 skin_unit_tests 的 SliceRects(10,10,0,5,0,20) 一致：左块 10×10，上边没有
        Assert.Equal(new DecorRect(0, 0, 10, 10), DecorGeometry.SliceRect("left", 10, 10, 0, 5, 0, 20));
        Assert.True(DecorGeometry.SliceRect("top", 10, 10, 0, 5, 0, 20).IsEmpty);
    }

    [Fact]
    public void WidgetAnchors()
    {
        Assert.Equal(new DecorRect(8, -40, 30, 40), DecorGeometry.WidgetRect(200, 30, 40, 0, 8, 0));
        Assert.Equal(new DecorRect(85, -40, 30, 40), DecorGeometry.WidgetRect(200, 30, 40, 0.5, 0, 0));
        Assert.Equal(new DecorRect(162, -35, 30, 40), DecorGeometry.WidgetRect(200, 30, 40, 1, -8, 5));
    }

    [Fact]
    public void WidgetSnapsByCenter()
    {
        Assert.Equal((0.0, 10.0), DecorGeometry.SnapWidget(10, 30, 300));
        Assert.Equal((0.5, 5.0), DecorGeometry.SnapWidget(140, 30, 300));
        var right = DecorGeometry.SnapWidget(262, 30, 300);
        Assert.Equal(1.0, right.Anchor);
        Assert.Equal(-8.0, right.X);
    }
}
