using System.Text.Json;
using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>一次读到的设置字段说明与当前值。</summary>
public sealed record SettingsSnapshot(
    IReadOnlyList<SettingFieldMeta> Fields,
    IReadOnlyDictionary<string, JsonElement> Values);

/// <summary>
/// 设置的共享快照。“输入功能”“快捷键”“AI 与排序”三页用同一份：打开设置窗口时预取一次，
/// 切页时页面先显示快照，再在后台刷新。同一时刻只有一次读取在进行，几页同时要时共用它。
/// </summary>
public sealed class SettingsSnapshotStore
{
    private readonly ISettingsService _service;
    private Task<SettingsSnapshot?>? _inflight;

    public SettingsSnapshotStore(ISettingsService service) => _service = service;

    /// <summary>最近一次成功读到的快照；还没读成功过为 null。</summary>
    public SettingsSnapshot? Current { get; private set; }

    /// <summary>从服务读取最新快照。读取失败（服务未运行、没有返回字段）返回 null，<see cref="Current"/> 不变。</summary>
    public Task<SettingsSnapshot?> RefreshAsync()
    {
        if (_inflight is { IsCompleted: false }) return _inflight;
        _inflight = LoadAsync();
        return _inflight;
    }

    private async Task<SettingsSnapshot?> LoadAsync()
    {
        List<SettingFieldMeta> fields;
        Dictionary<string, JsonElement> values;
        try
        {
            (fields, values) = await _service.LoadSettingsAsync();
        }
        catch (Exception ex)
        {
            ErrorLog.Write(nameof(SettingsSnapshotStore), ex);
            return null;
        }
        if (fields.Count == 0) return null;
        Current = new SettingsSnapshot(fields, values);
        return Current;
    }

    /// <summary>保存成功后把新值写进快照，其他页面切过去时看到的就是新值。</summary>
    public void ApplySaved(IReadOnlyDictionary<string, object?> changes)
    {
        if (Current == null) return;
        var values = new Dictionary<string, JsonElement>(Current.Values);
        foreach (var kv in changes) values[kv.Key] = JsonSerializer.SerializeToElement(kv.Value);
        Current = Current with { Values = values };
    }
}
