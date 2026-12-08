using Microsoft.UI.Input;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Navigation;
using Windows.System;
using Windows.UI.Core;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Pages;

public sealed partial class DynamicSettingsPage : Page
{
    public DynamicSettingsPage()
    {
        InitializeComponent();
    }

    public DynamicSettingsViewModel? ViewModel { get; private set; }

    protected override void OnNavigatedTo(NavigationEventArgs e)
    {
        base.OnNavigatedTo(e);
        ViewModel = e.Parameter as DynamicSettingsViewModel;
        Bindings.Update();
    }

    // Frame 每次导航都会新建页面，而视图模型是同一个。离开时停掉 x:Bind 的监听，
    // 否则已卸载的旧页面仍会响应视图模型的变更（外观页因此出现过越界崩溃）。
    protected override void OnNavigatedFrom(NavigationEventArgs e)
    {
        Bindings.StopTracking();
        base.OnNavigatedFrom(e);
    }

    private void ResetDefaults_Click(object sender, RoutedEventArgs e)
    {
        ResetDefaultsFlyout.Hide();
        ViewModel?.ResetDefaultsCommand.Execute(null);
    }

    // 快捷键录制：按钮获得焦点时拦下按键（包括 Tab、空格、回车），不让按钮自己处理
    private void KeyRecorder_PreviewKeyDown(object sender, KeyRoutedEventArgs e)
    {
        if ((sender as FrameworkElement)?.DataContext is not KeyFieldViewModel field) return;
        static bool Down(VirtualKey k) =>
            InputKeyboardSource.GetKeyStateForCurrentThread(k).HasFlag(CoreVirtualKeyStates.Down);
        e.Handled = field.HandleKey(
            (int)e.Key,
            Down(VirtualKey.Control),
            Down(VirtualKey.Menu),
            Down(VirtualKey.Shift),
            Down(VirtualKey.LeftWindows) || Down(VirtualKey.RightWindows));
    }

    private void KeyRecorder_LostFocus(object sender, RoutedEventArgs e)
    {
        if ((sender as FrameworkElement)?.DataContext is KeyFieldViewModel { IsRecording: true } field)
        {
            field.IsRecording = false;
        }
    }
}
