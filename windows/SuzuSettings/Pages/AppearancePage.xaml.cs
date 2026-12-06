using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Navigation;
using SuzuSettings.Services;

namespace SuzuSettings.Pages;

public sealed partial class AppearancePage : Page
{
    private IPageHost? _host;
    private bool _suppressEvents;

    public AppearancePage()
    {
        InitializeComponent();
        UpdatePreview();
    }

    protected override async void OnNavigatedTo(NavigationEventArgs e)
    {
        base.OnNavigatedTo(e);
        _host = e.Parameter as IPageHost;
        await LoadAsync();
    }

    public async Task LoadAsync()
    {
        if (_host == null) return;
        AppearanceSettings? s = await _host.Service.ReadAppearanceAsync();
        if (s == null) return;

        _suppressEvents = true;
        LayoutBox.SelectedIndex = s.Layout == "vertical" ? 1 : 0;
        FontSlider.Value = s.FontSize;
        FontValueText.Text = $"{s.FontSize} pt";
        PageSizeBox.Value = s.PageSize;
        CommentToggle.IsOn = s.ShowComment;
        ThemeBox.SelectedIndex = s.Theme switch { "light" => 1, "dark" => 2, _ => 0 };
        _suppressEvents = false;
        UpdatePreview();
    }

    private void OnControlChanged(object sender, SelectionChangedEventArgs e)
    {
        if (!_suppressEvents) UpdatePreview();
    }

    private void OnSliderChanged(object sender, RangeBaseValueChangedEventArgs e)
    {
        if (FontValueText != null) FontValueText.Text = $"{(int)e.NewValue} pt";
        if (!_suppressEvents) UpdatePreview();
    }

    private void OnNumberChanged(NumberBox sender, NumberBoxValueChangedEventArgs args)
    {
        if (!_suppressEvents) UpdatePreview();
    }

    private void OnToggled(object sender, RoutedEventArgs e)
    {
        if (!_suppressEvents) UpdatePreview();
    }

    private void UpdatePreview()
    {
        if (PreviewCandidatesPanel == null) return;

        bool vertical = LayoutBox.SelectedIndex == 1;
        double fontSize = FontSlider.Value;
        int count = (int)Math.Clamp(double.IsNaN(PageSizeBox.Value) ? 5 : PageSizeBox.Value, 3, 9);
        bool showComment = CommentToggle.IsOn;

        PreviewCandidatesPanel.Orientation = vertical ? Orientation.Vertical : Orientation.Horizontal;
        PreviewCandidatesPanel.Spacing = vertical ? 6 : 14;
        PreviewCandidatesPanel.Children.Clear();

        string[] words = { "你好世界", "你好", "拟好", "泥嚎", "你豪", "妮好", "霓虹", "逆行", "泥河" };
        string[] comments = { "AI 首选", "常用", "", "", "", "", "", "", "" };

        for (int i = 0; i < count && i < words.Length; i++)
        {
            var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 4 };
            row.Children.Add(new TextBlock
            {
                Text = $"{i + 1}.",
                FontSize = Math.Max(11, fontSize - 2),
                VerticalAlignment = VerticalAlignment.Center,
                Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
            });
            row.Children.Add(new TextBlock
            {
                Text = words[i],
                FontSize = fontSize,
                FontWeight = i == 0 ? Microsoft.UI.Text.FontWeights.SemiBold : Microsoft.UI.Text.FontWeights.Normal,
                VerticalAlignment = VerticalAlignment.Center,
                Foreground = i == 0
                    ? (Brush)Application.Current.Resources["AccentTextFillColorPrimaryBrush"]
                    : (Brush)Application.Current.Resources["TextFillColorPrimaryBrush"],
            });
            if (showComment && !string.IsNullOrEmpty(comments[i]))
            {
                row.Children.Add(new TextBlock
                {
                    Text = comments[i],
                    FontSize = Math.Max(10, fontSize - 4),
                    VerticalAlignment = VerticalAlignment.Center,
                    Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
                });
            }
            PreviewCandidatesPanel.Children.Add(row);
        }
    }

    private async void OnSaveClicked(object sender, RoutedEventArgs e)
    {
        if (_host == null) return;
        _host.SetBusy(true);
        try
        {
            var s = new AppearanceSettings(
                Layout: LayoutBox.SelectedIndex == 1 ? "vertical" : "horizontal",
                FontSize: (int)FontSlider.Value,
                PageSize: (int)Math.Clamp(double.IsNaN(PageSizeBox.Value) ? 5 : PageSizeBox.Value, 3, 9),
                ShowComment: CommentToggle.IsOn,
                Theme: ThemeBox.SelectedIndex switch { 1 => "light", 2 => "dark", _ => "system" });

            var (ok, error) = await _host.Service.SaveAppearanceAsync(s);
            if (ok)
            {
                _host.ShowFeedback(InfoBarSeverity.Success, "外观设置已保存", "候选栏外观参数已由服务端安全校验并落盘。");
            }
            else
            {
                _host.ShowFeedback(InfoBarSeverity.Error, "保存外观失败", error ?? "未知错误");
            }
        }
        finally
        {
            _host.SetBusy(false);
        }
    }
}
