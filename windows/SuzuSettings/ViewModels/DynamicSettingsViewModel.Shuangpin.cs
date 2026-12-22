using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>
/// “拼音方式”字段（suzu_shuangpin/scheme）的功能部分，照 Mac ShuangpinRow：
/// 界面可做成两级下拉框（全拼或双拼，选了双拼再选方案），设置值仍是一个下标；
/// 保存后输入法在后台换上新的拼写规则，还没换好时 <see cref="ShuangpinHint"/> 有文字。
/// 生效的方案和配置状态都问服务端（status.get 的 active_shuangpin、deploy_state）；不一致时每隔一会儿问一次，一致后停止。
/// </summary>
public sealed partial class DynamicSettingsViewModel
{
    private readonly ShuangpinMemory _shuangpinMemory;
    private CancellationToken _activation;
    private CancellationTokenSource? _shuangpinWatch;

    /// <summary>两次询问的间隔（测试改小）。</summary>
    public TimeSpan ShuangpinPollInterval { get; set; } = TimeSpan.FromMilliseconds(500);

    /// <summary>本页的“拼音方式”字段；不在本页时为 null。</summary>
    public ChoiceFieldViewModel? ShuangpinField =>
        Fields.OfType<ChoiceFieldViewModel>().FirstOrDefault(f => f.Path == ShuangpinState.SchemePath);

    /// <summary>当前生效的方案下标；不知道时（服务未连接、核心还没就绪）为 null。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(ShuangpinPending), nameof(ShuangpinHint))]
    private int? _shuangpinCompiled;

    /// <summary>配置文件有误，新的设置没能换上。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(ShuangpinHint))]
    private bool _shuangpinRejected;

    /// <summary>设置值与生效的方案不一致，输入法还没换上。</summary>
    public bool ShuangpinPending => ShuangpinField is { } f && ShuangpinCompiled is int c && c != CurrentScheme(f);

    /// <summary>没换上时的提示；已生效时为空。</summary>
    public string ShuangpinHint => !ShuangpinPending ? "" : ShuangpinRejected ? "配置有误，没有换上" : "正在切换方案…";

    /// <summary>第一级下拉框：false 全拼，true 双拼。</summary>
    public bool IsShuangpin => ShuangpinField is { } f && CurrentScheme(f) > 0;

    /// <summary>第二级下拉框的选项（各双拼方案，下标 0 对应设置值 1）。</summary>
    public IReadOnlyList<string> ShuangpinSchemes => ShuangpinField?.Options.Skip(1).ToList() ?? new List<string>();

    private static int CurrentScheme(ChoiceFieldViewModel f) => Math.Max(0, f.SelectedIndex);

    /// <summary>第一级下拉框改了：切到双拼时恢复上次用过的方案。</summary>
    public void SetPinyinMode(bool shuangpin)
    {
        if (ShuangpinField is not { } f) return;
        int current = CurrentScheme(f);
        if (!shuangpin && current > 0) _shuangpinMemory.LastScheme = current;   // 值可能来自备份恢复或其他设备同步，不一定经过这里
        int next = ShuangpinState.SchemeForMode(shuangpin, _shuangpinMemory.LastScheme, f.Options.Count);
        if (next != current) f.SelectedIndex = next;
    }

    /// <summary>第二级下拉框改了：index 是 <see cref="ShuangpinSchemes"/> 里的下标。</summary>
    public void SetShuangpinScheme(int index)
    {
        if (ShuangpinField is not { } f || index < 0 || index + 1 >= f.Options.Count) return;
        f.SelectedIndex = index + 1;
    }

    private void OnShuangpinChanged(ChoiceFieldViewModel f)
    {
        if (CurrentScheme(f) > 0) _shuangpinMemory.LastScheme = CurrentScheme(f);
        NotifyShuangpin();
        RestartShuangpinWatch();
    }

    private void NotifyShuangpin()
    {
        OnPropertyChanged(nameof(ShuangpinPending));
        OnPropertyChanged(nameof(ShuangpinHint));
        OnPropertyChanged(nameof(IsShuangpin));
        OnPropertyChanged(nameof(ShuangpinSchemes));
        UpdateRawPreeditShown();
    }

    /// <summary>“双拼显示按键字母”只对双拼有用：选了双拼方案才显示这张卡片，并从 DisplayFields 移除以免 ItemsControl 留出 8px 空隙。</summary>
    private void UpdateRawPreeditShown(bool rebuild = true)
    {
        if (Fields.FirstOrDefault(f => f.Path == ShuangpinRawPreeditPath) is not { } raw) return;
        bool shown = IsShuangpin;
        if (raw.IsShown == shown) return;
        raw.IsShown = shown;
        if (!rebuild) return;
        DisplayFields = BuildDisplayFields(Fields);
        OnPropertyChanged(nameof(DisplayFields));
    }

    /// <summary>重读一次生效的方案；不一致时每隔 <see cref="ShuangpinPollInterval"/> 再读，一致或离开本页后停止。</summary>
    private void RestartShuangpinWatch()
    {
        _shuangpinWatch?.Cancel();
        _shuangpinWatch?.Dispose();
        _shuangpinWatch = null;
        if (ShuangpinField == null) return;
        var cts = CancellationTokenSource.CreateLinkedTokenSource(_activation);
        _shuangpinWatch = cts;
        ShuangpinWatch = WatchAsync(cts.Token);
    }

    /// <summary>最近一次启动的轮询（测试用来等待它结束）。</summary>
    public Task ShuangpinWatch { get; private set; } = Task.CompletedTask;

    private async Task WatchAsync(CancellationToken ct)
    {
        try
        {
            while (!ct.IsCancellationRequested)
            {
                var (status, info) = await _service.GetStatusAsync();
                ct.ThrowIfCancellationRequested();
                bool known = status == ControlStatus.Ok && info is { ActiveShuangpin: >= 0 };
                ShuangpinRejected = known && info!.DeployState == 2;
                ShuangpinCompiled = known ? info!.ActiveShuangpin : null;
                NotifyShuangpin();
                if (!ShuangpinPending) return;
                await Task.Delay(ShuangpinPollInterval, ct);
            }
        }
        catch (OperationCanceledException)
        {
        }
    }
}
