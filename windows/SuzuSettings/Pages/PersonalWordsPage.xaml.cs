using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Navigation;
using SuzuSettings.Models;
using SuzuSettings.ViewModels;
using SuzuSettings.Views;

namespace SuzuSettings.Pages;

/// <summary>个人词汇系统页。业务逻辑都在 <see cref="PersonalWordsViewModel"/>。</summary>
public sealed partial class PersonalWordsPage : Page
{
    public PersonalWordsPage()
    {
        InitializeComponent();
    }

    public PersonalWordsViewModel? ViewModel { get; private set; }

    protected override void OnNavigatedTo(NavigationEventArgs e)
    {
        base.OnNavigatedTo(e);
        ViewModel = e.Parameter as PersonalWordsViewModel;
        if (ViewModel == null) return;
        ViewModel.Learned.Updated += Render;
        MappingPanel.Attach(ViewModel.Mapping);
        Bindings.Update();
        Render();
    }

    protected override void OnNavigatedFrom(NavigationEventArgs e)
    {
        if (ViewModel != null)
        {
            ViewModel.Learned.Updated -= Render;
            MappingPanel.Detach();
        }
        Bindings.StopTracking();
        base.OnNavigatedFrom(e);
    }

    private void OnTabChecked(object sender, RoutedEventArgs e)
    {
        if (MappingPanel == null) return;   // 还在加载 XAML
        bool mapping = MappingTab.IsChecked == true;
        LearnedPanel.Visibility = UiConverters.ToVisibility(!mapping);
        MappingPanel.Visibility = UiConverters.ToVisibility(mapping);
        if (!mapping) _ = ViewModel?.Mapping.CommitOrCancelAsync();
    }

    private void Render()
    {
        if (ViewModel?.Learned is not { } vm) return;
        const string none = "暂无学习记录";
        TotalText.Text = vm.AllTotal.ToString("N0");
        TodayText.Text = vm.LearnedIn(1).ToString("N0");
        WeekText.Text = vm.LearnedIn(7).ToString("N0");
        Chart.Show(vm.Activity, vm.CanOpen, vm.Now);

        int active = vm.ActiveDayCount, average = vm.AveragePerActiveDay, streak = vm.StreakDays;
        StreakText.Text = streak > 0 ? $"{streak} 天" : "—";
        StreakDetail.Text = active > 0 ? $"累计活跃 {active} 天" : none;
        AverageText.Text = average > 0 ? $"{average:N0} 次" : "—";
        AverageDetail.Text = active > 0 ? $"累计学习 {vm.TotalEvents:N0} 次" : none;

        LearnedDay? peak = vm.PeakDay;
        bool open = peak != null && vm.CanOpen(peak.Day);
        PeakText.Text = peak != null ? $"{peak.Count:N0} 次" : "—";
        PeakDetail.Text = peak != null ? LearnedDate.Title(peak.Day, vm.Now) : none;
        PeakArrow.Visibility = UiConverters.ToVisibility(open);
        PeakCard.IsHitTestVisible = PeakCard.IsTabStop = open;   // 不用 IsEnabled，免得整张卡变灰
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(PeakCard, $"单日峰值，{PeakText.Text}，{PeakDetail.Text}");

        ErrorLabel.Text = vm.Error;
        ErrorLabel.Visibility = UiConverters.ToVisibility(vm.HasError);
    }

    /// <summary>窄窗口时按钮换到数字下面，免得数字的说明被截断。</summary>
    private void OnFiguresSizeChanged(object sender, SizeChangedEventArgs e)
    {
        bool narrow = e.NewSize.Width < 540;
        Grid.SetRow(ManageButton, narrow ? 1 : 0);
        Grid.SetColumn(ManageButton, narrow ? 0 : 1);
        Grid.SetColumnSpan(Figures, narrow ? 2 : 1);
    }

    private async void OnManageClick(object sender, RoutedEventArgs e) => await OpenAsync(LearnedRange.Any);

    private async void OnDayClick(object? sender, int day) => await OpenAsync(new LearnedRange.OneDay(day));

    private async void OnPeakClick(object sender, RoutedEventArgs e)
    {
        if (ViewModel?.Learned.PeakDay is { } peak) await OpenAsync(new LearnedRange.OneDay(peak.Day));
    }

    private async Task OpenAsync(LearnedRange range)
    {
        if (ViewModel?.Learned is not { } vm || AppDialog.Current != null) return;
        await AppDialog.ShowAsync(new LearnedWordsDialog(XamlRoot, vm, range));
        await vm.LoadAsync(LearnedFilter.Default);
    }
}
