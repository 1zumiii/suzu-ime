using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Navigation;
using SuzuSettings.Models;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;
using SuzuSettings.Views;

namespace SuzuSettings.Pages;

public sealed partial class AppearancePage : Page
{
    public AppearancePage()
    {
        InitializeComponent();
        ActualThemeChanged += (_, _) => SyncSystemTheme();
    }

    public AppearanceViewModel? ViewModel { get; private set; }

    protected override void OnNavigatedTo(NavigationEventArgs e)
    {
        base.OnNavigatedTo(e);
        ViewModel = e.Parameter as AppearanceViewModel;
        if (ViewModel != null)
        {
            ViewModel.SetInstalledFonts(SystemFonts.List());
            SyncSystemTheme();
        }
        Bindings.Update();
    }

    // Frame 每次导航都会新建页面，而视图模型是同一个。离开时停掉 x:Bind 的监听，
    // 否则已卸载的旧页面仍会响应视图模型的变更（外观页因此出现过越界崩溃）。
    protected override void OnNavigatedFrom(NavigationEventArgs e)
    {
        Bindings.StopTracking();
        base.OnNavigatedFrom(e);
    }

    /// <summary>“跟随系统”时预览按设置程序当前的深浅色画。</summary>
    private void SyncSystemTheme()
    {
        if (ViewModel != null) ViewModel.SystemIsDark = ActualTheme == ElementTheme.Dark;
    }

    private void Preset_Click(object sender, RoutedEventArgs e)
    {
        if (sender is FrameworkElement { Tag: AppearancePreset preset })
        {
            ViewModel?.ApplyPresetCommand.Execute(preset);
        }
    }

    private void Swatch_ColorPicked(object? sender, string hex)
    {
        if (sender is ColorSwatchButton swatch) ViewModel?.SetColor(swatch.Key, hex);
    }
}
