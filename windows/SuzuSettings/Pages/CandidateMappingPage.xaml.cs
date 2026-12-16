using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Navigation;
using SuzuSettings.ViewModels;

using SuzuSettings.Services;

namespace SuzuSettings.Pages;

/// <summary>候选映射页。业务逻辑都在 <see cref="CandidateMappingViewModel"/>。</summary>
public sealed partial class CandidateMappingPage : Page
{
    public CandidateMappingPage()
    {
        InitializeComponent();
    }

    public CandidateMappingViewModel? ViewModel { get; private set; }

    protected override void OnNavigatedTo(NavigationEventArgs e)
    {
        base.OnNavigatedTo(e);
        ViewModel = e.Parameter as CandidateMappingViewModel;
        if (ViewModel != null) ViewModel.PropertyChanged += OnViewModelPropertyChanged;
        Bindings.Update();
        UpdateStatusStyle();
    }

    protected override void OnNavigatedFrom(NavigationEventArgs e)
    {
        if (ViewModel != null)
        {
            ViewModel.PropertyChanged -= OnViewModelPropertyChanged;
            _ = ViewModel.CommitOrCancelAsync();
        }
        Bindings.StopTracking();
        // 同造词工坊页：视图模型缓存复用，离开时断开列表数据源，免得旧页面收到 Rows 的集合通知时抛异常
        RowsRepeater.ItemsSource = null;
        base.OnNavigatedFrom(e);
    }

    private void OnViewModelPropertyChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName == nameof(CandidateMappingViewModel.HasError)) UpdateStatusStyle();
        if (e.PropertyName == nameof(CandidateMappingViewModel.Editing) && ViewModel?.Editing is { } row) FocusEditor(row);
    }

    private void UpdateStatusStyle()
    {
        if (ViewModel == null) return;
        var brush = ThemeBrushes.Get(ViewModel.HasError ? "SystemFillColorCriticalBrush" : "TextFillColorSecondaryBrush");
        StatusIcon.Foreground = brush;
        StatusLabel.Foreground = brush;
    }

    private static CandidateMappingRowViewModel? RowOf(object sender) =>
        (sender as FrameworkElement)?.Tag as CandidateMappingRowViewModel;

    private async void OnAddClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel != null) await ViewModel.AddAsync();
    }

    private void OnRowTapped(object sender, TappedRoutedEventArgs e)
    {
        e.Handled = true;
        RowOf(sender)?.BeginEdit();
    }

    private void OnEditClick(object sender, RoutedEventArgs e) => RowOf(sender)?.BeginEdit();

    private async void OnDeleteClick(object sender, RoutedEventArgs e)
    {
        if (RowOf(sender) is { } row) await row.RemoveAsync();
    }

    private async void OnCommitClick(object sender, RoutedEventArgs e)
    {
        if (RowOf(sender) is { } row) await row.CommitAsync();
    }

    private void OnCancelClick(object sender, RoutedEventArgs e) => RowOf(sender)?.Cancel();

    private async void OnReloadClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel != null) await ViewModel.ReloadAsync();
    }

    private void OnEditorTapped(object sender, TappedRoutedEventArgs e) => e.Handled = true;

    /// <summary>点列表外的空白处：填全了就保存，否则放弃这一行。</summary>
    private async void OnBackgroundTapped(object sender, TappedRoutedEventArgs e)
    {
        if (ViewModel?.Editing != null) await ViewModel.CommitOrCancelAsync();
    }

    private async void OnEditKeyDown(object sender, KeyRoutedEventArgs e)
    {
        if (RowOf(sender) is not { } row) return;
        if (e.Key == Windows.System.VirtualKey.Enter)
        {
            e.Handled = true;
            if (row.CanCommit) await row.CommitAsync();
        }
        else if (e.Key == Windows.System.VirtualKey.Escape)
        {
            e.Handled = true;
            row.Cancel();
        }
    }

    /// <summary>进入编辑时把焦点放到这一行的“拼音或词”框。</summary>
    private void FocusEditor(CandidateMappingRowViewModel row)
    {
        DispatcherQueue.TryEnqueue(() =>
        {
            TextBox? box = FindKeyBox(RootGrid, row);
            box?.Focus(FocusState.Programmatic);
        });
    }

    private static TextBox? FindKeyBox(DependencyObject root, CandidateMappingRowViewModel row)
    {
        int n = VisualTreeHelper.GetChildrenCount(root);
        for (int i = 0; i < n; i++)
        {
            DependencyObject child = VisualTreeHelper.GetChild(root, i);
            if (child is TextBox tb && tb.Tag == row && tb.PlaceholderText == "拼音或词") return tb;
            if (FindKeyBox(child, row) is { } found) return found;
        }
        return null;
    }
}
