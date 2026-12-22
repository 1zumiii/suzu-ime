using System.IO;
using System.Text;
using System.Text.Json;

namespace SuzuSettings.Services;

public sealed record FormulaDiagnostic(int Line, string Code, string Message)
{
    public string DisplayText => Line > 0 ? $"第 {Line} 行：{Message}" : Message;
}

public sealed record FormulaPreviewItem(
    string RuleId,
    string Kind,
    string Spelling,
    string Surface,
    string Semantic,
    bool HasConflict,
    string ConflictNote)
{
    public string DisplayLine
    {
        get
        {
            var sb = new StringBuilder();
            sb.Append(Spelling).Append(" → ").Append(Surface);
            if (!string.IsNullOrEmpty(Semantic)) sb.Append("  [上文：").Append(Semantic).Append(']');
            if (HasConflict) sb.Append("  [重码：").Append(ConflictNote).Append(']');
            return sb.ToString();
        }
    }
}

public sealed record FormulaValidationResult(
    bool Ok,
    List<FormulaDiagnostic> Errors,
    List<FormulaDiagnostic> Warnings,
    List<FormulaPreviewItem> Previews,
    int CompiledItems,
    int InverseRules);

/// <summary>
/// 造词工坊规则存储（用户目录下的 suzu_variants.yaml）。
/// 校验与预览通过 SuzuServer 的 formula.validate 调用核心 suzu_formula_validate_json，保证界面与核心一致。
/// </summary>
public static class FormulaWorkshopStore
{
    public const string FileName = "suzu_variants.yaml";

    public static string PathIn(string userDir) => Path.Combine(userDir, FileName);

    public static string Load(string userDir)
    {
        string path = PathIn(userDir);
        if (!File.Exists(path)) return "";
        return File.ReadAllText(path, Encoding.UTF8);
    }

    public static async Task<FormulaValidationResult> ValidateAsync(string yaml, string? pipeName = null)
    {
        ControlInvokeReply reply = await ControlClient.InvokeAsync(pipeName, "formula.validate", yaml);
        if (reply.Status != ControlStatus.Ok || string.IsNullOrEmpty(reply.ResultJson))
        {
            return new FormulaValidationResult(
                false,
                new List<FormulaDiagnostic> { new(0, "ipc_error", "没有连上输入法服务，无法检查规则") },
                new List<FormulaDiagnostic>(),
                new List<FormulaPreviewItem>(),
                0,
                0);
        }

        try
        {
            using JsonDocument doc = JsonDocument.Parse(reply.ResultJson);
            JsonElement root = doc.RootElement;
            bool ok = root.TryGetProperty("ok", out var vOk) && vOk.GetBoolean();
            var errors = new List<FormulaDiagnostic>();
            if (root.TryGetProperty("errors", out var vErr) && vErr.ValueKind == JsonValueKind.Array)
            {
                foreach (var item in vErr.EnumerateArray())
                {
                    errors.Add(new FormulaDiagnostic(
                        item.TryGetProperty("line", out var l) ? l.GetInt32() : 0,
                        item.TryGetProperty("code", out var c) ? c.GetString() ?? "" : "",
                        item.TryGetProperty("message", out var m) ? m.GetString() ?? "" : ""));
                }
            }
            var warnings = new List<FormulaDiagnostic>();
            if (root.TryGetProperty("warnings", out var vWarn) && vWarn.ValueKind == JsonValueKind.Array)
            {
                foreach (var item in vWarn.EnumerateArray())
                {
                    warnings.Add(new FormulaDiagnostic(
                        item.TryGetProperty("line", out var l) ? l.GetInt32() : 0,
                        item.TryGetProperty("code", out var c) ? c.GetString() ?? "" : "",
                        item.TryGetProperty("message", out var m) ? m.GetString() ?? "" : ""));
                }
            }
            var previews = new List<FormulaPreviewItem>();
            if (root.TryGetProperty("previews", out var vPv) && vPv.ValueKind == JsonValueKind.Array)
            {
                foreach (var item in vPv.EnumerateArray())
                {
                    previews.Add(new FormulaPreviewItem(
                        item.TryGetProperty("rule_id", out var r) ? r.GetString() ?? "" : "",
                        item.TryGetProperty("kind", out var k) ? k.GetString() ?? "" : "",
                        item.TryGetProperty("spelling", out var sp) ? sp.GetString() ?? "" : "",
                        item.TryGetProperty("surface", out var sf) ? sf.GetString() ?? "" : "",
                        item.TryGetProperty("semantic", out var sm) ? sm.GetString() ?? "" : "",
                        item.TryGetProperty("has_conflict", out var hc) && hc.GetBoolean(),
                        item.TryGetProperty("conflict_note", out var cn) ? cn.GetString() ?? "" : ""));
                }
            }
            int compiled = 0, inv = 0;
            if (root.TryGetProperty("stats", out var st) && st.ValueKind == JsonValueKind.Object)
            {
                if (st.TryGetProperty("compiled_items", out var ci)) compiled = ci.GetInt32();
                if (st.TryGetProperty("inverse_rules", out var ir)) inv = ir.GetInt32();
            }
            return new FormulaValidationResult(ok, errors, warnings, previews, compiled, inv);
        }
        catch (Exception ex)
        {
            return new FormulaValidationResult(
                false,
                new List<FormulaDiagnostic> { new(0, "parse_error", "校验结果解析失败：" + ex.Message) },
                new List<FormulaDiagnostic>(),
                new List<FormulaPreviewItem>(),
                0,
                0);
        }
    }

    public static void SaveAtomic(string userDir, string yaml)
    {
        Directory.CreateDirectory(userDir);
        string path = PathIn(userDir);
        if (string.IsNullOrWhiteSpace(yaml))
        {
            if (File.Exists(path)) File.Delete(path);
            return;
        }
        string tmp = path + ".tmp";
        File.WriteAllText(tmp, yaml, new UTF8Encoding(false));
        File.Move(tmp, path, overwrite: true);
    }
}
