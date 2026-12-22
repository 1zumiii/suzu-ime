using SuzuSettings.Models;
using Xunit;

namespace SuzuSettings.Tests;

/// <summary>预览装饰几何与候选框 skin_geometry.cpp 的约定一致（数值取自 skin_unit_tests.cpp 的同类用例）。</summary>
public class DecorGeometryTests
{
    [Fact]
    public void PiecesSitOutsideTheBox()
    {
        Assert.Equal(new DecorRect(-6, -4, 6, 4), DecorGeometry.PieceRect("top_left", 6, 4, 100, 30, 0, 0));
        Assert.Equal(new DecorRect(0, 30, 100, 4), DecorGeometry.PieceRect("bottom", 6, 4, 100, 30, 0, 0));
        Assert.Equal(new DecorRect(102, -1, 6, 30), DecorGeometry.PieceRect("right", 6, 4, 100, 30, 2, -1));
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
