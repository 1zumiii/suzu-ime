using System.IO;
using System.Text;
using System.Text.Json;
using CommunityToolkit.Mvvm.Input;
using SuzuSettings.Models;
using SuzuSettings.Services;

namespace SuzuSettings.ViewModels;

/// <summary>设置备份：导出、导入输入设置、快捷键、候选映射和外观（和 Mac、安卓的“导出设置”对应）。</summary>
public sealed partial class StatusViewModel
{
    /// <summary>选择导出位置，返回路径；取消时为 null。</summary>
    public Func<string, Task<string?>>? PickBackupSaveFile { get; init; }

    /// <summary>选择要导入的备份文件。</summary>
    public Func<Task<string?>>? PickBackupOpenFile { get; init; }

    /// <summary>导入前确认覆盖，由页面提供对话框。</summary>
    public Func<Task<bool>>? ConfirmImport { get; set; }

    /// <summary>用户目录；不设时取服务报告的目录。</summary>
    public Func<string>? UserDir { get; init; }

    private const string FuzzyPreferencePath = "llm_rerank/unified/fp";
    private const string FuzzyPairPrefix = "suzu_fuzzy/";

    private string ResolveUserDir()
    {
        if (UserDir != null) return UserDir();
        string? fromStatus = _status.CurrentStatus?.UserDir;
        if (!string.IsNullOrWhiteSpace(fromStatus)) return fromStatus;
        return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Suzu", "rime");
    }

    [RelayCommand]
    private async Task ExportSettingsAsync()
    {
        if (PickBackupSaveFile == null) return;
        string? path = await PickBackupSaveFile(SettingsBackup.SuggestedFileName);
        if (path == null) return;
        await BusyAsync(async () =>
        {
            try
            {
                var (fields, all) = await _service.LoadSettingsAsync();
                if (all.Count == 0) throw new IOException("读不到当前设置，请确认输入法服务正在运行");
                // 核心也返回别的平台才有的字段；只导出本机有、不跟设备走的（GPU 加速不导出）
                var shared = fields.Where(f => !f.Device).Select(f => f.Path).ToHashSet(StringComparer.Ordinal);
                var values = all.Where(kv => shared.Contains(kv.Key)).ToDictionary(kv => kv.Key, kv => kv.Value, StringComparer.Ordinal);
                AppearanceSettings? appearance = await _service.ReadAppearanceAsync();
                string json = SettingsBackup.Export(values, CandidateMappingStore.Load(ResolveUserDir()), appearance);
                await File.WriteAllTextAsync(path, json, new UTF8Encoding(false));
                Feedback.Show(FeedbackSeverity.Success, "已导出设置", Path.GetFileName(path));
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or InvalidDataException)
            {
                Feedback.Show(FeedbackSeverity.Error, "无法导出设置", ex.Message);
            }
        });
    }

    [RelayCommand]
    private async Task ImportSettingsAsync()
    {
        if (PickBackupOpenFile == null) return;
        string? path = await PickBackupOpenFile();
        if (path == null) return;
        SettingsBackupContents contents;
        try
        {
            if (new FileInfo(path).Length > SettingsBackup.MaxBytes) throw new InvalidDataException("备份文件过大");
            contents = SettingsBackup.Read(await File.ReadAllTextAsync(path, Encoding.UTF8));
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or InvalidDataException)
        {
            Feedback.Show(FeedbackSeverity.Error, "无法读取这份 Suzu 设置备份", ex.Message);
            return;
        }
        if (ConfirmImport != null && !await ConfirmImport()) return;
        await BusyAsync(() => ApplyBackupAsync(contents));
    }

    /// <summary>覆盖本机对应的设置。不认识或超出范围的设置项只跳过这一项（跨版本改了取值范围时）。</summary>
    public async Task ApplyBackupAsync(SettingsBackupContents contents)
    {
        var (fields, before) = await _service.LoadSettingsAsync();
        if (fields.Count == 0)
        {
            Feedback.Show(FeedbackSeverity.Error, "无法导入设置", "读不到设置项，请确认输入法服务正在运行");
            return;
        }
        var known = fields.Where(f => !f.Device).Select(f => f.Path).ToHashSet(StringComparer.Ordinal);
        var changes = contents.Settings.Where(kv => known.Contains(kv.Key))
            .ToDictionary(kv => kv.Key, kv => (object?)kv.Value, StringComparer.Ordinal);
        int skipped = contents.Settings.Count - changes.Count;
        if (changes.Count > 0)
        {
            SaveResult r = await _service.SaveSettingsAsync(changes);
            if (!r.Ok)
            {
                var rejected = changes.Keys.Where(r.FieldErrors.ContainsKey).ToList();
                if (rejected.Count == 0)
                {
                    Feedback.Show(FeedbackSeverity.Error, "无法导入设置", r.ErrorMessage ?? "未知错误");
                    return;
                }
                rejected.ForEach(k => changes.Remove(k));
                skipped += rejected.Count;
                if (changes.Count > 0)
                {
                    r = await _service.SaveSettingsAsync(changes);
                    if (!r.Ok)
                    {
                        Feedback.Show(FeedbackSeverity.Error, "无法导入设置", r.ErrorMessage ?? "未知错误");
                        return;
                    }
                }
            }
        }

        var problems = new List<string>();
        if (contents.Mapping != null)
        {
            try { CandidateMappingStore.Save(ResolveUserDir(), contents.Mapping); }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or ArgumentException)
            {
                problems.Add("候选映射没能写入：" + ex.Message);
            }
        }
        if (contents.Appearance != null)
        {
            var (ok, error) = await _service.SaveAppearanceAsync(contents.Appearance);
            if (!ok) problems.Add("外观没能写入：" + (error ?? "未知错误"));
        }

        // 模糊音拼写规则只在“AI 模糊音增强”打开时生效，规则变了要重新部署
        var after = new Dictionary<string, JsonElement>(before, StringComparer.Ordinal);
        foreach (var (k, v) in changes) after[k] = (JsonElement)v!;
        if (FuzzyRules(before, fields) != FuzzyRules(after, fields)) await _service.TriggerDeployAsync();

        var detail = new List<string>();
        if (skipped > 0) detail.Add($"{skipped} 项本版本不支持，已跳过");
        if (contents.Appearance == null && contents.Platform is { Length: > 0 } p && p != SettingsBackup.Platform)
            detail.Add("外观来自其他平台，未导入");
        detail.AddRange(problems);
        Feedback.Show(problems.Count > 0 ? FeedbackSeverity.Warning : FeedbackSeverity.Success,
            "已导入设置", string.Join("；", detail));
    }

    private static string FuzzyRules(IReadOnlyDictionary<string, JsonElement> values, IReadOnlyList<SettingFieldMeta> fields)
    {
        bool On(string key) =>
            values.TryGetValue(key, out var v)
                ? v.ValueKind == JsonValueKind.True || (v.ValueKind == JsonValueKind.Number && v.GetDouble() != 0)
                : fields.FirstOrDefault(f => f.Path == key)?.Default > 0;
        if (!On(FuzzyPreferencePath)) return "";
        return string.Join(",", fields.Where(f => f.Path.StartsWith(FuzzyPairPrefix, StringComparison.Ordinal) && On(f.Path))
            .Select(f => f.Path).OrderBy(k => k, StringComparer.Ordinal));
    }
}
