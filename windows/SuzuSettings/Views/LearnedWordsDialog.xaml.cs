using System.ComponentModel;
using Microsoft.UI.Input;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using SuzuSettings.Models;
using SuzuSettings.ViewModels;
using Windows.ApplicationModel.DataTransfer;
using Windows.System;
using Windows.UI.Core;

namespace SuzuSettings.Views;

/// <summary>已学习词汇：搜索、筛选、多选与删除。业务逻辑都在 <see cref="LearnedWordsViewModel"/>。</summary>
public sealed partial class LearnedWordsDialog : ContentDialog
{
    private readonly LearnedWordsViewModel _vm;
    private readonly DispatcherTimer _searchDelay = new() { Interval = TimeSpan.FromMilliseconds(180) };
    private ScrollViewer? _scroller;

    public LearnedWordsDialog(XamlRoot root, LearnedWordsViewModel viewModel, LearnedRange range)
    {
        _vm = viewModel;
        InitializeComponent();
        XamlRoot = root;
        // 弹出层不继承窗口内容的主题：跟随左下角切换的浅色/深色
        if (root.Content is FrameworkElement host) RequestedTheme = host.ActualTheme;
        Body.Width = Math.Clamp(root.Size.Width - 96, 0, 680);
        Body.Height = Math.Clamp(root.Size.Height - 200, 240, 500);

        _searchDelay.Tick += (_, _) =>
        {
            _searchDelay.Stop();
            Load(_vm.Filter with { Query = SearchBox.Text.Trim() });
        };
        _vm.Updated += Render;
        _vm.PropertyChanged += OnViewModelPropertyChanged;
        List.Loaded += (_, _) => WatchScroll();
        Opened += (_, _) => SearchBox.IsTabStop = true;
        Closed += (_, _) =>
        {
            _searchDelay.Stop();
            _vm.Updated -= Render;
            _vm.PropertyChanged -= OnViewModelPropertyChanged;
            _vm.SetMultiSelect(false);
            // 视图模型还在用：断开列表，免得关掉的对话框再收到集合通知
            List.ItemsSource = null;
        };
        Load(LearnedFilter.Default with { Range = range });
    }

    private void Load(LearnedFilter filter) => _ = _vm.LoadAsync(filter);

    private void OnViewModelPropertyChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName == nameof(LearnedWordsViewModel.Rows)) List.ItemsSource = _vm.Rows;
    }

    private void Render()
    {
        if (!ReferenceEquals(List.ItemsSource, _vm.Rows)) List.ItemsSource = _vm.Rows;
        LearnedFilter f = _vm.Filter;
        CountLabel.Text = f.SameWords(LearnedFilter.Default) ? $"{_vm.AllTotal} 条" : $"{_vm.Total} / {_vm.AllTotal} 条";

        bool multi = _vm.IsMultiSelect, idle = !_vm.IsBusy;
        FilterBar.Visibility = UiConverters.ToVisibility(!multi);
        SelectBar.Visibility = UiConverters.ToVisibility(multi);
        AllCheck.Visibility = UiConverters.ToVisibility(multi);
        RangeLabel.Text = f.Range.Title(_vm.Now);
        ClearRangeButton.Visibility = UiConverters.ToVisibility(f.Range != LearnedRange.Any);
        SortLabel.Text = f.Sort == LearnedSort.Recent ? "最近学习" : "学习次数";
        SortRecent.IsChecked = f.Sort == LearnedSort.Recent;
        SortCount.IsChecked = f.Sort == LearnedSort.Count;
        SelectButton.IsEnabled = _vm.Total > 0;
        ClearItem.IsEnabled = _vm.CanClear;
        SelectedLabel.Text = $"已选 {_vm.SelectedCount} 条";
        DeleteButton.IsEnabled = _vm.SelectedCount > 0 && idle;
        AllCheck.IsEnabled = _vm.Total > 0;
        AllCheck.IsChecked = _vm.AllSelected;

        bool empty = _vm.Rows.Count == 0;
        LoadingRing.IsActive = empty && _vm.IsLoading;
        EmptyLabel.Text = empty && !_vm.IsLoading && !_vm.HasError ? EmptyNote() : "";
        ErrorLabel.Text = _vm.Error;
        HintLabel.Text = _vm.HasError ? "" : multi ? "按住 Shift 可连续多选" : "悬停单条可删除，或点击多选批量管理";
        // 一页没有占满列表时不会滚动，直接接着读
        DispatcherQueue.TryEnqueue(LoadMoreIfNeeded);
    }

    private string EmptyNote()
    {
        if (_vm.AllTotal == 0) return "还没有学习到词汇。继续输入，常用表达会出现在这里。";
        // 只留最近的一批词，更早的日子只剩次数；之后又打过的词算在后来那天
        if (_vm.Filter is { Query: "", Range: LearnedRange.OneDay d } && _vm.Activity.Any(a => a.Day == d.Day && a.Count > 0))
            return "这一天只保留了学习次数，词汇已被后来学习的内容取代。";
        return "没有符合条件的词汇。";
    }

    // ---------------------------------------------------------------- 滚到底接着读

    private void WatchScroll()
    {
        if (_scroller != null) return;
        _scroller = FindScroller(List);
        if (_scroller != null) _scroller.ViewChanged += (_, _) => LoadMoreIfNeeded();
    }

    private void LoadMoreIfNeeded()
    {
        if (_scroller == null || _vm.HasError || !_vm.HasMore || List.ItemsSource == null) return;
        if (_scroller.VerticalOffset + _scroller.ViewportHeight * 2 >= _scroller.ExtentHeight) _ = _vm.LoadMoreAsync();
    }

    private static ScrollViewer? FindScroller(DependencyObject node)
    {
        for (int i = 0, n = VisualTreeHelper.GetChildrenCount(node); i < n; i++)
        {
            DependencyObject child = VisualTreeHelper.GetChild(node, i);
            if ((child as ScrollViewer ?? FindScroller(child)) is { } found) return found;
        }
        return null;
    }

    // ---------------------------------------------------------------- 筛选与排序

    private void OnSearchChanged(AutoSuggestBox sender, AutoSuggestBoxTextChangedEventArgs e)
    {
        _searchDelay.Stop();
        _searchDelay.Start();
    }

    private void OnRangeMenuOpening(object? sender, object e)
    {
        RangeMenu.Items.Clear();
        void Add(LearnedRange range, string text)
        {
            var item = new RadioMenuFlyoutItem { Text = text, GroupName = "LearnedRange", IsChecked = _vm.Filter.Range == range };
            item.Click += (_, _) => Load(_vm.Filter with { Range = range });
            RangeMenu.Items.Add(item);
        }
        foreach (LearnedRange r in new[] { LearnedRange.Any, new LearnedRange.Recent(7), new LearnedRange.Recent(30) })
            Add(r, r.Title(_vm.Now));
        if (_vm.Days.Count > 0) RangeMenu.Items.Add(new MenuFlyoutSeparator());
        foreach (LearnedDay d in _vm.Days)
            Add(new LearnedRange.OneDay(d.Day), $"{LearnedDate.Title(d.Day, _vm.Now)}（{d.Count} 条）");
    }

    private void OnClearRangeClick(object sender, RoutedEventArgs e) => Load(_vm.Filter with { Range = LearnedRange.Any });

    private void OnSortClick(object sender, RoutedEventArgs e) =>
        Load(_vm.Filter with { Sort = ReferenceEquals(sender, SortCount) ? LearnedSort.Count : LearnedSort.Recent });

    // ---------------------------------------------------------------- 多选

    private static bool IsDown(VirtualKey key) =>
        InputKeyboardSource.GetKeyStateForCurrentThread(key).HasFlag(CoreVirtualKeyStates.Down);

    private void OnSelectClick(object sender, RoutedEventArgs e) => _vm.SetMultiSelect(true);

    private void OnCancelSelectClick(object sender, RoutedEventArgs e) => _vm.SetMultiSelect(false);

    private void OnAllClick(object sender, RoutedEventArgs e) => _vm.SelectAll(!_vm.AllSelected);

    private void OnItemClick(object sender, ItemClickEventArgs e)
    {
        bool shift = IsDown(VirtualKey.Shift);
        if (e.ClickedItem is LearnedWordRow row && (_vm.IsMultiSelect || shift || IsDown(VirtualKey.Control)))
            _vm.Toggle(row, range: shift);
    }

    // ---------------------------------------------------------------- 单条

    private static LearnedWordRow? RowOf(object? source) => source switch
    {
        ListViewItem i => i.Content as LearnedWordRow,
        FrameworkElement f => f.DataContext as LearnedWordRow,
        _ => null,
    };

    private void OnRowEntered(object sender, PointerRoutedEventArgs e)
    {
        if (RowOf(sender) is { } row) row.IsHovered = true;
    }

    private void OnRowExited(object sender, PointerRoutedEventArgs e)
    {
        if (RowOf(sender) is { } row) row.IsHovered = false;
    }

    private async void OnRowDeleteClick(object sender, RoutedEventArgs e)
    {
        if ((sender as FrameworkElement)?.Tag is LearnedWordRow row) await _vm.RemoveAsync(row);
    }

    private void OnContextRequested(UIElement sender, ContextRequestedEventArgs e)
    {
        if (RowOf(e.OriginalSource) is not { } row) return;
        e.Handled = true;
        var copy = new MenuFlyoutItem { Text = "复制词汇", Icon = new FontIcon { Glyph = "\uE8C8" } };
        copy.Click += (_, _) =>
        {
            var data = new DataPackage();
            data.SetText(row.Text);
            Clipboard.SetContent(data);
        };
        var delete = new MenuFlyoutItem { Text = "删除", Icon = new FontIcon { Glyph = "\uE74D" }, IsEnabled = !_vm.IsBusy };
        delete.Click += async (_, _) => await _vm.RemoveAsync(row);
        var menu = new MenuFlyout();
        menu.Items.Add(copy);
        menu.Items.Add(new MenuFlyoutSeparator());
        menu.Items.Add(delete);
        if (e.TryGetPosition(List, out Windows.Foundation.Point p)) menu.ShowAt(List, p);
        else if (e.OriginalSource is FrameworkElement at) menu.ShowAt(at);
    }

    // ---------------------------------------------------------------- 批量删除。对话框里不能再开对话框，用弹出层确认

    private void OnDeleteSelectedClick(object sender, RoutedEventArgs e)
    {
        if (_vm.SelectedEverything) ConfirmClear(DeleteButton);
        else Confirm(DeleteButton, $"删除选中的 {_vm.SelectedCount} 条词汇？", "删除后不再出现，也不会再自动学习。", "删除", _vm.RemoveSelectedAsync);
    }

    private void OnClearClick(object sender, RoutedEventArgs e) => ConfirmClear(MoreButton);

    private void ConfirmClear(FrameworkElement at) =>
        Confirm(at, "清空全部已学习词汇？", "学习记录也会一并清空，无法恢复，之后会重新学习。候选映射不受影响。", "清空", _vm.ClearAsync);

    private static void Confirm(FrameworkElement at, string title, string message, string action, Func<Task> run)
    {
        var flyout = new Flyout { Placement = FlyoutPlacementMode.BottomEdgeAlignedRight };
        var ok = new Button { Content = action, Style = AppDialog.DangerButtonStyle(), MinWidth = 72 };
        var cancel = new Button { Content = "取消", MinWidth = 72 };
        ok.Click += async (_, _) =>
        {
            flyout.Hide();
            await run();
        };
        cancel.Click += (_, _) => flyout.Hide();
        var buttons = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, HorizontalAlignment = HorizontalAlignment.Right };
        buttons.Children.Add(cancel);
        buttons.Children.Add(ok);
        var body = new StackPanel { Spacing = 10, MaxWidth = 300 };
        body.Children.Add(new TextBlock { Text = title, FontWeight = Microsoft.UI.Text.FontWeights.SemiBold, TextWrapping = TextWrapping.Wrap });
        body.Children.Add(new TextBlock { Text = message, FontSize = 13, TextWrapping = TextWrapping.Wrap });
        body.Children.Add(buttons);
        flyout.Content = body;
        flyout.ShowAt(at);
    }
}
