using System.ComponentModel;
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
    private ComboBox? _pinyinModeBox;
    private ComboBox? _shuangpinSchemeBox;
    private StackPanel? _pendingRow;
    private TextBlock? _pendingText;
    private Button? _deployButton;
    private bool _syncingShuangpin;

    public DynamicSettingsPage()
    {
        InitializeComponent();
    }

    public DynamicSettingsViewModel? ViewModel { get; private set; }

    protected override void OnNavigatedTo(NavigationEventArgs e)
    {
        base.OnNavigatedTo(e);
        if (ViewModel != null) ViewModel.PropertyChanged -= OnViewModelPropertyChanged;
        ViewModel = e.Parameter as DynamicSettingsViewModel;
        if (ViewModel != null) ViewModel.PropertyChanged += OnViewModelPropertyChanged;
        Bindings.Update();
        SyncShuangpinUi();
    }

    // Frame 每次导航都会新建页面，而视图模型是同一个。离开时停掉 x:Bind 的监听，
    // 否则已卸载的旧页面仍会响应视图模型的变更（外观页因此出现过越界崩溃）。
    protected override void OnNavigatedFrom(NavigationEventArgs e)
    {
        if (ViewModel != null) ViewModel.PropertyChanged -= OnViewModelPropertyChanged;
        Bindings.StopTracking();
        _pinyinModeBox = null;
        _shuangpinSchemeBox = null;
        _pendingRow = null;
        _pendingText = null;
        _deployButton = null;
        base.OnNavigatedFrom(e);
    }

    private void OnViewModelPropertyChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName is nameof(DynamicSettingsViewModel.IsShuangpin)
            or nameof(DynamicSettingsViewModel.ShuangpinSchemes)
            or nameof(DynamicSettingsViewModel.ShuangpinPending)
            or nameof(DynamicSettingsViewModel.ShuangpinDeployRequested)
            or nameof(DynamicSettingsViewModel.ShuangpinCompiled))
        {
            DispatcherQueue.TryEnqueue(SyncShuangpinUi);
        }
    }

    private void ShuangpinRow_Loaded(object sender, RoutedEventArgs e)
    {
        if (sender is ComboBox cb)
        {
            if (cb.Name == "PinyinModeBox") _pinyinModeBox = cb;
            else if (cb.Name == "ShuangpinSchemeBox") _shuangpinSchemeBox = cb;
        }
        else if (sender is StackPanel sp && Equals(sp.Tag, "ShuangpinPendingRow"))
        {
            _pendingRow = sp;
            _pendingText = sp.Children.OfType<TextBlock>().FirstOrDefault(t => Equals(t.Tag, "ShuangpinPendingText"));
            _deployButton = sp.Children.OfType<Button>().FirstOrDefault(b => Equals(b.Tag, "ShuangpinDeployButton"));
        }
        SyncShuangpinUi();
    }

    private void SyncShuangpinUi()
    {
        if (ViewModel is not { } vm) return;
        _syncingShuangpin = true;
        try
        {
            bool isShuangpin = vm.IsShuangpin;
            if (_pinyinModeBox != null)
            {
                _pinyinModeBox.IsEnabled = vm.ShuangpinField?.IsAvailable ?? true;
                _pinyinModeBox.SelectedIndex = isShuangpin ? 1 : 0;
            }
            if (_shuangpinSchemeBox != null)
            {
                IReadOnlyList<string> schemes = vm.ShuangpinSchemes;
                if (_shuangpinSchemeBox.Items.Count != schemes.Count)
                    _shuangpinSchemeBox.ItemsSource = schemes;
                _shuangpinSchemeBox.Visibility = isShuangpin ? Visibility.Visible : Visibility.Collapsed;
                _shuangpinSchemeBox.IsEnabled = vm.ShuangpinField?.IsAvailable ?? true;
                int idx = vm.ShuangpinField != null ? vm.ShuangpinField.SelectedIndex - 1 : -1;
                if (isShuangpin && idx >= 0 && idx < schemes.Count)
                    _shuangpinSchemeBox.SelectedIndex = idx;
            }
            if (_pendingRow != null)
            {
                bool pending = vm.ShuangpinPending;
                bool requested = vm.ShuangpinDeployRequested;
                _pendingRow.Visibility = pending ? Visibility.Visible : Visibility.Collapsed;
                if (_pendingText != null)
                    _pendingText.Text = requested ? "正在重新部署…" : "重新部署后生效";
                if (_deployButton != null)
                    _deployButton.Visibility = requested ? Visibility.Collapsed : Visibility.Visible;
            }
        }
        finally
        {
            _syncingShuangpin = false;
        }
    }

    private void PinyinMode_Changed(object sender, SelectionChangedEventArgs e)
    {
        if (_syncingShuangpin || ViewModel is not { } vm || sender is not ComboBox cb) return;
        vm.SetPinyinMode(cb.SelectedIndex == 1);
        SyncShuangpinUi();
    }

    private void ShuangpinScheme_Changed(object sender, SelectionChangedEventArgs e)
    {
        if (_syncingShuangpin || ViewModel is not { } vm || sender is not ComboBox cb) return;
        if (cb.SelectedIndex >= 0) vm.SetShuangpinScheme(cb.SelectedIndex);
    }

    private async void ShuangpinDeploy_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is { } vm) await vm.DeployShuangpinAsync();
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
