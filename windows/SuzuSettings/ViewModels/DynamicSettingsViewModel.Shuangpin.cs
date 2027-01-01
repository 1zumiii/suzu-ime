using CommunityToolkit.Mvvm.ComponentModel;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>
/// “输入方式”卡片的功能部分，照 Mac ShuangpinRow：两级下拉框，先选全拼、双拼或形码，后两种再选方案。
/// 背后是两个字段：suzu_shuangpin/scheme（下标）与 suzu_table/scheme（方案标识），后者不单独成卡；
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

    /// <summary>本页的双拼方案字段；不在本页时为 null。</summary>
    public ChoiceFieldViewModel? ShuangpinField =>
        Fields.OfType<ChoiceFieldViewModel>().FirstOrDefault(f => f.Path == ShuangpinState.SchemePath);

    /// <summary>形码方案字段；没有装形码方案时为 null。</summary>
    public ChoiceFieldViewModel? CodeField =>
        Fields.OfType<ChoiceFieldViewModel>().FirstOrDefault(f => f.Path == ShuangpinState.CodeSchemePath);

    private int _lastCode = 1;

    public InputMode Mode => CodeField is { SelectedIndex: > 0 } ? InputMode.Code : ShuangpinField is { SelectedIndex: > 0 } ? InputMode.Shuangpin : InputMode.FullPinyin;

    /// <summary>第二级下拉框的选项与选中的那一项；全拼时为空与 -1。</summary>
    public IReadOnlyList<string> ModeSchemes => Mode switch
    {
        InputMode.Code => CodeSchemes,
        InputMode.Shuangpin => ShuangpinSchemes,
        _ => Array.Empty<string>(),
    };
    public int ModeSchemeIndex => (Mode == InputMode.Code ? CodeField : ShuangpinField) is { } f ? CurrentScheme(f) - 1 : -1;

    public IReadOnlyList<string> CodeSchemes => CodeField?.Options.Skip(1).ToList() ?? new List<string>();

    /// <summary>第一级下拉框改了：恢复这种方式上次用的方案。选形码时双拼方案不动。</summary>
    public void SetMode(InputMode mode)
    {
        if (mode == Mode || (mode == InputMode.Code && CodeField == null)) return;
        if (CodeField is { } code)
        {
            if (code.SelectedIndex > 0) _lastCode = code.SelectedIndex;
            code.SelectedIndex = mode == InputMode.Code ? Math.Min(_lastCode, code.Options.Count - 1) : 0;
        }
        if (mode != InputMode.Code) SetPinyin(mode == InputMode.Shuangpin);
    }

    /// <summary>第二级下拉框改了。</summary>
    public void SetModeScheme(int index)
    {
        if (Mode == InputMode.Shuangpin) SetShuangpinScheme(index);
        else if (Mode == InputMode.Code && CodeField is { } code && index >= 0 && index + 1 < code.Options.Count) code.SelectedIndex = index + 1;
    }

    /// <summary>当前生效的方案下标；不知道时（服务未连接、核心还没就绪）为 null。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(ShuangpinPending), nameof(ShuangpinHint))]
    private int? _shuangpinCompiled;

    /// <summary>当前生效的形码方案，空为没有；不知道时为 null。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(ShuangpinPending), nameof(ShuangpinHint))]
    private string? _codeCompiled;

    /// <summary>配置文件有误，新的设置没能换上。</summary>
    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(ShuangpinHint))]
    private bool _shuangpinRejected;

    /// <summary>设置值与生效的方案不一致，输入法还没换上。</summary>
    public bool ShuangpinPending => (ShuangpinField is { } f && ShuangpinCompiled is int c && c != CurrentScheme(f)) ||
        (CodeField is { } code && CodeCompiled is { } now && code.TryCollect(out object? want) && !now.Equals(want));

    /// <summary>没换上时的提示；已生效时为空。</summary>
    public string ShuangpinHint => !ShuangpinPending ? "" : ShuangpinRejected ? "配置有误，没有换上" : "正在切换方案…";

    public bool IsShuangpin => Mode == InputMode.Shuangpin;

    /// <summary>各双拼方案，下标 0 对应设置值 1。</summary>
    public IReadOnlyList<string> ShuangpinSchemes => ShuangpinField?.Options.Skip(1).ToList() ?? new List<string>();

    private static int CurrentScheme(ChoiceFieldViewModel f) => Math.Max(0, f.SelectedIndex);

    public void SetPinyinMode(bool shuangpin) => SetMode(shuangpin ? InputMode.Shuangpin : InputMode.FullPinyin);

    private void SetPinyin(bool shuangpin)
    {
        if (ShuangpinField is not { } f) return;
        int current = CurrentScheme(f);
        if (!shuangpin && current > 0) _shuangpinMemory.LastScheme = current;   // 值可能来自备份恢复或其他设备同步，不一定经过这里
        int next = ShuangpinState.SchemeForMode(shuangpin, _shuangpinMemory.LastScheme, f.Options.Count);
        if (next != current) f.SelectedIndex = next;
    }

    /// <summary>index 是 <see cref="ShuangpinSchemes"/> 里的下标。</summary>
    public void SetShuangpinScheme(int index)
    {
        if (ShuangpinField is not { } f || index < 0 || index + 1 >= f.Options.Count) return;
        f.SelectedIndex = index + 1;
    }

    private void OnSchemeChanged()
    {
        if (ShuangpinField is { } f && CurrentScheme(f) > 0) _shuangpinMemory.LastScheme = CurrentScheme(f);
        NotifyShuangpin();
        RestartShuangpinWatch();
    }

    private void NotifyShuangpin()
    {
        OnPropertyChanged(nameof(ShuangpinPending));
        OnPropertyChanged(nameof(ShuangpinHint));
        OnPropertyChanged(nameof(IsShuangpin));
        OnPropertyChanged(nameof(ShuangpinSchemes));
        OnPropertyChanged(nameof(Mode));
        OnPropertyChanged(nameof(ModeSchemes));
        OnPropertyChanged(nameof(ModeSchemeIndex));
        UpdateSchemeCards();
    }

    /// <summary>
    /// 只对某一种方式有用的卡片，选了它才显示；不显示的从 DisplayFields 移除，以免 ItemsControl 留出 8px 空隙。
    /// 形码方案在第二级下拉框里选，不单独成卡。
    /// </summary>
    private void UpdateSchemeCards(bool rebuild = true)
    {
        if (ShuangpinField is { } card) card.HelpOverride = Mode == InputMode.Code ? CodeField!.CurrentHelp : null;
        bool changed = false;
        foreach (SettingFieldViewModel f in Fields)
        {
            bool? shown = f.Path switch
            {
                ShuangpinRawPreeditPath => Mode == InputMode.Shuangpin,
                ShuangpinState.CodeSchemePath => ShuangpinField == null,
                _ when f.Path.StartsWith(ShuangpinState.CodePrefix, StringComparison.Ordinal) => Mode == InputMode.Code,
                _ => null,
            };
            if (shown is not { } show || f.IsShown == show) continue;
            f.IsShown = show;
            changed = true;
        }
        if (!changed || !rebuild) return;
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
                CodeCompiled = known ? info!.ActiveCodeScheme : null;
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
