using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>语音输入“千言万语”：开关、快捷键和模型。模型在打开时下载。</summary>
public sealed partial class VoiceViewModel : ObservableObject
{
    private readonly InputPrefs _prefs;
    private readonly IModelDownloadService _downloader;
    private readonly string _dataDir;
    private string _userDir = "";
    private PleromaModel? _language;
    private string _libraryDir = "";
    private CancellationTokenSource? _cts;

    public VoiceViewModel(InputPrefs prefs, IModelDownloadService downloader, bool available, string? dataDir = null)
    {
        _prefs = prefs;
        _downloader = downloader;
        Available = available;
        _dataDir = dataDir ?? VoiceModels.DataDir;
    }

    /// <summary>这个安装包里带了语音进程。</summary>
    public bool Available { get; }

    /// <summary>纠错用的 PG200 装好以后（下载、删除），让模型页重读列表。</summary>
    public Func<Task>? LanguageInstalled { get; set; }

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(Detail), nameof(ShowDownload), nameof(DownloadText))]
    private bool _isReady;

    [ObservableProperty]
    private bool _hasFiles;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(ShowDownload), nameof(HasError))]
    private bool _isDownloading;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(Percent), nameof(PercentText))]
    private double _progress;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasError))]
    private string _error = "";

    public double Percent => Progress * 100;
    public string PercentText => $"{(int)Math.Floor(Percent)}%";
    public bool HasError => Error.Length > 0 && !IsDownloading;
    public bool ShowDownload => Enabled && !IsReady && !IsDownloading;
    public bool CanRemove => !Enabled && !IsDownloading;

    public bool Enabled
    {
        get => _prefs.VoiceInput;
        set
        {
            if (_prefs.VoiceInput == value) return;
            _prefs.VoiceInput = value;
            OnPropertyChanged();
            OnPropertyChanged(nameof(Detail));
            OnPropertyChanged(nameof(ShowDownload));
            OnPropertyChanged(nameof(CanRemove));
            if (value) _ = DownloadAsync();
            else _cts?.Cancel();
        }
    }

    public string Detail => "按住快捷键即可进行语音输入，所有语音均在本地识别。" +
        (Enabled || IsReady ? "" : $"首次使用需下载 {SizeText} 的模型。");

    public string DownloadText => $"下载（{SizeText}）";

    private string SizeText
    {
        get
        {
            long bytes = VoiceModels.HasSpeech(_dataDir) ? 0 : VoiceModels.PackageBytes;
            if (_language != null && !VoiceModels.HasLanguageModel(_dataDir, _userDir))
                bytes += _language.SizeBytes + _language.VocabSizeBytes;
            return $"{bytes / 1_000_000.0:0.0} MB";
        }
    }

    /// <summary>language 是名录里的 PG200，缺它时一起下载到模型库。</summary>
    public void Refresh(string userDir, PleromaModel? language, string libraryDir)
    {
        (_userDir, _language, _libraryDir) = (userDir, language, libraryDir);
        RefreshFiles();
    }

    private void RefreshFiles()
    {
        IsReady = VoiceModels.HasSpeech(_dataDir) && VoiceModels.HasLanguageModel(_dataDir, _userDir);
        HasFiles = Directory.Exists(Path.Combine(_dataDir, "voice"));
        OnPropertyChanged(nameof(Detail));
        OnPropertyChanged(nameof(DownloadText));
    }

    [RelayCommand]
    private async Task DownloadAsync()
    {
        RefreshFiles();
        if (IsReady || _cts != null) return;
        using var cts = new CancellationTokenSource();
        _cts = cts;
        (Error, Progress, IsDownloading) = ("", 0, true);
        try
        {
            bool speech = !VoiceModels.HasSpeech(_dataDir), language = !VoiceModels.HasLanguageModel(_dataDir, _userDir);
            if (language && (_language == null || _libraryDir.Length == 0)) throw new InvalidOperationException("没有读到模型列表");
            double first = speech ? VoiceModels.PackageBytes : 0;
            double total = first + (language ? _language!.SizeBytes + _language.VocabSizeBytes : 0);
            if (speech)
            {
                var progress = new ThrottledProgress(p => Progress = p * first / total);
                await Task.Run(() => VoiceModels.InstallAsync(_downloader, _dataDir, progress, cts.Token));
            }
            if (language)
            {
                var progress = new ThrottledProgress(p => Progress = (first + p * (total - first)) / total);
                await Task.Run(() => PleromaDownloads.InstallAsync(_downloader, _language!, _libraryDir, progress, cts.Token));
                if (LanguageInstalled != null) await LanguageInstalled();
            }
        }
        catch (OperationCanceledException)
        {
            if (!cts.IsCancellationRequested) Error = "没下载成：连接超时";
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or InvalidOperationException or HttpRequestException)
        {
            ErrorLog.Write(nameof(VoiceViewModel), ex);
            Error = $"没下载成：{ErrorLog.FirstLine(ex.Message)}";
        }
        finally
        {
            _cts = null;
            IsDownloading = false;
            RefreshFiles();
            OnPropertyChanged(nameof(CanRemove));
        }
        // 下载途中关掉又打开：取消完了接着下
        if (cts.IsCancellationRequested && Enabled) await DownloadAsync();
    }

    [RelayCommand]
    private void Remove()
    {
        if (!CanRemove) return;
        try
        {
            VoiceModels.Remove(_dataDir);
            Error = "";
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            Error = "语音模型还在使用，请过一两分钟再删除。";   // 识别进程闲置 90 秒后退出
        }
        RefreshFiles();
    }

    // ---- 快捷键 ----

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(KeyText), nameof(HasKeyHint))]
    private bool _isRecording;

    [ObservableProperty]
    [NotifyPropertyChangedFor(nameof(HasKeyHint))]
    private string _keyHint = "";

    private int _lone;

    public string KeyText => IsRecording ? "按下快捷键…" : _prefs.VoiceKey.Label;
    public bool HasKeyHint => IsRecording && KeyHint.Length > 0;
    public bool CanResetKey => _prefs.VoiceKey != VoiceKey.Standard;

    public void ToggleRecording()
    {
        _lone = 0;
        KeyHint = "可以用单独的 Ctrl 或 Shift、F 键，或带 Ctrl、Alt 的组合键。";
        IsRecording = !IsRecording;
    }

    public void ResetKey() => SetKey(VoiceKey.Standard);

    /// <summary>录制时的按键，修饰键分左右。返回 true 表示已处理。</summary>
    public bool HandleKey(int vk, bool ctrl, bool alt, bool shift, bool win)
    {
        if (!IsRecording) return false;
        if (RimeKeyNames.IsModifier(vk))
        {
            string? name = RimeKeyNames.ModifierName(vk);
            bool others = win || (ctrl && name != "Control") || (alt && name != "Alt") || (shift && name != "Shift");
            _lone = others ? 0 : vk;
            return true;
        }
        _lone = 0;
        if (vk == RimeKeyNames.Escape && !ctrl && !alt && !shift)
        {
            IsRecording = false;
            return true;
        }
        // 单独的字母要用来打字，Win 组合归系统
        bool usable = vk is >= 0x70 and <= 0x7B || ctrl || alt;
        if (!usable || win || RimeKeyNames.FromKey(vk, ctrl, alt, shift) == null)
        {
            KeyHint = "请按单独的 Ctrl 或 Shift、F 键，或带 Ctrl、Alt 的组合键。";
            return true;
        }
        SetKey(new VoiceKey(vk, (alt ? VoiceKey.Alt : 0) | (ctrl ? VoiceKey.Control : 0) | (shift ? VoiceKey.Shift : 0)));
        return true;
    }

    public bool HandleKeyUp(int vk)
    {
        if (!IsRecording || !RimeKeyNames.IsModifier(vk)) return false;
        bool alone = vk == _lone;
        _lone = 0;
        if (!alone) return true;
        if (vk is >= 0xA0 and <= 0xA3) SetKey(new VoiceKey(vk));
        else if (vk is 0xA4 or 0xA5) KeyHint = "单独按 Alt 会打开应用的菜单，请改用 Ctrl、Shift 或组合键。";
        return true;
    }

    private void SetKey(VoiceKey key)
    {
        IsRecording = false;
        _prefs.VoiceKey = key;
        OnPropertyChanged(nameof(KeyText));
        OnPropertyChanged(nameof(CanResetKey));
    }
}
