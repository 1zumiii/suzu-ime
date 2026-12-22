using SuzuSettings.Models;
using Xunit;

namespace SuzuSettings.Tests;

public class ClickTrackerTests
{
    private readonly ClickTracker _t = new(timeoutMs: 1000, slackMs: 250);

    [Fact]
    public void Delivered_clicks_are_never_reported_whichever_side_sees_them_first()
    {
        for (long now = 0; now < 20_000; now += 400)
        {
            if (now % 800 == 0) { _t.Down(now); Assert.Null(_t.Received(now + 5)); }
            else { Assert.Null(_t.Received(now)); _t.Down(now + 15); }
            Assert.Null(_t.Check(now + 20));
        }
        Assert.Null(_t.Check(60_000));
    }

    [Fact]
    public void Lost_clicks_are_counted_until_one_gets_through()
    {
        _t.Down(0);
        Assert.Null(_t.Check(999));
        Assert.Equal(1, _t.Check(1000));
        Assert.Null(_t.Check(1100));     // 同一次只报一回
        _t.Down(2000);
        _t.Down(2300);
        Assert.Equal(3, _t.Check(3400));
        _t.Down(5000);
        Assert.Equal((3, 5010L), _t.Received(5010));
        Assert.Null(_t.Received(6000));
        Assert.Null(_t.Check(9000));
    }

    [Fact]
    public void A_click_that_closes_a_menu_is_not_a_lost_click()
    {
        _t.PopupSeen(4900);
        _t.Down(5000);
        Assert.Equal(1, _t.Check(6000));
        Assert.True(_t.ClosedPopup(5000, openNow: false));
        _t.Forgive();
        Assert.Null(_t.Received(6100));                       // 没有“恢复”可报
        Assert.False(_t.ClosedPopup(5000, openNow: true));    // 菜单没关掉：真的没反应
        Assert.False(_t.ClosedPopup(9000, openNow: false));   // 菜单早就关了，与这一下无关
    }

    [Fact]
    public void An_earlier_lost_click_is_still_reported_when_the_next_one_arrives()
    {
        _t.Down(0);
        _t.Down(500);
        Assert.Null(_t.Received(505));
        Assert.Equal(1, _t.Check(1000));
    }

    [Fact]
    public void A_stale_receipt_does_not_cover_a_later_lost_click()
    {
        Assert.Null(_t.Received(0));     // 触摸等轮询看不到的按下
        _t.Down(600);
        Assert.Equal(1, _t.Check(1600));
    }
}
