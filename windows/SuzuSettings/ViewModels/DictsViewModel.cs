using System.Collections.ObjectModel;
using System.Globalization;
using System.Text.Json;
using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>内置词库分组里的一行附加词库（萌娘百科、口语句式）。</summary>
public sealed partial class AddonRowViewModel : ObservableObject
{
    private readonly DictsViewModel _owner;
    private readonly bool _ready;

    public AddonRowViewModel(DictsViewModel owner, DictAddon addon, DictInfo? installed, bool downloading, bool building)
    {
        _owner = owner;
        Addon = addon;
        Installed = installed;
        IsDownloading = downloading;
        _isOn = downloading || (installed?.Enabled ?? false);
        CanToggle = !downloading && !building;
        _ready = true;
    }

    public DictAddon Addon { get; }
    public DictInfo? Installed { get; }
    public string Title => Addon.Title;
    public string Tooltip => Addon.Source;
    public bool IsDownloading { get; }
    public bool CanToggle { get; }

    public string Detail
    {
        get
        {
            if (IsDownloading) return "正在下载…";
            if (Installed != null) return $"{DictsViewModel.Number(Installed.Counts.Total)} 条 · {Addon.License}";
            return $"{DictsViewModel.Size(Addon.Size)} · {Addon.License} · 启用时下载";
        }
    }

    [ObservableProperty]
    private bool _isOn;

    partial void OnIsOnChanged(bool value)
    {
        if (_ready) _ = _owner.SetAddonEnabledAsync(this, value);
    }
}

/// <summary>外部词库分组里的一行用户导入的词库。</summary>
public sealed partial class DictRowViewModel : ObservableObject
{
    private readonly DictsViewModel _owner;
    private readonly bool _ready;

    public DictRowViewModel(DictsViewModel owner, DictInfo dict, bool building)
    {
        _owner = owner;
        Dict = dict;
        _isOn = dict.Enabled;
        _modeIndex = dict.Mode == "common" ? 1 : 0;
        CanEdit = !building;
        _ready = true;
    }

    public DictInfo Dict { get; }
    public string Name => Dict.Name;
    public bool CanEdit { get; }

    /// <summary>文本词表用文档图标，其他用书。</summary>
    public string Glyph => Dict.Format == "txt" ? "" : "";

    public string Detail
    {
        get
        {
            string text = $"{DictsViewModel.FormatLabel(Dict.Format)} · {DictsViewModel.Number(Dict.Counts.Total)} 条";
            if (Dict.PendingReview > 0) text += $" · {DictsViewModel.Number(Dict.PendingReview)} 条待确认";
            return text;
        }
    }

    public bool HasPendingReview => Dict.PendingReview > 0;
    public string ReviewMenuText => $"校对读音（{DictsViewModel.Number(Dict.PendingReview)} 条待确认）";

    [ObservableProperty]
    private bool _isOn;

    /// <summary>0 = 补充，1 = 常用。</summary>
    [ObservableProperty]
    private int _modeIndex;

    partial void OnIsOnChanged(bool value)
    {
        if (_ready) _ = _owner.UpdateAsync(Dict, new Dictionary<string, object> { ["enabled"] = value });
    }

    partial void OnModeIndexChanged(int value)
    {
        if (_ready && value >= 0)
        {
            _ = _owner.UpdateAsync(Dict, new Dictionary<string, object> { ["mode"] = value == 1 ? "common" : "supplement" });
        }
    }
}

/// <summary>
/// 词库页（ime-151、ime-152）。结构、控件取舍和文案照 Mac 定稿（memdb-docs ime/2026-12-09-dict-page-ui-spec.md，
/// Mac 源码 macos/SuzuSettings/Sources/Dicts/DictStore.swift、DictsView.swift）。
/// </summary>
public sealed partial class DictsViewModel : PageViewModelBase
{
    public const int ReviewPage = 100;

    private readonly IDictService _dicts;
    private readonly HashSet<string> _downloading = new(StringComparer.Ordinal);
    private List<DictAddon> _addons = new();
    private List<DictInfo> _all = new();
    private CancellationTokenSource? _pollCts;
    private bool _reviewEdited;

    public DictsViewModel(IDictService dicts, IFeedbackService feedback, IBusyService busy)
        : base(feedback, busy)
    {
        _dicts = dicts;
    }

    /// <summary>选择要导入的文件；由组合根接到窗口的文件选择框。</summary>
    public Func<Task<string?>>? PickFile { get; set; }

    // 每次刷新换新列表，不在原列表上 Clear 再重建（见 ModelsViewModel.Items 的说明）
    [ObservableProperty]
    private ObservableCollection<AddonRowViewModel> _addonRows = new();

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasNoImported))]
    private ObservableCollection<DictRowViewModel> _importedRows = new();

    public bool HasNoImported => ImportedRows.Count == 0;

    /// <summary>外部词库分组底部的红字（导入失败、编译失败等）。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasError))]
    private string _error = "";

    public bool HasError => Error.Length > 0;

    /// <summary>内置词库分组底部的红字（附加词库下载或导入出错）。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasAddonError))]
    private string _addonError = "";

    public bool HasAddonError => AddonError.Length > 0;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(IsBuilding))]
    [NotifyPropertyChangedFor(nameof(BuildSummary))]
    [NotifyPropertyChangedFor(nameof(HasBuildSummary))]
    [NotifyPropertyChangedFor(nameof(BuildNeedsAttention))]
    [NotifyPropertyChangedFor(nameof(BuildIsOk))]
    private DictBuild? _build;

    /// <summary>正在解析选中的文件（导入按钮显示转圈）。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(CanImport))]
    private bool _isParsing;

    public bool CanImport => !IsParsing;

    public bool IsBuilding => Build?.State == "building";

    /// <summary>编译中或出错时状态行要突出显示。</summary>
    public bool BuildNeedsAttention => Build != null &&
        (Build.ComposeError.Length > 0 || Build.State == "building" || (Build.State == "waiting" && Build.Last == "failed"));

    /// <summary>状态行图标：已生效显示绿色对勾，其余（等待、失败）显示橙色感叹号；编译中显示转圈。</summary>
    public bool BuildIsOk => Build != null && Build.ComposeError.Length == 0 && Build.State == "ok";

    public bool HasBuildSummary => BuildSummary != null;

    /// <summary>编译状态的一句话；没有启用任何附加或外部词库时为 null，不显示。</summary>
    public string? BuildSummary => Summarize(Build);

    public static string? Summarize(DictBuild? build)
    {
        if (build == null) return null;
        if (build.ComposeError.Length > 0)
        {
            return $"合并词库失败：{Describe(build.ComposeError) ?? build.ComposeError}";
        }
        switch (build.State)
        {
            case "building":
                return "输入法正在编译词库…";
            case "waiting":
                if (build.Last == "failed")
                {
                    return $"编译失败（{Describe(build.Message) ?? build.Message}），仍在使用原有词库。";
                }
                return "已保存，切换到 Suzu 输入时生效。";
            default:
                // 只统计外部导入的词条，内置附加词库不算；没有外部导入生效时不显示
                long n = build.ActiveUserEntries >= 0 ? build.ActiveUserEntries : build.ActiveEntries;
                return n > 0 ? $"词库已生效 · 有效附加词条 {Number(n)} 条" : null;
        }
    }

    // ---- 导入

    [ObservableProperty]
    private DictPreview? _preview;

    public string PreviewFileName { get; private set; } = "";

    /// <summary>导入窗口里的红字。</summary>
    [ObservableProperty]
    private string _previewError = "";

    // ---- 读音校对

    public DictInfo? Reviewing { get; private set; }

    [ObservableProperty]
    private ObservableCollection<DictEntry> _reviewEntries = new();

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasMoreReview))]
    private int _reviewMatched;

    public bool HasMoreReview => ReviewEntries.Count < ReviewMatched;

    [ObservableProperty]
    private string _reviewError = "";

    protected override async Task OnActivateAsync(CancellationToken cancellationToken)
    {
        if (_addons.Count == 0) _addons = await _dicts.CatalogAsync();
        cancellationToken.ThrowIfCancellationRequested();
        await RefreshAsync();
        if (IsBuilding) WatchBuild();
        await RefreshPackStatusAsync();
        _ = CheckPackUpdateAsync(quiet: true);
    }

    // ---- 主词库更新：名录里的白霜包有新提交时下载，由核心换进用户目录，盖住内置的那份

    public enum PackPhaseKind
    {
        Idle,
        Checking,
        UpToDate,
        Downloading,
        Installing,
    }

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(MainDictDetail), nameof(PackBusy), nameof(ShowPackUpdate), nameof(ShowPackCheck))]
    private PackPhaseKind _packPhase;

    /// <summary>名录里有比正在用的更新的版本时不为空。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(ShowPackUpdate), nameof(ShowPackCheck))]
    private DictRemotePack? _packUpdate;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(ShowPackCheck))]
    private DictPackStatus? _packStatus;


    /// <summary>有无可用更新变化时通知外壳，更新导航上的标记。</summary>
    public Action<bool>? PackUpdateChanged { get; init; }

    partial void OnPackUpdateChanged(DictRemotePack? value) => PackUpdateChanged?.Invoke(value != null);

    /// <summary>打开设置时静默查一次；服务没连上或网络不通都不提示。</summary>
    public async Task CheckPackUpdateOnStartupAsync()
    {
        try
        {
            if (PackStatus == null) await RefreshPackStatusAsync();
            await CheckPackUpdateAsync(quiet: true);
        }
        catch (Exception ex) when (ex is IOException or TimeoutException or InvalidOperationException or OperationCanceledException)
        {
        }
    }

    public bool PackBusy => PackPhase is PackPhaseKind.Checking or PackPhaseKind.Downloading or PackPhaseKind.Installing;
    public bool ShowPackUpdate => !PackBusy && PackUpdate != null;
    public bool ShowPackCheck => !PackBusy && PackUpdate == null && PackStatus != null;

    public string MainDictDetail => PackPhase switch
    {
        PackPhaseKind.Checking => "内置主词库 · 始终启用 · 正在检查更新…",
        PackPhaseKind.Downloading => "正在下载新版词库…",
        PackPhaseKind.Installing => "正在安装新版词库…",
        PackPhaseKind.UpToDate => "内置主词库 · 始终启用 · 已是最新版本",
        _ => "内置主词库 · 始终启用",
    };

    public async Task RefreshPackStatusAsync()
    {
        DictReply r = await _dicts.PackStatusAsync();
        if (r.Ok && DictJson.Decode<DictPackStatus>(r.Json) is { } status) PackStatus = status;
    }

    /// <summary>每次打开词库页静默查一次；点“检查更新”时出错或已是最新都要告诉用户。</summary>
    public async Task CheckPackUpdateAsync(bool quiet)
    {
        if (PackBusy || PackStatus is not { Pack.Length: > 0 } current) return;
        PackPhase = PackPhaseKind.Checking;
        AddonError = "";
        try
        {
            DictRemotePack? remote = await _dicts.FetchRemotePackAsync(current.Pack, CancellationToken.None);
            PackUpdate = remote != null && await _dicts.IsNewerAsync(remote, current.Commit, CancellationToken.None) ? remote : null;
            PackPhase = PackUpdate == null && !quiet ? PackPhaseKind.UpToDate : PackPhaseKind.Idle;
        }
        catch (Exception ex) when (ex is HttpRequestException or IOException or InvalidDataException or TaskCanceledException)
        {
            PackPhase = PackPhaseKind.Idle;
            if (!quiet) AddonError = $"检查更新失败：{ex.Message}";
        }
    }

    /// <summary>下载、校验、解压，由核心换进用户目录；服务随后请求部署（重新编译词库）。</summary>
    public async Task UpdatePackAsync()
    {
        if (PackBusy || PackUpdate is not { } offered || PackStatus is not { } current) return;
        PackPhase = PackPhaseKind.Downloading;
        AddonError = "";
        string? dir = null;
        try
        {
            // 页面开着期间名录可能变了：下载前再读一次，以最新名录为准，和正在用的相同就不装
            DictRemotePack? remote = await _dicts.FetchRemotePackAsync(offered.Id, CancellationToken.None);
            if (remote == null || !await _dicts.IsNewerAsync(remote, current.Commit, CancellationToken.None))
            {
                PackUpdate = null;
                PackPhase = PackPhaseKind.UpToDate;
                return;
            }
            dir = await _dicts.DownloadPackAsync(remote, CancellationToken.None);
            PackPhase = PackPhaseKind.Installing;
            DictReply r = await _dicts.InstallPackAsync(dir);
            DictPackStatus? status = r.Ok ? DictJson.Decode<DictPackStatus>(r.Json) : null;
            if (status == null)
            {
                AddonError = Failure(r, "更新白霜词库失败");
                return;
            }
            PackStatus = status;
            PackUpdate = null;
            WatchBuild();
        }
        catch (Exception ex) when (ex is HttpRequestException or IOException or InvalidDataException or TaskCanceledException)
        {
            AddonError = $"更新白霜词库失败：{ex.Message}";
        }
        finally
        {
            PackPhase = PackPhaseKind.Idle;
            if (dir != null) _ = Task.Run(() => DictService.TryDeleteDirectory(Path.GetDirectoryName(dir) ?? ""));
            await RefreshAsync();
        }
    }

    public async Task RefreshAsync()
    {
        DictReply r = await _dicts.ListAsync();
        DictListResult? list = r.Ok ? DictJson.Decode<DictListResult>(r.Json) : null;
        if (list == null)
        {
            Error = Failure(r, "读取词库状态失败");
            return;
        }
        // 核心按导入先后列出，界面上新导入的排前面（与 Mac 一致）
        _all = Enumerable.Reverse(list.Dicts).ToList();
        Build = list.Build;
        RebuildRows();
    }

    private void RebuildRows()
    {
        var addonIds = new HashSet<string>(_addons.Select(a => a.Id), StringComparer.Ordinal);
        bool building = IsBuilding;
        AddonRows = new ObservableCollection<AddonRowViewModel>(_addons.Select(a =>
            new AddonRowViewModel(this, a, _all.FirstOrDefault(d => d.Id == a.Id), _downloading.Contains(a.Id), building)));
        ImportedRows = new ObservableCollection<DictRowViewModel>(
            _all.Where(d => !addonIds.Contains(d.Id)).Select(d => new DictRowViewModel(this, d, building)));
    }

    /// <summary>打开：没下载过就先下载、校验，再按名录的权重规则导入；关掉只改启用状态，文件留着。</summary>
    public async Task SetAddonEnabledAsync(AddonRowViewModel row, bool on)
    {
        if (row.Installed != null)
        {
            await UpdateAsync(row.Installed, new Dictionary<string, object> { ["enabled"] = on });
            return;
        }
        DictAddon addon = row.Addon;
        if (!on || _downloading.Contains(addon.Id)) return;
        _downloading.Add(addon.Id);
        AddonError = "";
        RebuildRows();
        string? file = null;
        try
        {
            file = await _dicts.DownloadAddonAsync(addon, CancellationToken.None);
            DictReply p = await _dicts.PreviewAsync(file);
            DictPreview? preview = p.Ok ? DictJson.Decode<DictPreview>(p.Json) : null;
            if (preview == null)
            {
                AddonError = Failure(p, "无法读取下载的词库");
                return;
            }
            string opts = JsonSerializer.Serialize(new Dictionary<string, object>
            {
                ["id"] = addon.Id,
                ["name"] = addon.Title,
                ["enabled"] = true,
                ["mode"] = addon.Weight == "preserve" ? "source" : "supplement",
            });
            DictReply c = await _dicts.CommitAsync(preview.Token, opts);
            if (!c.Ok)
            {
                AddonError = Failure(c, "操作失败");
                return;
            }
            WatchBuild();
        }
        catch (Exception ex) when (ex is HttpRequestException or IOException or InvalidDataException or TaskCanceledException)
        {
            AddonError = $"下载{addon.Title}失败：{ex.Message}";
        }
        finally
        {
            _downloading.Remove(addon.Id);
            if (file != null) DictService.TryDeleteDirectory(Path.GetDirectoryName(file) ?? "");
            await RefreshAsync();
        }
    }

    /// <summary>导入词库：先弹文件选择框，选完在服务里解析（十几万条约两秒），成功后由页面弹导入窗口。</summary>
    public async Task<bool> PickAndPreviewAsync()
    {
        if (PickFile == null || IsParsing) return false;
        string? path = await PickFile();
        if (string.IsNullOrEmpty(path)) return false;
        IsParsing = true;
        Error = "";
        try
        {
            DictReply r = await _dicts.PreviewAsync(path);
            DictPreview? preview = r.Ok ? DictJson.Decode<DictPreview>(r.Json) : null;
            if (preview == null)
            {
                Error = Failure(r, "无法读取这个文件");
                return false;
            }
            PreviewFileName = Path.GetFileName(path);
            PreviewError = "";
            Preview = preview;
            return true;
        }
        finally
        {
            IsParsing = false;
        }
    }

    public void CancelPreview()
    {
        Preview = null;
        PreviewError = "";
    }

    /// <summary>将导入的条数：跳过待确认词条时只算已确定读音的，按推断读音导入时加上待确认的。</summary>
    public static int WillImport(DictCounts counts, string pending) =>
        pending == "include" ? counts.Certain + counts.LowConfidence : counts.Certain;

    /// <summary>
    /// 读音处理：skip 跳过待确认词条；include 按推断读音全部导入；review 先跳过，导入后打开校对。
    /// 成功返回导入的词库（review 时页面接着打开校对窗口），失败时 PreviewError 说明原因。
    /// </summary>
    public async Task<DictInfo?> CommitPreviewAsync(string name, string mode, string pending)
    {
        if (Preview == null) return null;
        string opts = JsonSerializer.Serialize(new Dictionary<string, object>
        {
            ["name"] = name.Trim(),
            ["mode"] = mode,
            ["enabled"] = true,
            ["pending"] = pending == "include" ? "include" : "skip",
        });
        DictReply r = await _dicts.CommitAsync(Preview.Token, opts);
        if (!r.Ok)
        {
            PreviewError = Failure(r, "操作失败");
            return null;
        }
        Preview = null;
        PreviewError = "";
        Error = "";
        string? id = null;
        try
        {
            using JsonDocument doc = JsonDocument.Parse(r.Json);
            if (doc.RootElement.TryGetProperty("dict", out JsonElement d) && d.TryGetProperty("id", out JsonElement i))
            {
                id = i.GetString();
            }
        }
        catch (JsonException)
        {
        }
        await RefreshAsync();
        WatchBuild();
        return _all.FirstOrDefault(d => d.Id == id);
    }

    // ---- 管理

    public Task UpdateAsync(DictInfo dict, Dictionary<string, object> changes) =>
        MutateAsync(() => _dicts.UpdateAsync(dict.Id, JsonSerializer.Serialize(changes)));

    public Task RenameAsync(DictInfo dict, string name) =>
        UpdateAsync(dict, new Dictionary<string, object> { ["name"] = name.Trim() });

    public Task DeleteAsync(DictInfo dict) =>
        UpdateAsync(dict, new Dictionary<string, object> { ["delete"] = true });

    /// <summary>修改类调用：成功后刷新列表并跟踪构建结果（服务在成功后已请求部署）。</summary>
    private async Task MutateAsync(Func<Task<DictReply>> call)
    {
        DictReply r = await call();
        if (!r.Ok)
        {
            Error = Failure(r, "操作失败");
            await RefreshAsync();
            return;
        }
        Error = "";
        await RefreshAsync();
        WatchBuild();
    }

    /// <summary>部署和验证在输入法服务里做，这边隔一秒读一次状态，最多三分钟。</summary>
    private void WatchBuild()
    {
        _pollCts?.Cancel();
        var cts = new CancellationTokenSource();
        _pollCts = cts;
        _ = PollBuildAsync(cts.Token);
    }

    private async Task PollBuildAsync(CancellationToken token)
    {
        for (int i = 0; i < 180; i++)
        {
            try
            {
                await Task.Delay(1000, token);
            }
            catch (TaskCanceledException)
            {
                return;
            }
            await RefreshAsync();
            if (Build?.State == "ok" || (Build?.State == "waiting" && Build?.Last == "failed")) return;
        }
    }

    // ---- 读音校对（导入后在词库列表里按需处理）

    public async Task StartReviewAsync(DictInfo dict)
    {
        Reviewing = dict;
        _reviewEdited = false;
        ReviewError = "";
        await LoadReviewAsync("", append: false);
    }

    public async Task LoadReviewAsync(string query, bool append)
    {
        if (Reviewing == null) return;
        int offset = append ? ReviewEntries.Count : 0;
        DictReply r = await _dicts.EntriesAsync(Reviewing.Id, "low", query.Trim(), offset, ReviewPage);
        DictEntriesResult? result = r.Ok ? DictJson.Decode<DictEntriesResult>(r.Json) : null;
        if (result == null)
        {
            ReviewError = Failure(r, "读取词条失败");
            return;
        }
        ReviewEntries = new ObservableCollection<DictEntry>(append ? ReviewEntries.Concat(result.Entries) : result.Entries);
        ReviewMatched = result.Matched;
        OnPropertyChanged(nameof(HasMoreReview));
    }

    /// <summary>修正一条待确认的读音（原样回车也算确认推断的读音）。返回是否成功；不成功时 ReviewError 说明原因。</summary>
    public async Task<bool> SetReadingAsync(DictEntry entry, string reading)
    {
        if (Reviewing == null) return false;
        string next = reading.Trim();
        if (next.Length == 0) return false;
        DictReply r = await _dicts.SetReadingAsync(Reviewing.Id, entry.Word, entry.Reading, next);
        if (!r.Ok)
        {
            ReviewError = Failure(r, "读音修改失败");
            return false;
        }
        ReviewError = "";
        _reviewEdited = true;
        var rest = ReviewEntries.Where(e => !(e.Word == entry.Word && e.Reading == entry.Reading)).ToList();
        ReviewEntries = new ObservableCollection<DictEntry>(rest);
        ReviewMatched = Math.Max(0, ReviewMatched - 1);
        OnPropertyChanged(nameof(HasMoreReview));
        return true;
    }

    /// <summary>关掉校对窗口：改过读音才合并一次并请输入法部署。</summary>
    public async Task FinishReviewAsync()
    {
        DictInfo? dict = Reviewing;
        Reviewing = null;
        ReviewEntries = new ObservableCollection<DictEntry>();
        ReviewMatched = 0;
        if (dict != null && _reviewEdited)
        {
            await UpdateAsync(dict, new Dictionary<string, object>());
        }
        else
        {
            await RefreshAsync();
        }
    }

    /// <summary>剩下的待确认词条全部按推断读音导入。</summary>
    public async Task AcceptAllPendingAsync()
    {
        DictInfo? dict = Reviewing;
        Reviewing = null;
        ReviewEntries = new ObservableCollection<DictEntry>();
        ReviewMatched = 0;
        if (dict != null) await UpdateAsync(dict, new Dictionary<string, object> { ["pending"] = "include" });
    }

    // ---- 已删除的用户词条（ime-199）

    private const int DeletedPageSize = 100;

    public List<DeletedWordEntry> DeletedWords { get; private set; } = new();
    public int DeletedTotal { get; private set; }
    public int DeletedAllTotal { get; private set; }
    public bool DeletedReadonly { get; private set; }
    public bool DeletedAnyReadonly { get; private set; }
    public string DeletedQuery { get; private set; } = "";
    public string DeletedError { get; private set; } = "";
    public string DeletedStatus { get; private set; } = "";
    public bool HasMoreDeleted => DeletedWords.Count < DeletedTotal;

    public async Task<bool> LoadDeletedWordsAsync(string query, bool append)
    {
        string q = query ?? "";
        int offset = append ? DeletedWords.Count : 0;
        if (!append)
        {
            DeletedQuery = q;
            DeletedError = "";
        }
        DictReply r = await _dicts.ListDeletedWordsAsync(q, offset, DeletedPageSize);
        if (!r.Ok)
        {
            DeletedError = Failure(r, "读取已删除词条失败");
            return false;
        }
        DeletedWordsListResult? page = DictJson.Decode<DeletedWordsListResult>(r.Json);
        if (page == null)
        {
            DeletedError = "读取已删除词条失败：返回数据格式异常";
            return false;
        }
        DeletedError = "";
        DeletedTotal = page.Total;
        DeletedAllTotal = page.AllTotal;
        DeletedReadonly = page.Readonly;
        DeletedAnyReadonly = page.AnyReadonly || page.Readonly;
        if (append)
        {
            var next = new List<DeletedWordEntry>(DeletedWords);
            next.AddRange(page.Entries);
            DeletedWords = next;
        }
        else
        {
            DeletedWords = page.Entries;
        }
        return true;
    }

    /// <summary>逐条恢复已删除词条，成功后保留当前搜索词重查列表。</summary>
    public async Task<bool> RestoreDeletedWordAsync(DeletedWordEntry entry)
    {
        DeletedError = "";
        DeletedStatus = "";
        string rawCode = string.IsNullOrEmpty(entry.RawCode) ? entry.Code : entry.RawCode;
        DictReply r = await _dicts.RestoreDeletedWordAsync(entry.Dict, rawCode, entry.Text);
        DeletedWordRestoreResult? res = DictJson.Decode<DeletedWordRestoreResult>(r.Json);
        if (!r.Ok || res is not { Restored: true })
        {
            if (res?.Readonly == true)
            {
                DeletedAnyReadonly = true;
            }
            DeletedError = res?.Error is { Length: > 0 } msg ? msg : Failure(r, "恢复词条失败");
            return false;
        }

        DeletedStatus = res.AlreadyRestored
            ? $"“{entry.Text}”已处于恢复状态。"
            : $"已恢复“{entry.Text}”（{entry.Code}）。";
        await LoadDeletedWordsAsync(DeletedQuery, append: false);
        return true;
    }

    // ---- 文案

    private static string Failure(DictReply r, string fallback)
    {
        if (r.Status == 0)
        {
            // 控制通道本身失败（服务没运行、超时）
            return $"{fallback}：没有连上输入法服务，确认服务在运行后再试";
        }
        if (r.Error is { Length: > 0 } code) return Describe(code) ?? code;
        return $"{fallback}（错误码 {r.Status}）";
    }

    /// <summary>核心返回的原因代码转成界面文字（与 Mac DictStore.describe 同一张表）。</summary>
    public static string? Describe(string code) => code switch
    {
        "" => null,
        "file_too_large" => "文件太大",
        "too_many_entries" => "词条太多",
        "no_entries" => "文件里没有找到词条",
        "unsupported_encoding" => "文件编码无法识别，请存成 UTF-8",
        "unsupported_columns" => "这个 Rime 词库的列格式不支持",
        "yaml_without_body" => "Rime 词库缺少词条正文",
        "scel_truncated" or "scel_bad_header" or "scel_no_pinyin" => "搜狗词库文件已损坏或格式不对",
        "main_dict_missing" or "main_dict_empty" => "找不到 Suzu 内置词库",
        "invalid_reading" => "读音里有不认识的音节",
        "write_failed" => "写入用户目录失败",
        "table_missing" or "table_empty" or "table_unreadable" or "table_stale" or "table_bad_header" => "词库编译失败",
        "lookup_failed" => "编译后查不到词",
        "schema_failed" or "session_failed" => "输入方案加载失败",
        "maintenance_timeout" => "编译超时",
        "pack_content_mismatch" or "pack_missing_files" => "下载的词库包内容不完整或不对",
        "pack_not_bundled" => "这个词库包和内置主词库不是同一个",
        _ => code,
    };

    public static string SourceLabel(string source) => source switch
    {
        "file" => "原有读音",
        "word" => "内置词库",
        "user" => "手动修正",
        "none" => "无读音",
        _ => "自动推断",
    };

    public static string FormatLabel(string format) => format switch
    {
        "rime_yaml" => "Rime 词库",
        "scel" => "搜狗词库",
        "txt" => "文本词表",
        _ => format,
    };

    public static string Number(long n) => n.ToString("N0", CultureInfo.InvariantCulture);

    public static string Size(long bytes) => bytes >= 1024 * 1024
        ? $"{bytes / (1024.0 * 1024.0):0.0} MB"
        : $"{Math.Max(1, bytes / 1024)} KB";
}
