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
        _owner = owner;
        DownloadCommand = new AsyncRelayCommand(() => owner.DownloadAndInstallAsync(this), () => CanDownload);
        InstallCommand = new AsyncRelayCommand(() => owner.InstallFromFileAsync(item), () => !IsDownloading);
        ActivateCommand = new AsyncRelayCommand(() => owner.ActivateAsync(item), () => CanActivate && !IsDownloading);
        DeleteCommand = new AsyncRelayCommand(() => owner.RemoveCatalogModelAsync(item), () => ShowDeleteButton);
        CancelDownloadCommand = new RelayCommand(() => Cts?.Cancel());
    }

    private readonly ModelsViewModel _owner;

    /// <summary>正在进行的下载；“停止”按钮取消它。</summary>
    internal CancellationTokenSource? Cts { get; set; }

    /// <summary>上次没下完的进度（0~1）。大于 0 时“下载”显示为“继续下载”。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(Detail))]
    [NotifyPropertyChangedFor(nameof(DownloadButtonText))]
    private double _partialProgress;

    public string DownloadButtonText => PartialProgress > 0 ? "继续下载" : "下载";

    /// <summary>下载中显示“停止”：已下的部分保留，再点“继续下载”接着下。</summary>
    public bool ShowCancelButton => IsDownloading;

    public IRelayCommand CancelDownloadCommand { get; }

    public ModelCatalogItem Item { get; }

    public string Title => Item.Title;

    /// <summary>卡片上的短名：“Suzu-UER6-PG200”显示为“PG200”。</summary>
    public string ShortTitle => Item.Title[(Item.Title.LastIndexOf('-') + 1)..];

    /// <summary>名录里的第一个是推荐模型。</summary>
    public bool IsRecommended { get; init; }

    /// <summary>点原初卡片上的一格：已在本机就使用，否则下载完再使用。</summary>
    [RelayCommand]
    private Task PickAsync() => _owner.PickCatalogModelAsync(this);

    public string SizeText => $"{Item.SizeBytes / (1024.0 * 1024.0):F1} MB";

    /// <summary>名称下面的一行：大小 · 状态。</summary>
    public string Detail => IsDownloading
        ? $"{SizeText} · 正在下载 {(int)Math.Round(DownloadProgress * 100)}%"
        : !Item.Installed && PartialProgress > 0
            ? $"{SizeText} · 已下载 {(int)Math.Floor(PartialProgress * 100)}%，可以继续下载"
            : $"{SizeText} · {StatusText}";

    /// <summary>
    /// 模型库接管推理（单独使用模型库里的模型，或 Syzygy 组合）时为真。这时下载的模型虽然仍是服务端的
    /// 激活模型，但不参与推理：卡片不显示“正在使用”，点“使用”把推理交还给它。
    /// </summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(IsActive))]
    [NotifyPropertyChangedFor(nameof(StatusText))]
    [NotifyPropertyChangedFor(nameof(Detail))]
    [NotifyPropertyChangedFor(nameof(CanActivate))]
    [NotifyPropertyChangedFor(nameof(ShowUseButton))]
    [NotifyPropertyChangedFor(nameof(ShowSelectedBadge))]
    private bool _overridden;

    partial void OnOverriddenChanged(bool value) => ActivateCommand.NotifyCanExecuteChanged();

    public bool IsActive => Item.Active && !Overridden;

    public string StatusText => IsActive ? "正在使用" : (Item.Installed ? "已在本机" : "未下载");

    public bool HasRepo => !string.IsNullOrWhiteSpace(Item.Repo);

    public bool CanDownload => !IsDownloading && HasRepo;

    public bool CanActivate => Item.Installed && !IsActive;

    /// <summary>右侧主按钮：已在本机显示“使用”，没下载显示“下载”。正在使用时不显示按钮。</summary>
    public bool ShowUseButton => CanActivate && !IsDownloading;

    public bool ShowDownloadButton => !Item.Installed && CanDownload;

    /// <summary>“⋯”菜单里的“重新下载”，只给已在本机的模型。</summary>
    public bool ShowRedownload => Item.Installed && HasRepo;

    /// <summary>
    /// “模型管理”里的删除：已在本机、不是服务端选中的模型才能删。模型库接管推理时，选中的下载模型
    /// 虽然没在推理，但切回单模型时要用它，也不给删。
    /// </summary>
    public bool ShowDeleteButton => Item.Installed && !Item.Active && !IsDownloading;

    /// <summary>选中的下载模型被模型库接管时，“模型管理”里既不显示“正在使用”也不给删，标成“已选中”。</summary>
    public bool ShowSelectedBadge => Item.Active && Overridden;

    public string DeleteConfirmText => $"删除 {Title}？再次使用时需要重新下载。";

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(Detail))]
    [NotifyPropertyChangedFor(nameof(CanDownload))]
    [NotifyPropertyChangedFor(nameof(ShowUseButton))]
    [NotifyPropertyChangedFor(nameof(ShowDownloadButton))]
    [NotifyPropertyChangedFor(nameof(ShowDeleteButton))]
    [NotifyPropertyChangedFor(nameof(ShowCancelButton))]
    private bool _isDownloading;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(Detail))]
    private double _downloadProgress;

    public double DownloadPercent => DownloadProgress * 100.0;

    partial void OnIsDownloadingChanged(bool value)
    {
        DownloadCommand.NotifyCanExecuteChanged();
        InstallCommand.NotifyCanExecuteChanged();
        ActivateCommand.NotifyCanExecuteChanged();
        DeleteCommand.NotifyCanExecuteChanged();
    }

    partial void OnDownloadProgressChanged(double value) =>
        OnPropertyChanged(nameof(DownloadPercent));

    public IAsyncRelayCommand DownloadCommand { get; }

    public IAsyncRelayCommand InstallCommand { get; }

    public IAsyncRelayCommand ActivateCommand { get; }

    public IAsyncRelayCommand DeleteCommand { get; }
}

public sealed partial class ModelsViewModel : PageViewModelBase
{
    public const string CatalogUnavailableMessage = "没有读到模型列表。确认输入法服务在运行，然后点“刷新”。";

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
        IModelDownloadService? downloader = null,
        IPleromaService? pleroma = null,
        IFolderLauncher? launcher = null)
        : base(feedback, busy)
    {
        _service = service;
        _pickers = pickers;
        _status = status;
        _downloader = downloader;
        _pleroma = pleroma;
        _launcher = launcher;
    }

    /// <summary>语音输入。没有时页面不显示这一节。</summary>
    public VoiceViewModel? Voice { get; init; }

    public bool HasVoice => Voice is { Available: true };

    /// <summary>
    /// 模型卡片。每次刷新换一个新列表，不在原列表上 Clear 再重建：
    /// 切页后旧页面的 ItemsRepeater 还挂在原列表上，原地清空偶尔会让 XAML 抛 E_FAIL，接着整个设置程序崩溃。
    /// </summary>
    [ObservableProperty]
    private ObservableCollection<ModelItemViewModel> _items = new();

    [ObservableProperty]
    private bool _isCatalogUnavailable;

    // 万象语法模型不再提供下载。装了才显示：先提示可以移除，选了保留才是开关和删除
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(ShowGrammarNotice))]
    [NotifyPropertyChangedFor(nameof(ShowGrammarSwitch))]
    private bool _grammarInstalled;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(ShowGrammarNotice))]
    [NotifyPropertyChangedFor(nameof(ShowGrammarSwitch))]
    private bool _grammarKept;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(GrammarDetail))]
    private long _grammarSizeBytes;

    /// <summary>名称下面的一行：大小 · 状态。</summary>
    public string GrammarDetail => $"{GrammarSizeBytes / (1024.0 * 1024.0):F1} MB · {(GrammarEnabled ? "已启用" : "已停用")}";

    public bool ShowGrammarNotice => GrammarInstalled && !GrammarKept;

    public bool ShowGrammarSwitch => GrammarInstalled && GrammarKept;

    private bool _grammarEnabled = true;

    /// <summary>语法模型开关：写入或删除用户目录的 suzu_grammar.yaml 补丁，再让输入法换上。</summary>
    public bool GrammarEnabled
    {
        get => _grammarEnabled;
        set
        {
            if (_grammarEnabled == value) return;
            _grammarEnabled = value;
            OnPropertyChanged();
            OnPropertyChanged(nameof(GrammarDetail));
            if (_suppressGrammarSwitch) return;
            _ = GuardedAsync(async () =>
            {
                try
                {
                    GrammarSwitch.SetEnabled(ResolveUserDir(), value);
                }
                catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
                {
                    Feedback.Show(FeedbackSeverity.Error, value ? "没能启用语法模型" : "没能停用语法模型", ex.Message);
                    RefreshGrammarStatus();
                    return;
                }
                await _service.TriggerDeployAsync();
                Feedback.Show(FeedbackSeverity.Success, value ? "已启用语法模型" : "已停用语法模型", "");
            });
        }
    }

    private bool _suppressGrammarSwitch;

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
        GrammarKept = GrammarSwitch.IsKept(ResolveUserDir());
        GrammarSizeBytes = info.SizeBytes;
        _suppressGrammarSwitch = true;
        try { GrammarEnabled = GrammarSwitch.IsEnabled(ResolveUserDir()); }
        finally { _suppressGrammarSwitch = false; }
    }

    private async Task ReloadAsync(CancellationToken cancellationToken)
    {
        RefreshGrammarStatus();
        RefreshAiEnabled();
        await RefreshPleromaAsync(full: true);
        await RefreshModelCatalogAsync(cancellationToken);
        ShowDefaultHenosis();
    }

    private async Task RefreshModelCatalogAsync(CancellationToken cancellationToken)
    {
        if (cancellationToken.IsCancellationRequested) return;

        List<ModelCatalogItem>? items = await _service.ListModelsAsync();
        if (cancellationToken.IsCancellationRequested) return;
        if (items == null)
        {
            if (Items.Count == 0) IsCatalogUnavailable = true;
            return;
        }
        IsCatalogUnavailable = false;

        // 再次进入本页时目录通常没变：保留现有卡片，不整批重建（重建会让卡片闪一下）
        if (Items.Select(c => c.Item).SequenceEqual(items))
        {
            ApplyOverride();
            return;
        }

        var existingById = new Dictionary<string, ModelItemViewModel>(StringComparer.Ordinal);
        foreach (ModelItemViewModel existing in Items)
        {
            existingById[existing.Item.Id] = existing;
        }

        var next = new ObservableCollection<ModelItemViewModel>();
        foreach (ModelCatalogItem item in items)
        {
            // 下载进行中切回页面时保留原卡片，进度条不丢。
            if (existingById.TryGetValue(item.Id, out ModelItemViewModel? prev) && prev.IsDownloading)
            {
                next.Add(prev);
            }
            else
            {
                next.Add(new ModelItemViewModel(item, this)
                {
                    PartialProgress = _downloader?.PartialProgress(item) ?? 0,
                    IsRecommended = next.Count == 0,
                });
            }
        }
        Items = next;
        OnPropertyChanged(nameof(SingleTitle));
        OnPropertyChanged(nameof(InferenceSummary));
        ApplyOverride();
        RebuildLibraryRows();
    }

    /// <summary>原初卡片的标题：正在用的模型，没有时是推荐模型。</summary>
    public string SingleTitle =>
        LibraryRows.FirstOrDefault(r => r.IsSelected)?.Model.ShortTitle
        ?? (Items.FirstOrDefault(c => c.Item.Active) ?? Items.FirstOrDefault())?.ShortTitle ?? "未选择";

    internal async Task PickCatalogModelAsync(ModelItemViewModel card)
    {
        if (card.IsActive || card.IsDownloading) return;
        if (!card.Item.Installed)
        {
            await DownloadAndInstallAsync(card);
            // 下载期间换了模式，或没装上：不再切换
            if (!IsSingle || Items.FirstOrDefault(c => c.Item.Id == card.Item.Id) is not { Item.Installed: true } ready || ready.IsActive) return;
            card = ready;
        }
        await ActivateAsync(card.Item);
    }

    internal Task DownloadAndInstallAsync(ModelItemViewModel card) =>
        GuardedAsync(async () =>
        {
            if (_downloader == null)
            {
                Feedback.Show(FeedbackSeverity.Warning, "不支持在线下载，请从文件导入", "");
                return;
            }

            card.IsDownloading = true;
            card.DownloadProgress = card.PartialProgress;
            using var cts = new CancellationTokenSource();
            card.Cts = cts;
            try
            {
                using (Busy.Begin())
                {
                    var progress = new ThrottledProgress(p => card.DownloadProgress = p);
                    // 下载不绑定页面切换 token，切到其他设置页时后台继续下载；只有“停止”按钮取消它。
                    // 整个读写循环放到线程池上，界面线程只收限频后的进度。
                    var (modelPath, vocabPath) = await Task.Run(() => _downloader.DownloadAiModelAsync(card.Item, progress, cts.Token));
                    var (ok, error) = await _service.InstallStagedModelAsync(card.Item.Id, modelPath, vocabPath);
                    // 下完了：装好了不再需要暂存；没装上（多半校验失败）也从头下
                    _downloader.DiscardPartial(card.Item);
                    if (ok)
                    {
                        Feedback.Show(
                            FeedbackSeverity.Success,
                            $"已下载 {card.Item.Title}",
                            "");
                        card.IsDownloading = false;
                        await ReloadAsync(CancellationToken.None);
                    }
                    else
                    {
                        Feedback.Show(FeedbackSeverity.Error, $"{card.Item.Title} 没有装上", error ?? "未知错误");
                    }
                }
            }
            catch (OperationCanceledException) when (cts.IsCancellationRequested)
            {
                Feedback.Show(FeedbackSeverity.Informational, $"已暂停下载 {card.Item.Title}", "");
            }
            finally
            {
                card.Cts = null;
                card.IsDownloading = false;
                card.PartialProgress = _downloader.PartialProgress(card.Item);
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
                    Feedback.Show(FeedbackSeverity.Success, $"已导入 {item.Title}", "");
                    await ReloadAsync(_activeToken);
                }
                else
                {
                    Feedback.Show(FeedbackSeverity.Error, $"{item.Title} 没有装上", error ?? "未知错误");
                }
            }
        });

    internal Task ActivateAsync(ModelCatalogItem item) =>
        BusyAsync(async () =>
        {
            // 改用下载的模型：模型库这边停用，记住单模型模式（同 Mac 的 yieldToCatalog）
            if (!await YieldToCatalogAsync()) return;
            if (item.Active)
            {
                // 服务端本来就选着它，只是被模型库接管了；交还后下一次按键生效，不用部署
                Feedback.Show(FeedbackSeverity.Success, $"已切换到 {item.Title}", "");
                await ReloadAsync(_activeToken);
                return;
            }
            var (ok, error) = await _service.ActivateModelAsync(item.Id);
            if (ok)
            {
                // 服务端切换模型只改配置，让核心现在就换上。
                await _service.TriggerDeployAsync();
                Feedback.Show(FeedbackSeverity.Success, $"已切换到 {item.Title}", "");
                await ReloadAsync(_activeToken);
            }
            else
            {
                Feedback.Show(FeedbackSeverity.Error, "没能切换模型", error ?? "未知错误");
            }
        });

    [RelayCommand]
    private Task KeepGrammarAsync() =>
        GuardedAsync(() =>
        {
            GrammarSwitch.Keep(ResolveUserDir());
            GrammarKept = true;
            return Task.CompletedTask;
        });

    [RelayCommand]
    private Task RemoveGrammarAsync() =>
        BusyAsync(async () =>
        {
            if (_downloader == null) return;
            string userDir = ResolveUserDir();
            bool wasEnabled = GrammarSwitch.IsEnabled(userDir);
            try
            {
                // 先停用，让引擎放开文件再删
                if (wasEnabled)
                {
                    GrammarSwitch.SetEnabled(userDir, false);
                    await _service.TriggerDeployAsync();
                }
                await _downloader.RemoveGrammarAsync(userDir);
                GrammarSwitch.MarkRemoved(userDir);
                Feedback.Show(FeedbackSeverity.Success, "已移除语法模型", "");
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
                if (wasEnabled)
                {
                    GrammarSwitch.SetEnabled(userDir, true);
                    await _service.TriggerDeployAsync();
                }
                Feedback.Show(FeedbackSeverity.Error, "没能移除语法模型", ex.Message);
            }
            RefreshGrammarStatus();
        });
}
