using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>
/// “拼音方式”字段（suzu_shuangpin/scheme）的功能部分，照 Mac ShuangpinRow：
/// 界面可做成两级下拉框（全拼或双拼，选了双拼再选方案），设置值仍是一个下标；
/// 设置与已部署的方案不一致时 <see cref="ShuangpinPending"/> 为 true，界面提示“重新部署后生效”并给“立即部署”按钮。
/// 部署由输入法服务完成，不一致时每 2 秒重读一次编译结果，一致后停止。
/// 与 Mac 相同，切换方案不自动部署（模糊音音对变化时才自动部署）。
/// </summary>
public sealed partial class DynamicSettingsViewModel
{
    private readonly ShuangpinMemory _shuangpinMemory;
    private CancellationToken _activation;
    private CancellationTokenSource? _shuangpinWatch;

    /// <summary>两次读取已部署方案的间隔（测试改小）。</summary>
    public TimeSpan ShuangpinPollInterval { get; set; } = TimeSpan.FromSeconds(2);

    /// <summary>本页的“拼音方式”字段；不在本页时为 null。</summary>
    public ChoiceFieldViewModel? ShuangpinField =>
        Fields.OfType<ChoiceFieldViewModel>().FirstOrDefault(f => f.Path == ShuangpinState.SchemePath);

    /// <summary>已部署的方案下标；读不到已部署的方案时为 null（不提示）。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(ShuangpinPending))]
    private int? _shuangpinCompiled;

    /// <summary>点过“立即部署”、还没部署完：提示改为“正在重新部署…”，按钮隐藏。</summary>
    [ObservableProperty]
    private bool _shuangpinDeployRequested;

    /// <summary>设置值与已部署的方案不一致，需要重新部署才生效。</summary>
    public bool ShuangpinPending => ShuangpinField is { } f && ShuangpinCompiled is int c && c != CurrentScheme(f);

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

    /// <summary>“立即部署”。</summary>
    public async Task DeployShuangpinAsync()
    {
        ShuangpinDeployRequested = true;
        var (ok, error) = await _service.TriggerDeployAsync();
        if (!ok)
        {
            ShuangpinDeployRequested = false;
            Feedback.Show(FeedbackSeverity.Error, "没有重新部署", error ?? "输入法服务没有响应。");
            return;
        }
        RestartShuangpinWatch();
    }

    private void OnShuangpinChanged(ChoiceFieldViewModel f)
    {
        if (CurrentScheme(f) > 0) _shuangpinMemory.LastScheme = CurrentScheme(f);
        ShuangpinDeployRequested = false;
        NotifyShuangpin();
        RestartShuangpinWatch();
    }

    private void NotifyShuangpin()
    {
        OnPropertyChanged(nameof(ShuangpinPending));
        OnPropertyChanged(nameof(IsShuangpin));
        OnPropertyChanged(nameof(ShuangpinSchemes));
        UpdateRawPreeditShown();
    }

    /// <summary>“双拼显示按键字母”只对双拼有用：选了双拼方案才显示这张卡片。</summary>
    private void UpdateRawPreeditShown()
    {
        if (Fields.FirstOrDefault(f => f.Path == ShuangpinRawPreeditPath) is { } raw) raw.IsShown = IsShuangpin;
    }

    /// <summary>重读一次已部署的方案；不一致时每隔 <see cref="ShuangpinPollInterval"/> 再读，一致或离开本页后停止。</summary>
    private void RestartShuangpinWatch()
    {
        _shuangpinWatch?.Cancel();
        _shuangpinWatch?.Dispose();
        _shuangpinWatch = null;
        if (ShuangpinField == null || _status.CurrentStatus?.UserDir is not { Length: > 0 } userDir) return;
        var cts = CancellationTokenSource.CreateLinkedTokenSource(_activation);
        _shuangpinWatch = cts;
        ShuangpinWatch = WatchAsync(userDir, cts.Token);
    }

    /// <summary>最近一次启动的轮询（测试用来等待它结束）。</summary>
    public Task ShuangpinWatch { get; private set; } = Task.CompletedTask;

    private async Task WatchAsync(string userDir, CancellationToken ct)
    {
        try
        {
            while (!ct.IsCancellationRequested)
            {
                ShuangpinCompiled = await Task.Run(() => ShuangpinState.ReadCompiled(userDir), ct);
                NotifyShuangpin();
                if (!ShuangpinPending)
                {
                    ShuangpinDeployRequested = false;
                    return;
                }
                await Task.Delay(ShuangpinPollInterval, ct);
            }
        }
        catch (OperationCanceledException)
        {
        }
    }
}
