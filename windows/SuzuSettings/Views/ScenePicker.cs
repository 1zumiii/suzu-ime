using System.ComponentModel;
using System.Runtime.InteropServices.WindowsRuntime;
using System.Text.Json;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using SuzuSettings.Services;
using SuzuSettings.ViewModels;

namespace SuzuSettings.Views;

/// <summary>
/// 资源库里的场景主题：每个一张缩略图，由引擎用当前外观配上该场景画出，点一下就换上。
/// 缩略图在打开资源库时逐张画，不占用切页的时间。
/// </summary>
public sealed class ScenePicker : UserControl
{
    private const int Candidates = 2;

    private readonly GridView _list = new() { SelectionMode = ListViewSelectionMode.Single };
    private readonly List<Image> _images = new();
    private AppearanceViewModel? _vm;
    private bool _open;
    private bool _syncing;
    private int _generation;

    public ScenePicker()
    {
        AutomationProperties.SetName(_list, "场景主题");
        _list.SelectionChanged += (_, _) =>
        {
            if (!_syncing && _vm != null && _list.SelectedIndex >= 0) _vm.SceneIndex = _list.SelectedIndex;
        };
        Content = _list;
    }

    public bool IsOpen
    {
        get => _open;
        set
        {
            if (_open == value) return;
            _open = value;
            if (value) Rebuild();
            else _generation++;
        }
    }

    public void Attach(AppearanceViewModel? viewModel)
    {
        _vm = viewModel;
        if (viewModel == null) return;
        viewModel.PropertyChanged += OnViewModelChanged;
        viewModel.SceneWritten += OnSceneWritten;
    }

    public void Detach()
    {
        _generation++;
        if (_vm != null)
        {
            _vm.PropertyChanged -= OnViewModelChanged;
            _vm.SceneWritten -= OnSceneWritten;
        }
        _vm = null;
    }

    private void OnViewModelChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (!_open) return;
        if (e.PropertyName is null or "" or nameof(AppearanceViewModel.SceneChoices)) Rebuild();
        else if (e.PropertyName == nameof(AppearanceViewModel.SceneIndex)) SyncSelection();
    }

    /// <summary>场景改过并写进文件了，重画它的缩略图。</summary>
    private void OnSceneWritten(string id)
    {
        if (!_open) return;
        for (int i = 0; i < _images.Count; i++)
        {
            if (_vm?.SceneAt(i)?.Target == id) RenderNext(_generation, i, only: true);
        }
    }

    private void SyncSelection()
    {
        _syncing = true;
        if (_vm != null && _vm.SceneIndex < _list.Items.Count) _list.SelectedIndex = _vm.SceneIndex;
        _syncing = false;
    }

    private void Rebuild()
    {
        if (_vm is not { } vm) return;
        int generation = ++_generation;
        if (_list.Items.Count != vm.SceneChoices.Count || !_list.Items.OfType<FrameworkElement>().Select(i => (string)i.Tag).SequenceEqual(vm.SceneChoices))
        {
            ElementTheme theme = ThemeBrushes.ThemeOf(this);
            Brush cardBg = ThemeBrushes.Get("StudioSceneCardBrush", theme);
            Brush cardBorder = ThemeBrushes.Get("StudioDividerBrush", theme);
            Brush thumbBg = ThemeBrushes.Get("StudioCanvasCardBrush", theme);
            _syncing = true;
            _list.Items.Clear();
            _images.Clear();
            foreach (string name in vm.SceneChoices)
            {
                var image = new Image
                {
                    MaxHeight = 56,
                    MaxWidth = 148,
                    Stretch = Stretch.Uniform,
                    HorizontalAlignment = HorizontalAlignment.Center,
                    VerticalAlignment = VerticalAlignment.Center,
                    Opacity = 0,
                    OpacityTransition = new ScalarTransition { Duration = TimeSpan.FromMilliseconds(160) },
                };
                var thumbBox = new Border
                {
                    Height = 64,
                    CornerRadius = new CornerRadius(6),
                    Background = thumbBg,
                    Padding = new Thickness(6, 4, 6, 4),
                    Child = image,
                };
                var stack = new StackPanel { Spacing = 6 };
                stack.Children.Add(thumbBox);
                stack.Children.Add(new TextBlock
                {
                    Text = name,
                    FontSize = 12,
                    HorizontalAlignment = HorizontalAlignment.Center,
                    TextTrimming = TextTrimming.CharacterEllipsis,
                });
                var card = new Border
                {
                    Width = 166,
                    CornerRadius = new CornerRadius(8),
                    BorderThickness = new Thickness(1),
                    Background = cardBg,
                    BorderBrush = cardBorder,
                    Padding = new Thickness(6, 6, 6, 8),
                    Child = stack,
                    Tag = name,
                };
                AutomationProperties.SetName(card, name);
                int index = _images.Count;
                var menu = new MenuFlyout();
                menu.Opening += (_, _) =>
                {
                    menu.Items.Clear();
                    foreach (MenuFlyoutItem item in _vm is { } now ? SceneMenu.Items(this, now, index) : Array.Empty<MenuFlyoutItem>()) menu.Items.Add(item);
                };
                card.ContextFlyout = menu;
                _images.Add(image);
                _list.Items.Add(card);
            }
            _syncing = false;
        }
        SyncSelection();
        RenderNext(generation, 0);
    }

    private void RenderNext(int generation, int index, bool only = false)
    {
        DispatcherQueue.TryEnqueue(DispatcherQueuePriority.Low, () =>
        {
            if (generation != _generation || _vm is not { } vm || index >= _images.Count) return;
            Dictionary<string, object> look = AppearanceFormat.ToFlat(vm.ToSettings());
            look["scene_theme"] = vm.SceneAt(index)?.Target ?? "";
            look["scene_custom_colors"] = false;
            look["scene_speed"] = 0.0;
            look["show_preedit"] = false;
            look["layout"] = "horizontal";
            double scale = XamlRoot?.RasterizationScale ?? 1.0;
            if (NativePreviewRenderer.TryRender(JsonSerializer.Serialize(look), vm.UserDir, (uint)Math.Round(96 * scale), vm.SystemIsDark, Candidates, out var frame) &&
                frame is { SceneFailed: false })
            {
                var bitmap = new WriteableBitmap(frame.FullWidth, frame.FullHeight);
                using (Stream s = bitmap.PixelBuffer.AsStream()) s.Write(frame.PbgraPixels, 0, frame.PbgraPixels.Length);
                bitmap.Invalidate();
                _images[index].Source = bitmap;
                _images[index].Opacity = 1;
            }
            if (!only) RenderNext(generation, index + 1);
        });
    }
}
