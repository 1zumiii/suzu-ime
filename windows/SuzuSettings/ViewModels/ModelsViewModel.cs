using System.Collections.ObjectModel;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>模型名录中的一张卡片。命令委托给 <see cref="ModelsViewModel"/>。</summary>
public sealed class ModelItemViewModel : ObservableObject
{
    public ModelItemViewModel(ModelCatalogItem item, ModelsViewModel owner)
    {
        Item = item;
        InstallCommand = new AsyncRelayCommand(() => owner.InstallFromFileAsync(item));
        ActivateCommand = new AsyncRelayCommand(() => owner.ActivateAsync(item));
    }

    public ModelCatalogItem Item { get; }

    public string Title => Item.Title;

    public string Description =>
        $"标识：{Item.Id}  ·  文件：{Item.File}  ·  体积：{Item.SizeBytes / (1024.0 * 1024.0):F1} MB";

    public bool IsActive => Item.Active;

    public string StatusText => Item.Active ? "使用中" : (Item.Installed ? "已安装" : "未安装");

    public string InstallButtonText => Item.Installed ? "重新校验安装" : "从本地文件安装";

    public bool CanActivate => Item.Installed && !Item.Active;

    public IAsyncRelayCommand InstallCommand { get; }

    public IAsyncRelayCommand ActivateCommand { get; }
}

public sealed partial class ModelsViewModel : PageViewModelBase
{
    public const string CatalogUnavailableMessage = "暂未读取到模型名录（请确认安装目录 share/models.json 存在且服务已就绪）。";

    private readonly ISettingsService _service;
    private readonly IPickerService _pickers;
    private CancellationToken _activeToken;

    public ModelsViewModel(ISettingsService service, IFeedbackService feedback, IBusyService busy, IPickerService pickers)
        : base(feedback, busy)
    {
        _service = service;
        _pickers = pickers;
    }

    public ObservableCollection<ModelItemViewModel> Items { get; } = new();

    [ObservableProperty]
    private bool _isCatalogUnavailable;

    protected override Task OnActivateAsync(CancellationToken cancellationToken)
    {
        _activeToken = cancellationToken;
        return ReloadAsync(cancellationToken);
    }

    private async Task ReloadAsync(CancellationToken cancellationToken)
    {
        Items.Clear();
        IsCatalogUnavailable = false;

        List<ModelCatalogItem>? items = await _service.ListModelsAsync();
        if (cancellationToken.IsCancellationRequested) return;
        if (items == null)
        {
            IsCatalogUnavailable = true;
            return;
        }

        foreach (ModelCatalogItem item in items)
        {
            Items.Add(new ModelItemViewModel(item, this));
        }
    }

    internal Task InstallFromFileAsync(ModelCatalogItem item) =>
        GuardedAsync(async () =>
        {
            string? path = await _pickers.PickModelFileAsync();
            if (path == null) return;

            using (Busy.Begin())
            {
                var (ok, error) = await _service.InstallStagedModelAsync(item.Id, path);
                if (ok)
                {
                    Feedback.Show(FeedbackSeverity.Success, $"模型 {item.Title} 安装成功", "已通过 SHA-256 完整性校验并原子写入本地模型目录。");
                    await ReloadAsync(_activeToken);
                }
                else
                {
                    Feedback.Show(FeedbackSeverity.Error, $"模型 {item.Title} 校验未通过", error ?? "未知错误");
                }
            }
        });

    internal Task ActivateAsync(ModelCatalogItem item) =>
        BusyAsync(async () =>
        {
            var (ok, error) = await _service.ActivateModelAsync(item.Id);
            if (ok)
            {
                Feedback.Show(FeedbackSeverity.Success, $"已切换至 {item.Title}", "建议点击重新部署使新模型立即生效。");
                await ReloadAsync(_activeToken);
            }
            else
            {
                Feedback.Show(FeedbackSeverity.Error, "切换模型失败", error ?? "未知错误");
            }
        });
}
