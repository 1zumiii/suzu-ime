using System.Collections.ObjectModel;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>模型名录中的一张卡片。命令委托给 <see cref="ModelsViewModel"/>。</summary>
public sealed partial class ModelItemViewModel : ObservableObject
{
    public ModelItemViewModel(ModelCatalogItem item, ModelsViewModel owner)
    {
        Item = item;
        DownloadCommand = new AsyncRelayCommand(() => owner.DownloadAndInstallAsync(this), () => CanDownload);
        InstallCommand = new AsyncRelayCommand(() => owner.InstallFromFileAsync(item), () => !IsDownloading);
        ActivateCommand = new AsyncRelayCommand(() => owner.ActivateAsync(item), () => CanActivate && !IsDownloading);
    }

    public ModelCatalogItem Item { get; }

    public string Title => Item.Title;

    public string Description =>
        $"标识：{Item.Id}  ·  文件：{Item.File}  ·  体积：{Item.SizeBytes / (1024.0 * 1024.0):F1} MB";

    public bool IsActive => Item.Active;

    public string StatusText => Item.Active ? "使用中" : (Item.Installed ? "已安装" : "未安装");

    public string DownloadButtonText => IsDownloading
        ? $"下载中 {(int)Math.Round(DownloadProgress * 100)}%"
        : (Item.Installed ? "重新下载" : "在线下载并安装");

    public string InstallButtonText => Item.Installed ? "本地重新安装" : "从本地文件安装";

    public bool CanDownload => !IsDownloading && !string.IsNullOrWhiteSpace(Item.Repo);

    public bool CanActivate => Item.Installed && !Item.Active;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(DownloadButtonText))]
    [NotifyPropertyChangedFor(nameof(CanDownload))]
    private bool _isDownloading;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(DownloadButtonText))]
    private double _downloadProgress;

    public double DownloadPercent => DownloadProgress * 100.0;

    partial void OnIsDownloadingChanged(bool value)
    {
        DownloadCommand.NotifyCanExecuteChanged();
        InstallCommand.NotifyCanExecuteChanged();
        ActivateCommand.NotifyCanExecuteChanged();
    }

    partial void OnDownloadProgressChanged(double value) =>
        OnPropertyChanged(nameof(DownloadPercent));

    public IAsyncRelayCommand DownloadCommand { get; }

    public IAsyncRelayCommand InstallCommand { get; }

    public IAsyncRelayCommand ActivateCommand { get; }
}

public sealed partial class ModelsViewModel : PageViewModelBase
{
    public const string CatalogUnavailableMessage = "暂未读取到模型名录（请确认安装目录 share/models.json 存在且服务已就绪）。";

    private readonly ISettingsService _service;
    private readonly IPickerService _pickers;
    private readonly IStatusSource? _status;
    private readonly IModelDownloadService? _downloader;
    private CancellationToken _activeToken;

    public ModelsViewModel(
        ISettingsService service,
        IFeedbackService feedback,
        IBusyService busy,
        IPickerService pickers,
        IStatusSource? status = null,
        IModelDownloadService? downloader = null)
        : base(feedback, busy)
    {
        _service = service;
        _pickers = pickers;
        _status = status;
        _downloader = downloader;
    }

    public ObservableCollection<ModelItemViewModel> Items { get; } = new();

    [ObservableProperty]
    private bool _isCatalogUnavailable;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(GrammarStatusText))]
    [NotifyPropertyChangedFor(nameof(GrammarDescription))]
    [NotifyPropertyChangedFor(nameof(GrammarDownloadButtonText))]
    private bool _grammarInstalled;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(GrammarDescription))]
    private long _grammarSizeBytes;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(GrammarDownloadButtonText))]
    [NotifyCanExecuteChangedFor(nameof(DownloadGrammarCommand))]
    [NotifyCanExecuteChangedFor(nameof(ImportGrammarCommand))]
    private bool _isGrammarDownloading;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(GrammarDownloadButtonText))]
    [NotifyPropertyChangedFor(nameof(GrammarDownloadPercent))]
    private double _grammarDownloadProgress;

    public double GrammarDownloadPercent => GrammarDownloadProgress * 100.0;

    public string GrammarStatusText => GrammarInstalled ? "已安装" : "未安装";

    public string GrammarDescription => GrammarInstalled
        ? $"文件：wanxiang-lts-zh-hans.gram  ·  已安装（{GrammarSizeBytes / (1024.0 * 1024.0):F1} MB）"
        : "文件：wanxiang-lts-zh-hans.gram  ·  约 380 MB（来自 GitHub Releases，用于长句语法与上下文联想）";

    public string GrammarDownloadButtonText => IsGrammarDownloading
        ? $"下载中 {(int)Math.Round(GrammarDownloadPercent)}%"
        : (GrammarInstalled ? "重新下载" : "从 GitHub 下载");

    protected override Task OnActivateAsync(CancellationToken cancellationToken)
    {
        _activeToken = cancellationToken;
        return ReloadAsync(cancellationToken);
    }

    private string ResolveUserDir()
    {
        string? fromStatus = _status?.CurrentStatus?.UserDir;
        if (!string.IsNullOrWhiteSpace(fromStatus)) return fromStatus;
        string localAppData = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        return Path.Combine(localAppData, "Suzu", "rime");
    }

    private void RefreshGrammarStatus()
    {
        if (_downloader == null) return;
        GrammarStatusInfo info = _downloader.GetGrammarStatus(ResolveUserDir());
        GrammarInstalled = info.Installed;
        GrammarSizeBytes = info.SizeBytes;
    }

    private async Task ReloadAsync(CancellationToken cancellationToken)
    {
        IsCatalogUnavailable = false;
        RefreshGrammarStatus();

        List<ModelCatalogItem>? items = await _service.ListModelsAsync();
        if (cancellationToken.IsCancellationRequested) return;
        if (items == null)
        {
            if (Items.Count == 0) IsCatalogUnavailable = true;
            return;
        }

        var existingById = new Dictionary<string, ModelItemViewModel>(StringComparer.Ordinal);
        foreach (ModelItemViewModel existing in Items)
        {
            existingById[existing.Item.Id] = existing;
        }

        Items.Clear();
        foreach (ModelCatalogItem item in items)
        {
            // 下载进行中切回页面时保留原卡片，进度条不丢。
            if (existingById.TryGetValue(item.Id, out ModelItemViewModel? prev) && prev.IsDownloading)
            {
                Items.Add(prev);
            }
            else
            {
                Items.Add(new ModelItemViewModel(item, this));
            }
        }
    }

    internal Task DownloadAndInstallAsync(ModelItemViewModel card) =>
        GuardedAsync(async () =>
        {
            if (_downloader == null)
            {
                Feedback.Show(FeedbackSeverity.Warning, "下载服务未就绪", "当前环境未配置在线下载器，请使用本地文件安装。");
                return;
            }

            card.IsDownloading = true;
            card.DownloadProgress = 0;
            try
            {
                using (Busy.Begin())
                {
                    var progress = new Progress<double>(p => card.DownloadProgress = p);
                    // 下载不绑定页面切换 token，切到其他设置页时后台继续下载。
                    var (modelPath, vocabPath) = await _downloader.DownloadAiModelAsync(card.Item, progress, CancellationToken.None);
                    var (ok, error) = await _service.InstallStagedModelAsync(card.Item.Id, modelPath, vocabPath);
                    if (ok)
                    {
                        Feedback.Show(
                            FeedbackSeverity.Success,
                            $"模型 {card.Item.Title} 下载并安装成功",
                            "已通过 SHA-256 完整性校验并原子写入本地模型目录。");
                        card.IsDownloading = false;
                        await ReloadAsync(CancellationToken.None);
                    }
                    else
                    {
                        Feedback.Show(FeedbackSeverity.Error, $"模型 {card.Item.Title} 校验未通过", error ?? "未知错误");
                    }
                }
            }
            catch (OperationCanceledException)
            {
                // 用户取消
            }
            finally
            {
                card.IsDownloading = false;
            }
        });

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

    private bool CanOperateGrammar() => !IsGrammarDownloading;

    [RelayCommand(CanExecute = nameof(CanOperateGrammar))]
    private Task DownloadGrammarAsync() =>
        GuardedAsync(async () =>
        {
            if (_downloader == null)
            {
                Feedback.Show(FeedbackSeverity.Warning, "下载服务未就绪", "当前环境未配置在线下载器，请使用本地文件导入。");
                return;
            }

            IsGrammarDownloading = true;
            GrammarDownloadProgress = 0;
            try
            {
                using (Busy.Begin())
                {
                    var progress = new Progress<double>(p => GrammarDownloadProgress = p);
                    // 下载不绑定页面切换 token，切页时后台继续。
                    GrammarStatusInfo info = await _downloader.DownloadGrammarAsync(ResolveUserDir(), progress, CancellationToken.None);
                    GrammarInstalled = info.Installed;
                    GrammarSizeBytes = info.SizeBytes;
                    await _service.TriggerDeployAsync();
                    Feedback.Show(
                        FeedbackSeverity.Success,
                        "万象语法模型已就绪",
                        "已下载并写入本地 Rime 目录，正在自动重新部署生效。");
                }
            }
            catch (OperationCanceledException)
            {
                // 页面切换取消
            }
            finally
            {
                IsGrammarDownloading = false;
            }
        });

    [RelayCommand(CanExecute = nameof(CanOperateGrammar))]
    private Task ImportGrammarAsync() =>
        GuardedAsync(async () =>
        {
            if (_downloader == null)
            {
                Feedback.Show(FeedbackSeverity.Warning, "导入服务未就绪", "当前环境未配置文件导入器。");
                return;
            }

            string? path = await _pickers.PickGrammarFileAsync();
            if (path == null) return;

            using (Busy.Begin())
            {
                GrammarStatusInfo info = await _downloader.ImportGrammarFileAsync(path, ResolveUserDir(), _activeToken);
                GrammarInstalled = info.Installed;
                GrammarSizeBytes = info.SizeBytes;
                await _service.TriggerDeployAsync();
                Feedback.Show(
                    FeedbackSeverity.Success,
                    "万象语法模型导入成功",
                    "已复制到本地 Rime 目录并触发重新部署。");
            }
        });
}
