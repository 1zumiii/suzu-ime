using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using SuzuSettings.Models;
using SuzuSettings.ViewModels;
using SuzuSettings.Views;

namespace SuzuSettings.Pages;

/// <summary>属性栏里的边缘装饰。九宫格的八个按钮在 <see cref="RebuildPieces"/> 里按 PieceCells 重建。</summary>
public sealed partial class AppearanceFrameCard : UserControl
{
    // PieceCells 的顺序：左上、上、右上、左、右、左下、下、右下；对应九宫格的 (行, 列)。
    private static readonly (int Row, int Column)[] Cells =
        { (0, 0), (0, 1), (0, 2), (1, 0), (1, 2), (2, 0), (2, 1), (2, 2) };

    private readonly List<Button> _pieceButtons = new();
    private bool _syncingSlice;

    private static readonly SideSelectorBar.Item[] SliceItems =
    {
        new(0, "距顶部"), new(1, "距右侧"), new(2, "距底部"), new(3, "距左侧"),
    };

    public AppearanceFrameCard()
    {
        InitializeComponent();
        SliceBar.SetItems(SliceItems);
        SliceBar.SelectedChanged += (_, _) => SyncSlice();
        SliceSlider.RegisterPropertyChangedCallback(SliderRow.ValueProperty, (_, _) =>
        {
            if (_syncingSlice || ViewModel is not { } vm) return;
            switch (SliceBar.SelectedIndex)
            {
                case 0: vm.FrameSliceTop = SliceSlider.Value; break;
                case 1: vm.FrameSliceRight = SliceSlider.Value; break;
                case 2: vm.FrameSliceBottom = SliceSlider.Value; break;
                default: vm.FrameSliceLeft = SliceSlider.Value; break;
            }
        });
    }

    public AppearanceViewModel? ViewModel { get; private set; }

    public void Attach(AppearanceViewModel? viewModel)
    {
        if (ViewModel != null) ViewModel.PropertyChanged -= OnViewModelChanged;
        ViewModel = viewModel;
        if (ViewModel != null) ViewModel.PropertyChanged += OnViewModelChanged;
        Bindings.Update();
        RebuildPieces();
        SyncSlice();
    }

    public void Detach()
    {
        if (ViewModel != null) ViewModel.PropertyChanged -= OnViewModelChanged;
        Bindings.StopTracking();
    }

    private void OnViewModelChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName is nameof(AppearanceViewModel.PieceCells) or null or "")
            RebuildPieces();
        if (e.PropertyName is nameof(AppearanceViewModel.FrameSliceTop) or nameof(AppearanceViewModel.FrameSliceRight)
            or nameof(AppearanceViewModel.FrameSliceBottom) or nameof(AppearanceViewModel.FrameSliceLeft) or null or "")
            SyncSlice();
    }

    private void SyncSlice()
    {
        if (ViewModel is not { } vm) return;
        double[] values = { vm.FrameSliceTop, vm.FrameSliceRight, vm.FrameSliceBottom, vm.FrameSliceLeft };
        _syncingSlice = true;
        int idx = SliceBar.SelectedIndex;
        SliceSlider.Title = SliceItems[idx].Name;
        SliceSlider.Value = values[idx];
        SliceBar.SyncStates(
            i => values[i] > 0,
            i => SliderValueFormat.Format(values[i], 1, "px", false));
        _syncingSlice = false;
    }

    public string PieceStatus(bool selected, bool exists) => !selected ? "" : exists ? "已设置" : "未设置";

    private void RebuildPieces()
    {
        foreach (Button old in _pieceButtons) PieceGrid.Children.Remove(old);
        _pieceButtons.Clear();
        if (ViewModel is not { } vm) return;
        IReadOnlyList<FramePieceCell> cells = vm.PieceCells;
        for (int i = 0; i < cells.Count && i < Cells.Length; i++)
        {
            FramePieceCell cell = cells[i];
            var button = new Button
            {
                HorizontalAlignment = HorizontalAlignment.Stretch,
                VerticalAlignment = VerticalAlignment.Stretch,
                Padding = new Thickness(4),
                CornerRadius = new CornerRadius(7),
                Tag = cell.Key,
                Content = PieceContent(cell),
            };
            if (cell.IsSelected)
            {
                button.BorderThickness = new Thickness(2);
                button.BorderBrush = (Brush)Application.Current.Resources["AccentFillColorDefaultBrush"];
            }
            AutomationProperties.SetName(button, cell.HasImage ? cell.Title + "，已设置" : cell.Title + "，未设置");
            ToolTipService.SetToolTip(button, cell.Title);
            button.Click += (_, _) =>
            {
                if (ViewModel != null) ViewModel.SelectedPiece = cell.Key;
            };
            Grid.SetRow(button, Cells[i].Row);
            Grid.SetColumn(button, Cells[i].Column);
            PieceGrid.Children.Add(button);
            _pieceButtons.Add(button);
        }
    }

    /// <summary>有图时显示缩略图，没图时显示位置名称。</summary>
    private static UIElement PieceContent(FramePieceCell cell)
    {
        // TODO(windows): 像素画缩略图在 Image 里会被平滑缩放。
        if (cell.HasImage && File.Exists(cell.ImagePath))
        {
            return new Image
            {
                Source = new BitmapImage(new Uri(cell.ImagePath)),
                Stretch = Stretch.Uniform,
            };
        }
        return new TextBlock
        {
            Text = cell.Title,
            FontSize = 12,
            TextWrapping = TextWrapping.Wrap,
            TextAlignment = TextAlignment.Center,
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
        };
    }

    private async void PickFrame_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is not { } vm || await AppearanceDecorForm.PickImageAsync() is not string path) return;
        await vm.ImportFrameAsync(path);
    }

    private async void ClearFrame_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is { } vm) await vm.ClearFrameAsync();
    }

    private async void AutoSlices_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is { } vm) await vm.AutoFrameSlicesAsync();
    }

    private async void PickPiece_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is not { } vm || await AppearanceDecorForm.PickImageAsync() is not string path) return;
        await vm.ImportPieceAsync(path);
    }

    private async void ClearPiece_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is { } vm) await vm.ClearPieceAsync();
    }

    private async void ResetPiece_Click(object sender, RoutedEventArgs e)
    {
        if (ViewModel is { } vm) await vm.ResetPieceAsync();
    }
}
