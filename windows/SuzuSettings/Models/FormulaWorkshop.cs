using System.Text;

namespace SuzuSettings.Models;

// 造词工坊的结构化规则（ime-198），照 Mac 定稿 macos/SuzuSettings/Sources/Settings/FormulaWorkshopView.swift。
// 界面只编辑这些结构，读写 suzu_variants.yaml 由 WorkshopCodec 完成，与 Mac 生成的文件逐字一致。

public enum FormulaTokenKind
{
    Var1,
    Var2,
    Literal,
}

/// <summary>公式里的一块积木：A（原词第一个字）、B（第二个字）或固定文字。</summary>
public sealed record FormulaToken(FormulaTokenKind Kind, string Text = "", string Pinyin = "")
{
    public Guid Id { get; init; } = Guid.NewGuid();

    public static FormulaToken A() => new(FormulaTokenKind.Var1);
    public static FormulaToken B() => new(FormulaTokenKind.Var2);
    public static FormulaToken Lit(string text, string pinyin) => new(FormulaTokenKind.Literal, text, pinyin);

    public string FormFragment => Kind switch
    {
        FormulaTokenKind.Var1 => "{1}",
        FormulaTokenKind.Var2 => "{2}",
        _ => Text,
    };

    public string SpellingFragment => Kind switch
    {
        FormulaTokenKind.Var1 => "{1}",
        FormulaTokenKind.Var2 => "{2}",
        _ => Pinyin.Trim(),
    };

    public string ShortText => Kind switch
    {
        FormulaTokenKind.Var1 => "A",
        FormulaTokenKind.Var2 => "B",
        _ => Text,
    };
}

public sealed record FormulaWordEntry(string Word, string Pinyin);

public enum FormulaRuleMode
{
    Inverse,
    WordSet,
    Alias,
}

public static class FormulaRuleModeText
{
    public static string Title(this FormulaRuleMode mode) => mode switch
    {
        FormulaRuleMode.Inverse => "二字词重组",
        FormulaRuleMode.WordSet => "词集套用",
        _ => "指定读音",
    };

    /// <summary>Segoe Fluent Icons 字形，对应 Mac 的 SF Symbol。</summary>
    public static string Glyph(this FormulaRuleMode mode) => mode switch
    {
        FormulaRuleMode.Inverse => "",   // Switch（arrow.left.arrow.right）
        FormulaRuleMode.WordSet => "",   // BulletedList（list.bullet.rectangle）
        _ => "",                         // Font（character）
    };
}

/// <summary>预览结果：源 → 输出，语义为 AI 按什么理解，提示非空时代替输出显示。</summary>
public sealed record FormulaPreview(string Source, string Surface, string? Semantic, string? Hint);

public sealed class WorkshopRule
{
    public Guid Id { get; init; } = Guid.NewGuid();
    public string RuleId { get; set; } = "";
    public string Name { get; set; } = "";
    public bool Enabled { get; set; } = true;
    public FormulaRuleMode Mode { get; set; } = FormulaRuleMode.Inverse;
    public List<FormulaToken> Tokens { get; set; } = new();
    public string SetName { get; set; } = "words";
    public List<FormulaWordEntry> SetEntries { get; set; } = new();
    public string AliasSurface { get; set; } = "";
    public string AliasSpelling { get; set; } = "";
    public bool RestoreContext { get; set; } = true;

    public WorkshopRule Clone() => new()
    {
        Id = Id,
        RuleId = RuleId,
        Name = Name,
        Enabled = Enabled,
        Mode = Mode,
        Tokens = Tokens.ToList(),
        SetName = SetName,
        SetEntries = SetEntries.ToList(),
        AliasSurface = AliasSurface,
        AliasSpelling = AliasSpelling,
        RestoreContext = RestoreContext,
    };

    public static List<FormulaToken> AAYouBB() =>
        new() { FormulaToken.A(), FormulaToken.A(), FormulaToken.Lit("又", "you"), FormulaToken.B(), FormulaToken.B() };

    public static List<FormulaToken> AABB() =>
        new() { FormulaToken.A(), FormulaToken.A(), FormulaToken.B(), FormulaToken.B() };

    public static List<FormulaToken> ALiAB() =>
        new() { FormulaToken.A(), FormulaToken.Lit("里", "li"), FormulaToken.A(), FormulaToken.B() };

    public static List<FormulaToken> ABuAB() =>
        new() { FormulaToken.A(), FormulaToken.Lit("不", "bu"), FormulaToken.A(), FormulaToken.B() };

    /// <summary>新建规则的默认内容，与 Mac 的 makeNewRule 一致。</summary>
    public static WorkshopRule CreateNew(FormulaRuleMode mode, int existingCount)
    {
        string rid = $"rule-{existingCount + 1}";
        return mode switch
        {
            FormulaRuleMode.Inverse => new WorkshopRule { RuleId = rid, Mode = mode, Tokens = AAYouBB(), RestoreContext = true },
            FormulaRuleMode.WordSet => new WorkshopRule
            {
                RuleId = rid, Mode = mode, Tokens = AAYouBB(), SetName = $"set_{existingCount + 1}", RestoreContext = true,
            },
            _ => new WorkshopRule { RuleId = rid, Mode = mode, RestoreContext = false },
        };
    }

    public string FormTemplate => string.Concat(Tokens.Select(t => t.FormFragment));

    public string SpellingTemplate =>
        string.Join(" ", Tokens.Select(t => t.SpellingFragment).Where(s => s.Length > 0));

    public string FormulaDisplay
    {
        get
        {
            if (Mode == FormulaRuleMode.Alias) return AliasSurface.Length == 0 ? "指定读音" : AliasSurface;
            string s = string.Concat(Tokens.Select(t => t.ShortText));
            return s.Length == 0 ? "—" : s;
        }
    }

    public string DisplayTitle
    {
        get
        {
            string trimmed = Name.Trim();
            if (trimmed.Length > 0) return trimmed;
            return Mode switch
            {
                FormulaRuleMode.Inverse => FormulaDisplay,
                FormulaRuleMode.WordSet => SetEntries.Count > 0 && SetEntries[0].Word.Length > 0
                    ? $"{SetEntries[0].Word}等 {SetEntries.Count} 词"
                    : "词集公式",
                _ => AliasSurface.Length == 0 ? "指定读音" : AliasSurface,
            };
        }
    }

    /// <summary>按字（而非 UTF-16 码元）拆分，扩展区汉字也算一个字。</summary>
    internal static List<string> Chars(string s)
    {
        var list = new List<string>();
        var e = System.Globalization.StringInfo.GetTextElementEnumerator(s);
        while (e.MoveNext()) list.Add((string)e.Current);
        return list;
    }

    private string Apply(List<string> chars)
    {
        var sb = new StringBuilder();
        foreach (FormulaToken t in Tokens)
        {
            sb.Append(t.Kind switch
            {
                FormulaTokenKind.Var1 => chars[0],
                FormulaTokenKind.Var2 => chars[1],
                _ => t.Text,
            });
        }
        return sb.Length == 0 ? "—" : sb.ToString();
    }

    public FormulaPreview Preview(string sampleWord)
    {
        switch (Mode)
        {
            case FormulaRuleMode.Alias:
            {
                string sp = string.Join(" ", AliasSpelling.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries));
                return new(sp.Length == 0 ? "—" : sp, AliasSurface.Length == 0 ? "—" : AliasSurface, null, null);
            }
            case FormulaRuleMode.Inverse:
            {
                string src = sampleWord.Trim();
                if (src.Length == 0) return new("AB", FormulaDisplay, RestoreContext ? "AB" : null, null);
                List<string> chars = Chars(src);
                if (chars.Count != 2) return new(src, "—", null, "二字词重组仅支持输入 2 个字的原词试看");
                string outSurface = Apply(chars);
                string? sem = RestoreContext && src != outSurface && outSurface != "—" ? src : null;
                return new(src, outSurface, sem, null);
            }
            default:
            {
                string custom = sampleWord.Trim();
                bool usesB = Tokens.Any(t => t.Kind == FormulaTokenKind.Var2);
                string src;
                if (custom.Length > 0)
                {
                    src = custom;
                }
                else
                {
                    FormulaWordEntry? first = SetEntries.FirstOrDefault(e => e.Word.Trim().Length > 0);
                    if (first == null)
                    {
                        string placeholder = usesB ? "AB" : "A";
                        return new(placeholder, FormulaDisplay, RestoreContext ? placeholder : null, null);
                    }
                    src = first.Word.Trim();
                }
                List<string> chars = Chars(src);
                if (usesB && chars.Count < 2) return new(src, "—", null, "当前公式含 B，请输入 2 个字的词试看");
                if (chars.Count > 2) return new(src, "—", null, "词集条目仅支持 1 至 2 个字");
                string outSurface = Apply(chars);
                string? sem = RestoreContext && src != outSurface && outSurface != "—" ? src : null;
                return new(src, outSurface, sem, null);
            }
        }
    }

    /// <summary>编辑弹窗里“保留原词语义”下方的说明。</summary>
    public string SemanticCaption(FormulaPreview pv)
    {
        if (!RestoreContext) return "AI 将直接按衍生词理解后续输入。";
        if (pv.Hint == null && pv.Source.Length > 0 && pv.Source != "AB" && pv.Source != "A")
            return $"AI 将按“{pv.Source}”理解后续输入。";
        return "AI 将按原词理解后续输入。";
    }
}

/// <summary>“应用词集”多行文本与词条互转。</summary>
public static class WordSetText
{
    private static readonly char[] Separators = { ' ', '\t', ',', '，', '、', ';', '；', '　' };

    public static bool IsPinyinToken(string s) => s.Length > 0 && s.All(c => c < 128 && char.IsLetter(c));

    /// <summary>每行“词 拼音…”视为手填读音（覆盖多音字），否则按分隔符拆成多个词并自动注音。</summary>
    public static List<FormulaWordEntry> Parse(string text, Func<string, string> autoPinyin)
    {
        var entries = new List<FormulaWordEntry>();
        foreach (string raw in text.Replace("\r\n", "\n").Replace('\r', '\n').Split('\n'))
        {
            string trimmed = raw.Trim();
            if (trimmed.Length == 0) continue;
            string[] ws = trimmed.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries);
            if (ws.Length >= 2 && ws.Skip(1).All(IsPinyinToken))
            {
                entries.Add(new FormulaWordEntry(ws[0], string.Join(" ", ws.Skip(1).Select(p => p.ToLowerInvariant()))));
                continue;
            }
            foreach (string w in trimmed.Split(Separators, StringSplitOptions.RemoveEmptyEntries))
                entries.Add(new FormulaWordEntry(w, autoPinyin(w)));
        }
        return entries;
    }

    /// <summary>打开编辑弹窗时的初始文本：读音与自动注音相同的只写词，不同的写“词 读音”。</summary>
    public static string Format(IEnumerable<FormulaWordEntry> entries, Func<string, string> autoPinyin) =>
        string.Join("\n", entries.Select(e =>
        {
            string auto = autoPinyin(e.Word);
            return e.Pinyin.Length == 0 || e.Pinyin == auto ? e.Word : $"{e.Word} {e.Pinyin}";
        }));
}

/// <summary>suzu_variants.yaml 与结构化规则互转，输出格式与 Mac 的 WorkshopCodec 一致。</summary>
public static class WorkshopCodec
{
    public static string Serialize(IReadOnlyList<WorkshopRule> rules)
    {
        if (rules.Count == 0) return "";
        var setBlocks = new List<(string Name, List<FormulaWordEntry> Entries)>();
        var usedSetNames = new HashSet<string>();
        var ruleBlocks = new List<string>();
        var usedIds = new HashSet<string>();

        for (int idx = 0; idx < rules.Count; idx++)
        {
            WorkshopRule r = rules[idx];
            string rid = SanitizeId(r.RuleId);
            if (rid.Length == 0 || usedIds.Contains(rid))
            {
                rid = $"rule-{idx + 1}";
                while (usedIds.Contains(rid)) rid += "x";
            }
            usedIds.Add(rid);

            var lines = new List<string> { $"  - id: {rid}" };
            string cleanName = r.Name.Trim();
            if (cleanName.Length > 0) lines.Add($"    name: \"{Escape(cleanName)}\"");
            if (!r.Enabled) lines.Add("    enabled: false");

            switch (r.Mode)
            {
                case FormulaRuleMode.Inverse:
                {
                    string form = r.FormTemplate, sp = r.SpellingTemplate;
                    if (form == "{1}{1}又{2}{2}" && sp == "{1} {1} you {2} {2}")
                    {
                        lines.Add("    inverse: AA又BB");
                    }
                    else if (form == "{1}{1}{2}{2}" && sp == "{1} {1} {2} {2}")
                    {
                        lines.Add("    inverse: AABB");
                    }
                    else
                    {
                        lines.Add("    inverse: custom");
                        lines.Add($"    form: \"{Escape(form)}\"");
                        lines.Add($"    spelling: \"{Escape(sp)}\"");
                    }
                    if (r.RestoreContext) lines.Add("    context: source");
                    break;
                }
                case FormulaRuleMode.WordSet:
                {
                    string sname = SanitizeId(r.SetName);
                    if (sname.Length == 0) sname = $"set_{idx + 1}";
                    while (usedSetNames.Contains(sname)) sname += $"_{idx + 1}";
                    usedSetNames.Add(sname);
                    setBlocks.Add((sname, r.SetEntries
                        .Where(e => e.Word.Trim().Length > 0 || e.Pinyin.Trim().Length > 0).ToList()));
                    lines.Add($"    source: {sname}");
                    lines.Add($"    form: \"{Escape(r.FormTemplate)}\"");
                    lines.Add($"    spelling: \"{Escape(r.SpellingTemplate)}\"");
                    if (r.RestoreContext) lines.Add("    context: source");
                    break;
                }
                default:
                    lines.Add($"    form: \"{Escape(r.AliasSurface.Trim())}\"");
                    lines.Add($"    spelling: \"{Escape(r.AliasSpelling.Trim())}\"");
                    break;
            }
            ruleBlocks.Add(string.Join("\n", lines));
        }

        var sb = new StringBuilder("version: 1\n");
        if (setBlocks.Count > 0)
        {
            sb.Append("sets:\n");
            foreach (var (name, entries) in setBlocks)
            {
                string items = string.Join(", ", entries.Select(e =>
                    $"[\"{Escape(e.Word.Trim())}\", \"{Escape(e.Pinyin.Trim())}\"]"));
                sb.Append("  ").Append(name).Append(": [").Append(items).Append("]\n");
            }
        }
        sb.Append("rules:\n");
        sb.Append(string.Join("\n", ruleBlocks)).Append('\n');
        return sb.ToString();
    }

    private sealed class RawRule
    {
        public string Id = "", Name = "", Inverse = "", Source = "", Form = "", Spelling = "", Context = "";
        public bool Enabled = true;
    }

    public static List<WorkshopRule> Parse(string yaml)
    {
        if (yaml.Trim().Length == 0) return new List<WorkshopRule>();

        var sets = new Dictionary<string, List<FormulaWordEntry>>();
        var rawRules = new List<RawRule>();
        string section = "", currentSet = "";

        foreach (string rawLine in yaml.Replace("\r\n", "\n").Replace('\r', '\n').Split('\n'))
        {
            string line = StripComment(rawLine);
            string t = line.Trim();
            if (t.Length == 0) continue;
            int indent = line.TakeWhile(c => c == ' ').Count();
            if (indent == 0)
            {
                currentSet = "";
                section = t.StartsWith("sets:") ? "sets" : t.StartsWith("rules:") ? "rules" : "";
                continue;
            }
            if (section == "sets")
            {
                if (t.StartsWith("- ") && currentSet.Length > 0)
                {
                    FormulaWordEntry? pair = ParsePair(t[2..]);
                    if (pair != null) sets[currentSet].Add(pair);
                }
                else
                {
                    int colon = t.IndexOf(':');
                    if (colon < 0) continue;
                    string key = Unquote(t[..colon]);
                    string val = t[(colon + 1)..].Trim();
                    currentSet = key;
                    if (!sets.ContainsKey(key)) sets[key] = new List<FormulaWordEntry>();
                    if (val.StartsWith('[') && val.EndsWith(']'))
                    {
                        foreach (string chunk in SplitTopLevel(val[1..^1]))
                        {
                            FormulaWordEntry? pair = ParsePair(chunk);
                            if (pair != null) sets[key].Add(pair);
                        }
                    }
                }
            }
            else if (section == "rules")
            {
                string body = t;
                if (body.StartsWith('-'))
                {
                    rawRules.Add(new RawRule());
                    body = body[1..].Trim();
                }
                int colon = body.IndexOf(':');
                if (rawRules.Count == 0 || body.Length == 0 || colon < 0) continue;
                string k = body[..colon].Trim();
                string v = Unquote(body[(colon + 1)..]);
                RawRule rr = rawRules[^1];
                switch (k)
                {
                    case "id": rr.Id = v; break;
                    case "name": rr.Name = v; break;
                    case "enabled": rr.Enabled = v != "false" && v != "0"; break;
                    case "inverse": rr.Inverse = v; break;
                    case "source": rr.Source = v; break;
                    case "form": rr.Form = v; break;
                    case "spelling": rr.Spelling = v; break;
                    case "context": rr.Context = v; break;
                }
            }
        }

        return rawRules.Select(rr =>
        {
            if (rr.Inverse.Length > 0)
            {
                List<FormulaToken> tokens = rr.Inverse switch
                {
                    "AA又BB" => WorkshopRule.AAYouBB(),
                    "AABB" => WorkshopRule.AABB(),
                    _ => ParseTokens(rr.Form, rr.Spelling),
                };
                return new WorkshopRule
                {
                    RuleId = rr.Id, Name = rr.Name, Enabled = rr.Enabled, Mode = FormulaRuleMode.Inverse,
                    Tokens = tokens, RestoreContext = rr.Context == "source",
                };
            }
            if (rr.Source.Length > 0)
            {
                return new WorkshopRule
                {
                    RuleId = rr.Id, Name = rr.Name, Enabled = rr.Enabled, Mode = FormulaRuleMode.WordSet,
                    Tokens = ParseTokens(rr.Form, rr.Spelling), SetName = rr.Source,
                    SetEntries = sets.TryGetValue(rr.Source, out var es) ? es.ToList() : new List<FormulaWordEntry>(),
                    RestoreContext = rr.Context == "source",
                };
            }
            return new WorkshopRule
            {
                RuleId = rr.Id, Name = rr.Name, Enabled = rr.Enabled, Mode = FormulaRuleMode.Alias,
                AliasSurface = rr.Form, AliasSpelling = rr.Spelling, RestoreContext = false,
            };
        }).ToList();
    }

    private static List<FormulaToken> ParseTokens(string form, string spelling)
    {
        var parts = new List<(int Kind, string Text)>();   // 1、2 为变量，0 为固定文字
        var buf = new StringBuilder();
        for (int i = 0; i < form.Length;)
        {
            if (string.CompareOrdinal(form, i, "{1}", 0, 3) == 0 || string.CompareOrdinal(form, i, "{2}", 0, 3) == 0)
            {
                if (buf.Length > 0) { parts.Add((0, buf.ToString())); buf.Clear(); }
                parts.Add((form[i + 1] == '1' ? 1 : 2, ""));
                i += 3;
            }
            else
            {
                buf.Append(form[i]);
                i++;
            }
        }
        if (buf.Length > 0) parts.Add((0, buf.ToString()));

        string[] sp = spelling.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries);
        int si = 0;
        var outTokens = new List<FormulaToken>();
        foreach (var (kind, text) in parts)
        {
            if (kind == 1)
            {
                outTokens.Add(FormulaToken.A());
                if (si < sp.Length && sp[si] == "{1}") si++;
            }
            else if (kind == 2)
            {
                outTokens.Add(FormulaToken.B());
                if (si < sp.Length && sp[si] == "{2}") si++;
            }
            else
            {
                var syls = new List<string>();
                while (si < sp.Length && sp[si] != "{1}" && sp[si] != "{2}") syls.Add(sp[si++]);
                outTokens.Add(FormulaToken.Lit(text, string.Join(" ", syls)));
            }
        }
        return outTokens;
    }

    private static string StripComment(string s)
    {
        bool inQ = false;
        for (int i = 0; i < s.Length; i++)
        {
            if (s[i] == '"') inQ = !inQ;
            if (s[i] == '#' && !inQ) return s[..i];
        }
        return s;
    }

    private static string Unquote(string s)
    {
        string t = s.Trim();
        if (t.Length >= 2 && ((t[0] == '"' && t[^1] == '"') || (t[0] == '\'' && t[^1] == '\'')))
            return t[1..^1].Replace("\\\"", "\"");
        return t;
    }

    private static List<string> SplitTopLevel(string s)
    {
        var res = new List<string>();
        int depth = 0;
        bool inQ = false;
        var cur = new StringBuilder();
        foreach (char ch in s)
        {
            if (ch == '"') inQ = !inQ;
            if (!inQ)
            {
                if (ch == '[') depth++;
                else if (ch == ']') depth--;
                else if (ch == ',' && depth == 0)
                {
                    res.Add(cur.ToString().Trim());
                    cur.Clear();
                    continue;
                }
            }
            cur.Append(ch);
        }
        string tail = cur.ToString().Trim();
        if (tail.Length > 0) res.Add(tail);
        return res;
    }

    private static FormulaWordEntry? ParsePair(string s)
    {
        string t = s.Trim();
        if (!(t.StartsWith('[') && t.EndsWith(']'))) return null;
        List<string> parts = SplitTopLevel(t[1..^1]);
        return parts.Count == 2 ? new FormulaWordEntry(Unquote(parts[0]), Unquote(parts[1])) : null;
    }

    private static string SanitizeId(string s) =>
        new(s.Where(c => c < 128 && (char.IsLetterOrDigit(c) || c == '-' || c == '_')).ToArray());

    private static string Escape(string s) => s.Replace("\\", "\\\\").Replace("\"", "\\\"");
}
