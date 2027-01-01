using System.ComponentModel;
using Microsoft.UI.Input;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Navigation;
using Windows.System;
using Windows.UI.Core;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Pages;

public sealed partial class DynamicSettingsPage : Page
{
    private ComboBox? _pinyinModeBox;
    private ComboBox? _shuangpinSchemeBox;
    private TextBlock? _shuangpinHint;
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
        _shuangpinHint = null;
        base.OnNavigatedFrom(e);
    }

    private void OnViewModelPropertyChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName is nameof(DynamicSettingsViewModel.Mode)
            or nameof(DynamicSettingsViewModel.ModeSchemeIndex)
            or nameof(DynamicSettingsViewModel.ShuangpinHint))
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
        else if (sender is TextBlock hint)
        {
            _shuangpinHint = hint;
        }
        SyncShuangpinUi();
    }

    private void SyncShuangpinUi()
    {
        if (ViewModel is not { } vm) return;
        _syncingShuangpin = true;
        try
        {
            if (_pinyinModeBox != null)
            {
                _pinyinModeBox.IsEnabled = vm.ShuangpinField?.IsAvailable ?? true;
                if (vm.CodeField != null && _pinyinModeBox.Items.Count == (int)InputMode.Code)
                    _pinyinModeBox.Items.Add(new ComboBoxItem { Content = "形码" });
                _pinyinModeBox.SelectedIndex = (int)vm.Mode;
            }
            if (_shuangpinSchemeBox != null)
            {
                IReadOnlyList<string> schemes = vm.ModeSchemes;
                if (!_shuangpinSchemeBox.Items.Cast<string>().SequenceEqual(schemes))
                    _shuangpinSchemeBox.ItemsSource = schemes;
                _shuangpinSchemeBox.Visibility = schemes.Count > 0 ? Visibility.Visible : Visibility.Collapsed;
                _shuangpinSchemeBox.IsEnabled = vm.ShuangpinField?.IsAvailable ?? true;
                int idx = vm.ModeSchemeIndex;
                if (idx >= 0 && idx < schemes.Count)
                    _shuangpinSchemeBox.SelectedIndex = idx;
            }
            if (_shuangpinHint != null)
            {
                _shuangpinHint.Text = vm.ShuangpinHint;
                _shuangpinHint.Visibility = vm.ShuangpinHint.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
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
        if (cb.SelectedIndex >= 0) vm.SetMode((InputMode)cb.SelectedIndex);
        SyncShuangpinUi();
    }

    private void ShuangpinScheme_Changed(object sender, SelectionChangedEventArgs e)
    {
        if (_syncingShuangpin || ViewModel is not { } vm || sender is not ComboBox cb) return;
        if (cb.SelectedIndex >= 0) vm.SetModeScheme(cb.SelectedIndex);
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

    private void KeyRecorder_PreviewKeyUp(object sender, KeyRoutedEventArgs e)
    {
        if ((sender as FrameworkElement)?.DataContext is KeyFieldViewModel field) e.Handled = field.HandleKeyUp((int)e.Key);
    }

    private void KeyRecorder_LostFocus(object sender, RoutedEventArgs e)
    {
        if ((sender as FrameworkElement)?.DataContext is KeyFieldViewModel { IsRecording: true } field)
        {
            field.IsRecording = false;
        }
    }
}
