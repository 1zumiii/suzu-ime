using SuzuSettings.Models;
using Windows.Foundation;
using Xunit;

namespace SuzuSettings.Tests;

public sealed class PopupPlaceTests
{
    [Theory]
    [InlineData(100, 50, 100, 50)]
    [InlineData(-30, -5, 0, 0)]
    [InlineData(900, 700, 680, 200)]
    public void Stays_inside_the_window(double x, double y, double left, double top) =>
        Assert.Equal(new Point(left, top), PopupPlace.Keep(new(x, y), new(320, 500), new(1000, 700)));

    [Fact]
    public void Title_stays_reachable_when_the_window_is_too_small() =>
        Assert.Equal(new Point(0, 0), PopupPlace.Keep(new(40, 40), new(320, 500), new(300, 400)));
}
