using SuzuSettings.Services;
using Xunit;

namespace SuzuSettings.Tests;

// 照 Mac：进入 Syzygy 自动切深色、退出切回浅色，只在模式真正变化时切；老用户升级时补切一次
public sealed class SyzygyThemeStateTests : IDisposable
{
    private readonly string _dir = Path.Combine(Path.GetTempPath(), "suzu-syzygy-" + Guid.NewGuid().ToString("N"));

    public void Dispose()
    {
        try { Directory.Delete(_dir, true); } catch (IOException) { }
    }

    [Fact]
    public void Upgrading_user_already_in_syzygy_is_switched_to_dark_once()
    {
        Assert.Equal(SettingsThemeState.Dark, new SyzygyThemeState(_dir).OnInitial(syzygy: true));
        // 之后再打开窗口不再切：用户手动切回浅色后保持浅色
        Assert.Null(new SyzygyThemeState(_dir).OnInitial(syzygy: true));
    }

    [Fact]
    public void New_user_not_in_syzygy_keeps_theme()
    {
        Assert.Null(new SyzygyThemeState(_dir).OnInitial(syzygy: false));
        Assert.Null(new SyzygyThemeState(_dir).OnInitial(syzygy: false));
    }

    [Fact]
    public void Switching_mode_toggles_theme_only_on_real_changes()
    {
        var s = new SyzygyThemeState(_dir);
        Assert.Null(s.OnInitial(syzygy: false));
        Assert.Null(s.OnChanged(syzygy: false));                      // 模型页加载出同样的状态
        Assert.Equal(SettingsThemeState.Dark, s.OnChanged(syzygy: true));
        Assert.Null(s.OnChanged(syzygy: true));
        Assert.Equal(SettingsThemeState.Light, s.OnChanged(syzygy: false));
    }

    [Fact]
    public void Leaving_syzygy_elsewhere_switches_back_to_light_on_next_open()
    {
        var s = new SyzygyThemeState(_dir);
        s.OnInitial(syzygy: true);
        // 在 Mac 或别的窗口里退出了 Syzygy
        Assert.Equal(SettingsThemeState.Light, new SyzygyThemeState(_dir).OnInitial(syzygy: false));
        // 再进入时重新切深色
        Assert.Equal(SettingsThemeState.Dark, new SyzygyThemeState(_dir).OnInitial(syzygy: true));
    }
}
