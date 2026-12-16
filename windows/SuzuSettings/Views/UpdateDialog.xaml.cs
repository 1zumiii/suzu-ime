using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Views;

/// <summary>更新弹窗：见 <see cref="StatusViewModel"/> 的更新弹窗部分。</summary>
public sealed partial class UpdateDialog : ContentDialog
{
    public UpdateDialog(XamlRoot root, StatusViewModel viewModel)
    {
        ViewModel = viewModel;
        InitializeComponent();
        XamlRoot = root;
        // 弹出层不继承窗口内容的主题：跟随左下角切换的浅色/深色
        if (root.Content is FrameworkElement host) RequestedTheme = host.ActualTheme;
        // 窗口小时缩小弹窗，保证底部操作区始终可见
        Body.Width = Math.Clamp(root.Size.Width - 96, 360, 620);
        Body.Height = Math.Clamp(root.Size.Height - 96, 320, 540);
        string icon = Path.Combine(AppContext.BaseDirectory, "Assets", "suzu.png");
        if (File.Exists(icon)) AppIcon.Source = new BitmapImage(new Uri(icon));
        RenderNotes();
        UpdateStatusLook();
        ViewModel.PropertyChanged += OnViewModelChanged;
        Closed += (_, _) =>
        {
            ViewModel.PropertyChanged -= OnViewModelChanged;
            ViewModel.OnUpdateDialogClosed();
        };
    }

    public StatusViewModel ViewModel { get; }

    private void OnViewModelChanged(object? sender, PropertyChangedEventArgs e)
    {
        switch (e.PropertyName)
        {
            case nameof(StatusViewModel.DialogNotes):
                RenderNotes();
                break;
            case nameof(StatusViewModel.DialogStatusIsError):
            case nameof(StatusViewModel.LaunchedInstaller):
                UpdateStatusLook();
                break;
        }
    }

    private void RenderNotes() =>
        NotesHost.Content = ReleaseNotesView.Build(ReleaseNotes.Parse(ViewModel.DialogNotes));

    private void UpdateStatusLook()
    {
        StatusText.Foreground = SuzuSettings.Services.ThemeBrushes.Get(
            ViewModel.DialogStatusIsError ? "SystemFillColorCautionBrush" : "TextFillColorSecondaryBrush");
        bool launched = ViewModel.LaunchedInstaller != null;
        ReopenButton.Visibility = launched ? Visibility.Visible : Visibility.Collapsed;
    }

    private void OnLaterClick(object sender, RoutedEventArgs e) => Hide();

    private void OnSkipClick(object sender, RoutedEventArgs e)
    {
        // 先跳过再关：关弹窗会结束预览，顺序反了预览里的“跳过”会写到真实的更新状态
        ViewModel.SkipUpdateCommand.Execute(null);
        Hide();
    }
}
