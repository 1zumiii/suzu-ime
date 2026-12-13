using System.IO;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using SuzuSettings.Models;

namespace SuzuSettings.Services;

/// <summary>读出的设置备份。外观只在同一平台之间导入（Mac 与 Windows 的外观字段不同）。</summary>
public sealed record SettingsBackupContents(
    Dictionary<string, JsonElement> Settings,
    List<CandidateMapping>? Mapping,
    AppearanceSettings? Appearance,
    string Platform);

/// <summary>
/// 设置备份：核心设置、候选映射和外观存成一个 JSON 文件，用于重装或换电脑。格式与 Mac 设置应用相同：
/// {"format":"suzu-settings","version":1,"platform":"windows","settings":{...},"candidate_mapping":[{"key","candidates"}],"appearance":{...}}
/// </summary>
public static class SettingsBackup
{
    public const string Format = "suzu-settings";
    public const int Version = 1;
    public const string Platform = "windows";
    public const int MaxBytes = 1 << 20;
    public const string SuggestedFileName = "suzu-settings.json";

    public static string Export(
        IReadOnlyDictionary<string, JsonElement> settings,
        IEnumerable<CandidateMapping> mapping,
        AppearanceSettings? appearance)
    {
        var values = new JsonObject();
        foreach (var (key, value) in settings.OrderBy(kv => kv.Key, StringComparer.Ordinal))
            if (IsScalar(value)) values[key] = JsonNode.Parse(value.GetRawText());
        var rows = new JsonArray();
        foreach (CandidateMapping m in mapping)
            rows.Add(new JsonObject { ["key"] = m.Key, ["candidates"] = m.Candidates });
        var root = new JsonObject
        {
            ["format"] = Format,
            ["version"] = Version,
            ["platform"] = Platform,
            ["settings"] = values,
            ["candidate_mapping"] = rows,
        };
        if (appearance != null) root["appearance"] = JsonNode.Parse(SettingsService.SerializeAppearance(appearance));
        string json = root.ToJsonString(new JsonSerializerOptions
        {
            WriteIndented = true,
            Encoder = System.Text.Encodings.Web.JavaScriptEncoder.UnsafeRelaxedJsonEscaping,
        });
        if (Encoding.UTF8.GetByteCount(json) > MaxBytes) throw new InvalidDataException("备份文件过大");
        return json;
    }

    /// <summary>不是 Suzu 设置备份或版本不认识时抛 <see cref="InvalidDataException"/>。不合法的映射行只跳过这一行。</summary>
    public static SettingsBackupContents Read(string json)
    {
        if (Encoding.UTF8.GetByteCount(json) > MaxBytes) throw new InvalidDataException("备份文件过大");
        try
        {
            using JsonDocument doc = JsonDocument.Parse(json);
            JsonElement root = doc.RootElement;
            if (root.ValueKind != JsonValueKind.Object
                || !root.TryGetProperty("format", out var f) || f.ValueKind != JsonValueKind.String || f.GetString() != Format
                || !root.TryGetProperty("version", out var v) || v.ValueKind != JsonValueKind.Number || !v.TryGetInt32(out int ver) || ver != Version
                || !root.TryGetProperty("settings", out var s) || s.ValueKind != JsonValueKind.Object)
                throw new InvalidDataException("无法读取这份 Suzu 设置备份");

            var settings = new Dictionary<string, JsonElement>();
            foreach (JsonProperty p in s.EnumerateObject())
                if (IsScalar(p.Value)) settings[p.Name] = p.Value.Clone();

            List<CandidateMapping>? mapping = null;
            if (root.TryGetProperty("candidate_mapping", out var rows) && rows.ValueKind == JsonValueKind.Array)
            {
                mapping = new List<CandidateMapping>();
                foreach (JsonElement row in rows.EnumerateArray())
                {
                    if (row.ValueKind != JsonValueKind.Object) continue;
                    string? k = CandidateMappingStore.NormalizeKey(Text(row, "key"));
                    string? c = CandidateMappingStore.NormalizeCandidates(Text(row, "candidates"));
                    if (k != null && c != null) mapping.Add(new CandidateMapping(k, c));
                }
            }

            string platform = Text(root, "platform") ?? "";
            AppearanceSettings? appearance =
                platform == Platform && root.TryGetProperty("appearance", out var a) && a.ValueKind == JsonValueKind.Object
                    ? SettingsService.ParseAppearance(a)
                    : null;
            return new SettingsBackupContents(settings, mapping, appearance, platform);
        }
        catch (JsonException)
        {
            throw new InvalidDataException("无法读取这份 Suzu 设置备份");
        }
    }

    private static string? Text(JsonElement obj, string key) =>
        obj.TryGetProperty(key, out var v) && v.ValueKind == JsonValueKind.String ? v.GetString() : null;

    private static bool IsScalar(JsonElement v) =>
        v.ValueKind is JsonValueKind.True or JsonValueKind.False or JsonValueKind.Number or JsonValueKind.String;
}
