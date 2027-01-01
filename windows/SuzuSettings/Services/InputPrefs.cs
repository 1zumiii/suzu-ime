using System.Text.Json;
using System.Text.Json.Nodes;
using CommunityToolkit.Mvvm.ComponentModel;

namespace SuzuSettings.Services;

/// <summary>
/// 只在这台电脑上用的设置：停在英文时的两个辅助开关（默认都关闭）、候选窗大小和语音输入。
/// 存在本机 %LOCALAPPDATA%\Suzu\state\input_prefs.json，不同步，也不进主题、外观包和设置备份。
/// 改动就写。开关在下一次换输入框时读到，候选窗大小在下一次画候选窗时读到。
/// </summary>
public sealed class InputPrefs : ObservableObject
{
    private readonly string _path;
    private bool _focusHint, _idleRevert;
    private double _windowPercent = 100;
    private bool _voiceInput;
    private VoiceKey _voiceKey = VoiceKey.Standard;

    public InputPrefs(string? stateDir = null)
    {
        stateDir ??= Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Suzu", "state");
        _path = Path.Combine(stateDir, "input_prefs.json");
        try
        {
            if (File.Exists(_path) && JsonNode.Parse(File.ReadAllText(_path)) is JsonObject o)
            {
                _focusHint = IsTrue(o["englishFocusHint"]);
                _idleRevert = IsTrue(o["englishIdleRevert"]);
                if (o["windowScale"] is JsonValue v && v.TryGetValue(out double scale)) _windowPercent = Percent(scale * 100);
                _voiceInput = IsTrue(o["voiceInput"]);
                if (o["voiceKey"] is JsonValue k && k.TryGetValue(out int vk) && vk is > 0 and < 256)
                    _voiceKey = new VoiceKey(vk, o["voiceMods"] is JsonValue m && m.TryGetValue(out int mods) ? mods & 7 : 0);
            }
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or JsonException)
        {
            Models.ErrorLog.Write(nameof(InputPrefs), ex);   // 按关闭处理
        }
    }

    /// <summary>切框英文提示。</summary>
    public bool EnglishFocusHint
    {
        get => _focusHint;
        set { if (SetProperty(ref _focusHint, value)) Save(); }
    }

    /// <summary>英文闲置自动切回中文。</summary>
    public bool EnglishIdleRevert
    {
        get => _idleRevert;
        set { if (SetProperty(ref _idleRevert, value)) Save(); }
    }

    /// <summary>候选窗显示成主题原本大小的百分之几，70 到 150 的整数。数字框清空或填了无效的数时保持原值。</summary>
    public double WindowPercent
    {
        get => _windowPercent;
        set
        {
            double next = double.IsNaN(value) ? _windowPercent : Percent(value);
            if (SetProperty(ref _windowPercent, next)) Save();
            else if (!next.Equals(value)) OnPropertyChanged();   // 让输入框变回实际的值
        }
    }

    /// <summary>语音输入。</summary>
    public bool VoiceInput
    {
        get => _voiceInput;
        set { if (SetProperty(ref _voiceInput, value)) Save(); }
    }

    public VoiceKey VoiceKey
    {
        get => _voiceKey;
        set { if (SetProperty(ref _voiceKey, value)) Save(); }
    }

    private static double Percent(double value) => Math.Round(Math.Clamp(value, 70, 150));

    private static bool IsTrue(JsonNode? v) => v?.GetValueKind() == JsonValueKind.True;

    private void Save()
    {
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(_path)!);
            string next = _path + ".tmp";
            File.WriteAllText(next, new JsonObject
            {
                ["englishFocusHint"] = _focusHint,
                ["englishIdleRevert"] = _idleRevert,
                ["windowScale"] = _windowPercent / 100,
                ["voiceInput"] = _voiceInput,
                ["voiceKey"] = _voiceKey.Vk,
                ["voiceMods"] = _voiceKey.Mods,
            }.ToJsonString());
            File.Move(next, _path, overwrite: true);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            Models.ErrorLog.Write(nameof(InputPrefs), ex);
        }
    }
}
