using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Navigation;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Pages;

/// <summary>
/// 词库页。导入、校对、重命名、详情、删除都用 ContentDialog，打开时不把焦点给输入框
/// （Mac 定稿：打开窗口不自动聚焦“词库名称”）。
/// </summary>
public sealed partial class DictsPage : Page
{
    public DictsPage()
    {
        InitializeComponent();
    }

    public DictsViewModel? ViewModel { get; private set; }

    protected override void OnNavigatedTo(NavigationEventArgs e)
    {
        base.OnNavigatedTo(e);
        ViewModel = e.Parameter as DictsViewModel;
        if (ViewModel != null) ViewModel.PropertyChanged += OnViewModelPropertyChanged;
        Bindings.Update();
        UpdateBuildStyle();
    }

    protected override void OnNavigatedFrom(NavigationEventArgs e)
    {
        if (ViewModel != null) ViewModel.PropertyChanged -= OnViewModelPropertyChanged;
        Bindings.StopTracking();
        base.OnNavigatedFrom(e);
    }

    private void OnViewModelPropertyChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName == nameof(DictsViewModel.Build)) UpdateBuildStyle();
    }

    /// <summary>状态行：已生效是绿色对勾、次要文字色；等待和失败是橙色感叹号、正文色。</summary>
    private void UpdateBuildStyle()
    {
        if (ViewModel == null) return;
        bool ok = ViewModel.BuildIsOk;
        BuildIcon.Glyph = ok ? "" : "";
        BuildIcon.Foreground = Brush(ok ? "SystemFillColorSuccessBrush" : "SystemFillColorCautionBrush");
        BuildText.Foreground = Brush(ViewModel.BuildNeedsAttention || !ok ? "TextFillColorPrimaryBrush" : "TextFillColorSecondaryBrush");
    }

    private static Brush Brush(string key) => (Brush)Application.Current.Resources[key];

    // ---------------------------------------------------------------- 主词库更新

    private async void OnCheckPackClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel != null) await ViewModel.CheckPackUpdateAsync(quiet: false);
    }

    private async void OnUpdatePackClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel != null) await ViewModel.UpdatePackAsync();
    }

    // ---------------------------------------------------------------- 导入

    private async void OnImportClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel == null) return;
        if (!await ViewModel.PickAndPreviewAsync() || ViewModel.Preview is not { } preview) return;
        DictInfo? imported = await ShowImportDialogAsync(ViewModel, preview);
        if (imported != null && _reviewAfterImport && imported.PendingReview > 0)
        {
            await ShowReviewDialogAsync(ViewModel, imported);
        }
    }

    private bool _reviewAfterImport;

    private async Task<DictInfo?> ShowImportDialogAsync(DictsViewModel vm, DictPreview preview)
    {
        DictCounts counts = preview.Counts;
        string mode = "supplement";
        string pending = "skip";
        _reviewAfterImport = false;

        var root = new StackPanel { Spacing = 14, Width = 452 };
        root.Children.Add(Caption(MiddleEllipsis(vm.PreviewFileName, 56)));

        // 分组一：名称与排序策略
        var nameBox = new TextBox { Header = "词库名称", Text = preview.Name, IsTabStop = false };
        var modeChoice = new RadioButtons { Header = "排序策略", MaxColumns = 2, SelectedIndex = 0 };
        modeChoice.Items.Add("补充");
        modeChoice.Items.Add("常用");
        var modeNote = Caption("");
        void UpdateModeNote() => modeNote.Text = mode == "common"
            ? "按常用词排序，与内置词库重复的词也会靠前。"
            : "只加入新词，不改变内置词库已有词的顺序。";
        UpdateModeNote();
        var group1 = new StackPanel { Spacing = 8 };
        group1.Children.Add(nameBox);
        group1.Children.Add(modeChoice);
        group1.Children.Add(modeNote);
        root.Children.Add(group1);

        // 分组二：词条分析（只给数字，不逐条列词）
        var stats = new List<(string, int)> { ("词条总数", counts.Total), ("已确定读音", counts.Certain) };
        if (counts.LowConfidence > 0) stats.Add(("待读音确认", counts.LowConfidence));
        if (counts.NoReading > 0) stats.Add(("无法补全读音（不导入）", counts.NoReading));
        root.Children.Add(Group("词条分析", Rows(stats.Select(s => (s.Item1, DictsViewModel.Number(s.Item2))))));

        // 分组三：读音处理（有待确认词条时才出现）
        RadioButtons? pendingChoice = null;
        if (counts.LowConfidence > 0)
        {
            pendingChoice = new RadioButtons { SelectedIndex = 0 };
            pendingChoice.Items.Add(Option("跳过待确认词条", "仅导入读音已确定的词条。"));
            pendingChoice.Items.Add(Option("使用自动推断的读音", "导入全部词条，部分读音可能不准确。"));
            pendingChoice.Items.Add(Option("手动校对读音", "先导入读音已确定的词条，再逐条校对其余词条。"));
            root.Children.Add(Group("读音处理", pendingChoice));
        }

        var error = ErrorText();
        root.Children.Add(error);
        var willImport = Caption("");
        root.Children.Add(willImport);

        var dialog = NewDialog("导入词库", root);
        dialog.PrimaryButtonText = "导入";
        dialog.CloseButtonText = "取消";
        dialog.DefaultButton = ContentDialogButton.Primary;

        void UpdateWillImport()
        {
            int n = DictsViewModel.WillImport(counts, pending == "include" ? "include" : "skip");
            willImport.Text = $"将导入 {DictsViewModel.Number(n)} 条词条";
            dialog.IsPrimaryButtonEnabled = n > 0 && nameBox.Text.Trim().Length > 0;
        }
        modeChoice.SelectionChanged += (_, _) =>
        {
            mode = modeChoice.SelectedIndex == 1 ? "common" : "supplement";
            UpdateModeNote();
        };
        if (pendingChoice != null)
        {
            pendingChoice.SelectionChanged += (_, _) =>
            {
                pending = pendingChoice.SelectedIndex switch { 1 => "include", 2 => "review", _ => "skip" };
                UpdateWillImport();
            };
        }
        nameBox.TextChanged += (_, _) => UpdateWillImport();
        UpdateWillImport();
        // 打开时不聚焦输入框：先不让它接焦点，窗口出来后再恢复
        dialog.Opened += (_, _) => nameBox.IsTabStop = true;

        DictInfo? imported = null;
        dialog.PrimaryButtonClick += async (_, args) =>
        {
            ContentDialogButtonClickDeferral deferral = args.GetDeferral();
            try
            {
                imported = await vm.CommitPreviewAsync(nameBox.Text, mode, pending);
                if (imported == null && vm.PreviewError.Length > 0)
                {
                    ShowError(error, vm.PreviewError);
                    args.Cancel = true;
                }
            }
            finally
            {
                deferral.Complete();
            }
        };
        ContentDialogResult result = await dialog.ShowAsync();
        if (result != ContentDialogResult.Primary) vm.CancelPreview();
        _reviewAfterImport = pending == "review";
        return imported;
    }

    // ---------------------------------------------------------------- 读音校对

    private async void OnReviewClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel == null || (sender as FrameworkElement)?.Tag is not DictRowViewModel row) return;
        await ShowReviewDialogAsync(ViewModel, row.Dict);
    }

    private async Task ShowReviewDialogAsync(DictsViewModel vm, DictInfo dict)
    {
        await vm.StartReviewAsync(dict);

        var subtitle = Caption("");
        var search = new TextBox { PlaceholderText = "搜索词或拼音", Width = 180, IsTabStop = false };
        var header = new Grid { ColumnSpacing = 12 };
        header.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        header.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        header.Children.Add(subtitle);
        Grid.SetColumn(search, 1);
        header.Children.Add(search);

        var list = new StackPanel { Spacing = 6 };
        var scroller = new ScrollViewer { Content = list, Height = 300, Padding = new Thickness(0, 0, 12, 0) };
        var more = new HyperlinkButton { Content = "加载更多" };
        var error = ErrorText();

        var root = new StackPanel { Spacing = 10, Width = 520 };
        root.Children.Add(header);
        root.Children.Add(scroller);
        root.Children.Add(error);
        root.Children.Add(Caption("修改读音后按回车确认，音节之间用空格分隔。"));

        void Render()
        {
            subtitle.Text = $"{dict.Name} · 待读音确认 {DictsViewModel.Number(vm.ReviewMatched)} 条";
            list.Children.Clear();
            foreach (DictEntry entry in vm.ReviewEntries)
            {
                list.Children.Add(ReviewRow(vm, entry, error, Render));
            }
            if (vm.ReviewEntries.Count == 0)
            {
                list.Children.Add(Caption(string.IsNullOrWhiteSpace(search.Text) ? "没有待确认的读音。" : "没有找到匹配的词条。"));
            }
            if (vm.HasMoreReview) list.Children.Add(more);
            if (vm.ReviewError.Length > 0) ShowError(error, vm.ReviewError);
        }

        more.Click += async (_, _) =>
        {
            await vm.LoadReviewAsync(search.Text, append: true);
            Render();
        };
        search.KeyDown += async (_, args) =>
        {
            if (args.Key != Windows.System.VirtualKey.Enter) return;
            args.Handled = true;
            await vm.LoadReviewAsync(search.Text, append: false);
            Render();
        };
        search.TextChanged += async (_, _) =>
        {
            if (search.Text.Length > 0) return;
            await vm.LoadReviewAsync("", append: false);
            Render();
        };
        Render();

        var dialog = NewDialog("校对读音", root);
        dialog.Resources["ContentDialogMaxWidth"] = 640.0;
        dialog.PrimaryButtonText = "完成";
        dialog.SecondaryButtonText = "全部使用推断读音";
        dialog.DefaultButton = ContentDialogButton.Primary;
        dialog.IsSecondaryButtonEnabled = vm.ReviewMatched > 0;
        dialog.Opened += (_, _) => search.IsTabStop = true;
        ContentDialogResult result = await dialog.ShowAsync();
        if (result == ContentDialogResult.Secondary)
        {
            await vm.AcceptAllPendingAsync();
        }
        else
        {
            await vm.FinishReviewAsync();
        }
    }

    private static UIElement ReviewRow(DictsViewModel vm, DictEntry entry, TextBlock error, Action rerender)
    {
        var grid = new Grid { ColumnSpacing = 12 };
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(160) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(64) });
        var word = new TextBlock { Text = entry.Word, VerticalAlignment = VerticalAlignment.Center, TextTrimming = TextTrimming.CharacterEllipsis };
        var reading = new TextBox { Text = entry.Reading, IsTabStop = true };
        AutomationPropertiesHelper.SetName(reading, entry.Word + " 的读音");
        var source = Caption(DictsViewModel.SourceLabel(entry.Source));
        source.HorizontalAlignment = HorizontalAlignment.Right;
        source.VerticalAlignment = VerticalAlignment.Center;
        Grid.SetColumn(reading, 1);
        Grid.SetColumn(source, 2);
        grid.Children.Add(word);
        grid.Children.Add(reading);
        grid.Children.Add(source);
        // 回车确认：原样回车也算确认推断的读音；失败时恢复原读音并显示原因
        reading.KeyDown += async (_, args) =>
        {
            if (args.Key != Windows.System.VirtualKey.Enter) return;
            args.Handled = true;
            string next = reading.Text.Trim();
            if (next.Length == 0)
            {
                reading.Text = entry.Reading;
                return;
            }
            if (await vm.SetReadingAsync(entry, next))
            {
                error.Visibility = Visibility.Collapsed;
                rerender();
            }
            else
            {
                reading.Text = entry.Reading;
                ShowError(error, vm.ReviewError);
            }
        };
        return grid;
    }

    // ---------------------------------------------------------------- 重命名、详情、删除

    // ---------------------------------------------------------------- 已删除的词（ime-199）

    private async void OnOpenDeletedWordsClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel == null) return;
        await ShowDeletedWordsDialogAsync(ViewModel);
    }

    private async Task ShowDeletedWordsDialogAsync(DictsViewModel vm)
    {
        var search = new TextBox
        {
            PlaceholderText = "搜索词条或拼音",
            Width = 240,
            IsTabStop = false,
        };
        AutomationPropertiesHelper.SetName(search, "搜索已删除的词条");

        var refreshBtn = new Button { Content = "刷新" };
        var subtitle = Caption("");
        subtitle.VerticalAlignment = VerticalAlignment.Center;

        var topBar = new Grid { ColumnSpacing = 8 };
        topBar.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        topBar.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        topBar.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        topBar.Children.Add(subtitle);
        Grid.SetColumn(search, 1);
        topBar.Children.Add(search);
        Grid.SetColumn(refreshBtn, 2);
        topBar.Children.Add(refreshBtn);

        var readonlyBar = new InfoBar
        {
            Severity = InfoBarSeverity.Warning,
            IsClosable = false,
            IsOpen = false,
            Message = "当前用户词库为只读，仅可查看，无法恢复词条。",
        };

        var list = new StackPanel { Spacing = 6 };
        var scroller = new ScrollViewer { Content = list, Height = 320, Padding = new Thickness(0, 0, 12, 0) };
        var more = new HyperlinkButton { Content = "加载更多" };
        var status = new TextBlock
        {
            FontSize = 12,
            Foreground = Brush("SystemFillColorSuccessBrush"),
            Visibility = Visibility.Collapsed,
            TextWrapping = TextWrapping.Wrap,
        };
        var error = ErrorText();

        var root = new StackPanel { Spacing = 10, Width = 560 };
        root.Children.Add(topBar);
        root.Children.Add(readonlyBar);
        root.Children.Add(scroller);
        root.Children.Add(status);
        root.Children.Add(error);
        root.Children.Add(Caption("恢复后词条会重新参与候选与学习，顺序按后续使用自然调整。"));

        bool busy = false;
        bool pendingSearch = false;

        void FinishRequest()
        {
            busy = false;
            if (pendingSearch)
            {
                pendingSearch = false;
                _ = ReloadAsync(append: false);
            }
        }
        CancellationTokenSource? searchCts = null;

        void Render()
        {
            if (vm.DeletedAllTotal == 0)
            {
                subtitle.Text = "共 0 条";
            }
            else if (string.IsNullOrWhiteSpace(search.Text))
            {
                subtitle.Text = $"共 {DictsViewModel.Number(vm.DeletedAllTotal)} 条";
            }
            else
            {
                subtitle.Text = $"匹配 {DictsViewModel.Number(vm.DeletedTotal)} / {DictsViewModel.Number(vm.DeletedAllTotal)} 条";
            }

            readonlyBar.IsOpen = vm.DeletedReadonly || vm.DeletedAnyReadonly;
            readonlyBar.Message = vm.DeletedReadonly
                ? "当前用户词库或会话为只读，无法恢复词条。"
                : "部分用户词库为只读，对应词条暂不可恢复。";

            list.Children.Clear();
            foreach (DeletedWordEntry entry in vm.DeletedWords)
            {
                list.Children.Add(DeletedWordRow(vm, entry, () => busy, v => { if (v) busy = true; else FinishRequest(); }, Render));
            }
            if (vm.DeletedWords.Count == 0 && vm.DeletedError.Length == 0)
            {
                string emptyMsg = vm.DeletedAllTotal == 0
                    ? "没有可恢复的已删除词条。"
                    : "没有找到匹配的词条。";
                list.Children.Add(Caption(emptyMsg));
            }
            if (vm.HasMoreDeleted) list.Children.Add(more);

            if (vm.DeletedStatus.Length > 0)
            {
                status.Text = vm.DeletedStatus;
                status.Visibility = Visibility.Visible;
            }
            else
            {
                status.Visibility = Visibility.Collapsed;
            }

            if (vm.DeletedError.Length > 0)
            {
                ShowError(error, vm.DeletedError);
            }
            else
            {
                error.Visibility = Visibility.Collapsed;
            }
        }

        async Task ReloadAsync(bool append)
        {
            if (busy)
            {
                if (!append) pendingSearch = true;
                return;
            }
            busy = true;
            try
            {
                await vm.LoadDeletedWordsAsync(search.Text, append && search.Text == vm.DeletedQuery);
            }
            finally
            {
                FinishRequest();
            }
            Render();
        }

        refreshBtn.Click += async (_, _) => await ReloadAsync(append: false);
        more.Click += async (_, _) => await ReloadAsync(append: true);
        search.KeyDown += async (_, args) =>
        {
            if (args.Key != Windows.System.VirtualKey.Enter) return;
            args.Handled = true;
            searchCts?.Cancel();
            await ReloadAsync(append: false);
        };
        search.TextChanged += async (_, _) =>
        {
            searchCts?.Cancel();
            var cts = new CancellationTokenSource();
            searchCts = cts;
            try
            {
                await Task.Delay(180, cts.Token);
                if (!cts.IsCancellationRequested)
                {
                    await ReloadAsync(append: false);
                }
            }
            catch (TaskCanceledException)
            {
            }
        };

        await vm.LoadDeletedWordsAsync("", append: false);
        Render();

        var dialog = NewDialog("已删除的词", root);
        dialog.Resources["ContentDialogMaxWidth"] = 660.0;
        dialog.CloseButtonText = "关闭";
        dialog.Opened += (_, _) => search.IsTabStop = true;
        await dialog.ShowAsync();
        searchCts?.Cancel();
    }

    private static UIElement DeletedWordRow(
        DictsViewModel vm,
        DeletedWordEntry entry,
        Func<bool> getBusy,
        Action<bool> setBusy,
        Action rerender)
    {
        var grid = new Grid { ColumnSpacing = 12, Padding = new Thickness(8, 6, 8, 6) };
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(160) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(96) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        var word = new TextBlock
        {
            Text = entry.Text,
            VerticalAlignment = VerticalAlignment.Center,
            TextTrimming = TextTrimming.CharacterEllipsis,
        };
        var code = new TextBlock
        {
            Text = entry.Code,
            Foreground = Brush("TextFillColorSecondaryBrush"),
            VerticalAlignment = VerticalAlignment.Center,
            TextTrimming = TextTrimming.CharacterEllipsis,
        };
        var dict = Caption(entry.Dict);
        dict.VerticalAlignment = VerticalAlignment.Center;
        dict.HorizontalAlignment = HorizontalAlignment.Right;

        bool canRestore = !vm.DeletedReadonly && !entry.Readonly;
        var btn = new Button
        {
            Content = "恢复",
            IsEnabled = canRestore,
            VerticalAlignment = VerticalAlignment.Center,
        };
        if (!canRestore)
        {
            ToolTipService.SetToolTip(btn, "词库为只读，无法恢复");
        }
        AutomationPropertiesHelper.SetName(btn, $"恢复 {entry.Text}（{entry.Code}）");

        btn.Click += async (_, _) =>
        {
            if (getBusy()) return;
            setBusy(true);
            btn.IsEnabled = false;
            try
            {
                await vm.RestoreDeletedWordAsync(entry);
            }
            finally
            {
                setBusy(false);
            }
            rerender();
        };

        Grid.SetColumn(code, 1);
        Grid.SetColumn(dict, 2);
        Grid.SetColumn(btn, 3);
        grid.Children.Add(word);
        grid.Children.Add(code);
        grid.Children.Add(dict);
        grid.Children.Add(btn);
        return grid;
    }

    private async void OnRenameClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel == null || (sender as FrameworkElement)?.Tag is not DictRowViewModel row) return;
        DictInfo dict = row.Dict;
        var box = new TextBox { Text = dict.Name, IsTabStop = false, Width = 300 };
        AutomationPropertiesHelper.SetName(box, "词库名称");
        var dialog = NewDialog("重命名词库", box);
        dialog.PrimaryButtonText = "重命名";
        dialog.CloseButtonText = "取消";
        dialog.DefaultButton = ContentDialogButton.Primary;
        box.TextChanged += (_, _) => dialog.IsPrimaryButtonEnabled = box.Text.Trim().Length > 0;
        dialog.Opened += (_, _) => box.IsTabStop = true;
        if (await dialog.ShowAsync() == ContentDialogResult.Primary)
        {
            string name = box.Text.Trim();
            if (name.Length > 0 && name != dict.Name) await ViewModel.RenameAsync(dict, name);
        }
    }

    private async void OnDetailsClick(object sender, RoutedEventArgs e)
    {
        if ((sender as FrameworkElement)?.Tag is not DictRowViewModel row) return;
        DictInfo d = row.Dict;
        var info = new List<(string, string)>
        {
            ("格式", DictsViewModel.FormatLabel(d.Format)),
            ("来源文件", d.Source),
        };
        if (d.ImportedAt > 0)
        {
            info.Add(("导入时间", DateTimeOffset.FromUnixTimeSeconds(d.ImportedAt).ToLocalTime().ToString("yyyy年M月d日 HH:mm")));
        }
        info.Add(("排序策略", d.Mode == "common" ? "常用" : "补充"));
        var stats = new List<(string, string)>
        {
            ("词条总数", DictsViewModel.Number(d.Counts.Total)),
            ("已确定读音", DictsViewModel.Number(d.Counts.Certain)),
        };
        if (d.Counts.LowConfidence > 0)
        {
            stats.Add((d.Pending == "skip" ? "待读音确认（未导入）" : "待读音确认（按推断读音导入）", DictsViewModel.Number(d.Counts.LowConfidence)));
        }
        if (d.Counts.NoReading > 0) stats.Add(("无法补全读音（不导入）", DictsViewModel.Number(d.Counts.NoReading)));

        var root = new StackPanel { Spacing = 14, Width = 392 };
        root.Children.Add(Rows(info));
        root.Children.Add(Group("词条分析", Rows(stats)));
        var dialog = NewDialog(d.Name, root);
        dialog.CloseButtonText = "完成";
        dialog.DefaultButton = ContentDialogButton.Close;
        await dialog.ShowAsync();
    }

    private async void OnDeleteClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel == null || (sender as FrameworkElement)?.Tag is not DictRowViewModel row) return;
        var text = new TextBlock { Text = "只想暂时不用时，关闭开关即可。删除后要用需重新导入原文件。", TextWrapping = TextWrapping.Wrap };
        var dialog = NewDialog($"删除词库“{row.Name}”？", text);
        dialog.PrimaryButtonText = "删除";
        dialog.CloseButtonText = "取消";
        dialog.DefaultButton = ContentDialogButton.Close;
        dialog.PrimaryButtonStyle = DangerButtonStyle();
        if (await dialog.ShowAsync() == ContentDialogResult.Primary) await ViewModel.DeleteAsync(row.Dict);
    }

    // ---------------------------------------------------------------- 小部件

    private ContentDialog NewDialog(string title, UIElement content) => new()
    {
        XamlRoot = XamlRoot,
        Title = title,
        Content = content,
        RequestedTheme = ActualTheme,
        Language = "zh-CN",
    };

    private static TextBlock Caption(string text) => new()
    {
        Text = text,
        FontSize = 12,
        TextWrapping = TextWrapping.Wrap,
        Foreground = Brush("TextFillColorSecondaryBrush"),
    };

    private static TextBlock ErrorText() => new()
    {
        FontSize = 12,
        TextWrapping = TextWrapping.Wrap,
        Foreground = Brush("SystemFillColorCriticalBrush"),
        Visibility = Visibility.Collapsed,
    };

    private static void ShowError(TextBlock error, string text)
    {
        error.Text = text;
        error.Visibility = text.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
    }

    private static UIElement Group(string title, UIElement body)
    {
        var panel = new StackPanel { Spacing = 6 };
        panel.Children.Add(new TextBlock { Text = title, FontWeight = Microsoft.UI.Text.FontWeights.SemiBold });
        panel.Children.Add(body);
        return panel;
    }

    private static UIElement Rows(IEnumerable<(string Label, string Value)> rows)
    {
        var grid = new Grid { ColumnSpacing = 12, RowSpacing = 4 };
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        int r = 0;
        foreach (var (label, value) in rows)
        {
            grid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
            var l = new TextBlock { Text = label, TextWrapping = TextWrapping.Wrap };
            var v = new TextBlock
            {
                Text = value,
                Foreground = Brush("TextFillColorSecondaryBrush"),
                TextAlignment = TextAlignment.Right,
                TextWrapping = TextWrapping.Wrap,
                MaxWidth = 260,
            };
            Grid.SetRow(l, r);
            Grid.SetRow(v, r);
            Grid.SetColumn(v, 1);
            grid.Children.Add(l);
            grid.Children.Add(v);
            r++;
        }
        return grid;
    }

    private static UIElement Option(string title, string detail)
    {
        var panel = new StackPanel { Spacing = 2 };
        panel.Children.Add(new TextBlock { Text = title });
        panel.Children.Add(Caption(detail));
        return panel;
    }

    private static Style DangerButtonStyle()
    {
        var style = new Style(typeof(Button)) { BasedOn = (Style)Application.Current.Resources["DefaultButtonStyle"] };
        style.Setters.Add(new Setter(Control.BackgroundProperty, Brush("SystemFillColorCriticalBrush")));
        style.Setters.Add(new Setter(Control.ForegroundProperty, new SolidColorBrush(Microsoft.UI.Colors.White)));
        return style;
    }

    /// <summary>文件名过长时中间省略。</summary>
    public static string MiddleEllipsis(string text, int max)
    {
        if (text.Length <= max || max < 5) return text;
        int head = (max - 1) / 2;
        int tail = max - 1 - head;
        return text[..head] + "…" + text[^tail..];
    }
}

internal static class AutomationPropertiesHelper
{
    public static void SetName(DependencyObject element, string name) =>
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(element, name);
}
