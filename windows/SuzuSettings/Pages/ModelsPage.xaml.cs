using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Navigation;
using SuzuSettings.Services;
using Windows.Storage.Pickers;
using WinRT.Interop;

namespace SuzuSettings.Pages;

public sealed partial class ModelsPage : Page
{
    private IPageHost? _host;

    public ModelsPage()
    {
        InitializeComponent();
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
        ModelsContainer.Children.Clear();

        List<ModelCatalogItem>? items = await _host.Service.ListModelsAsync();
        if (items == null)
        {
            ModelsContainer.Children.Add(new TextBlock
            {
                Text = "暂未读取到模型名录（请确认安装目录 share/models.json 存在且服务已就绪）。",
                Style = (Style)Application.Current.Resources["CardDescriptionStyle"],
            });
            return;
        }

        foreach (ModelCatalogItem item in items)
        {
            string sizeMb = $"{item.SizeBytes / (1024.0 * 1024.0):F1} MB";
            var card = new Border { Style = (Style)Application.Current.Resources["SettingsCardStyle"] };
            var grid = new Grid { ColumnSpacing = 16 };
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

            var info = new StackPanel { Spacing = 4 };
            var titleRow = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
            titleRow.Children.Add(new TextBlock { Text = item.Title, Style = (Style)Application.Current.Resources["CardTitleStyle"] });
            titleRow.Children.Add(new Border
            {
                Padding = new Thickness(8, 2, 8, 2),
                CornerRadius = new CornerRadius(10),
                Background = (Brush)Application.Current.Resources["SubtleFillColorSecondaryBrush"],
                Child = new TextBlock
                {
                    Text = item.Active ? "使用中" : (item.Installed ? "已安装" : "未安装"),
                    FontSize = 11,
                    Foreground = item.Active
                        ? (Brush)Application.Current.Resources["AccentTextFillColorPrimaryBrush"]
                        : (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
                },
            });
            info.Children.Add(titleRow);
            info.Children.Add(new TextBlock
            {
                Text = $"标识：{item.Id}  ·  文件：{item.File}  ·  体积：{sizeMb}",
                Style = (Style)Application.Current.Resources["CardDescriptionStyle"],
            });
            Grid.SetColumn(info, 0);
            grid.Children.Add(info);

            var actions = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, VerticalAlignment = VerticalAlignment.Center };
            var installBtn = new Button { Content = item.Installed ? "重新校验安装" : "从本地文件安装" };
            installBtn.Click += async (_, _) => await InstallFromFileAsync(item);
            actions.Children.Add(installBtn);

            if (item.Installed && !item.Active)
            {
                var activateBtn = new Button
                {
                    Content = "切换使用",
                    Style = (Style)Application.Current.Resources["AccentButtonStyle"],
                };
                activateBtn.Click += async (_, _) => await ActivateAsync(item);
                actions.Children.Add(activateBtn);
            }

            Grid.SetColumn(actions, 1);
            grid.Children.Add(actions);

            card.Child = grid;
            ModelsContainer.Children.Add(card);
        }
    }

    private async Task InstallFromFileAsync(ModelCatalogItem item)
    {
        if (_host == null) return;
        var picker = new FileOpenPicker();
        InitializeWithWindow.Initialize(picker, _host.WindowHandle);
        picker.FileTypeFilter.Add(".gguf");
        picker.FileTypeFilter.Add("*");

        var picked = await picker.PickSingleFileAsync();
        if (picked == null) return;

        _host.SetBusy(true);
        try
        {
            var (ok, error) = await _host.Service.InstallStagedModelAsync(item.Id, picked.Path);
            if (ok)
            {
                _host.ShowFeedback(InfoBarSeverity.Success, $"模型 {item.Title} 安装成功", "已通过 SHA-256 完整性校验并原子写入本地模型目录。");
                await LoadAsync();
            }
            else
            {
                _host.ShowFeedback(InfoBarSeverity.Error, $"模型 {item.Title} 校验未通过", error ?? "未知错误");
            }
        }
        finally { _host.SetBusy(false); }
    }

    private async Task ActivateAsync(ModelCatalogItem item)
    {
        if (_host == null) return;
        _host.SetBusy(true);
        try
        {
            var (ok, error) = await _host.Service.ActivateModelAsync(item.Id);
            if (ok)
            {
                _host.ShowFeedback(InfoBarSeverity.Success, $"已切换至 {item.Title}", "建议点击重新部署使新模型立即生效。");
                await LoadAsync();
            }
            else
            {
                _host.ShowFeedback(InfoBarSeverity.Error, "切换模型失败", error ?? "未知错误");
            }
        }
        finally { _host.SetBusy(false); }
    }
}
