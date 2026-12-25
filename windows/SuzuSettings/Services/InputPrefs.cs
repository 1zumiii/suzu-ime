using System.Text.Json;
using System.Text.Json.Nodes;
using CommunityToolkit.Mvvm.ComponentModel;

namespace SuzuSettings.Services;

/// <summary>
/// 停在英文时的两个辅助开关，默认都关闭。存在本机 %LOCALAPPDATA%\Suzu\state\input_prefs.json，不同步。
/// 拨动就写，输入法服务在下一次换输入框时读到。
/// </summary>
public sealed class InputPrefs : ObservableObject
{
    private readonly string _path;
    private bool _focusHint, _idleRevert;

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

    private static bool IsTrue(JsonNode? v) => v?.GetValueKind() == JsonValueKind.True;

    private void Save()
    {
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(_path)!);
            string next = _path + ".tmp";
            File.WriteAllText(next, new JsonObject { ["englishFocusHint"] = _focusHint, ["englishIdleRevert"] = _idleRevert }.ToJsonString());
            File.Move(next, _path, overwrite: true);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            Models.ErrorLog.Write(nameof(InputPrefs), ex);
        }
    }
}
