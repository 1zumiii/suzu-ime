using System.Text;
using System.Text.RegularExpressions;

namespace SuzuSettings.Services;

/// <summary>
/// 更新说明（GitHub Release 的 Markdown）。与 macOS 的 ReleaseNotes.swift、安卓的 ReleaseNotes.kt 同一套块解析：
/// 只认发布说明实际用到的写法：标题、段落、列表、引用、分隔线、表格和代码块；行内认粗体、斜体、代码和链接。
/// 不加载远程图片（只显示说明文字），不执行 HTML，不用 WebView2：设置程序为一篇说明拉起浏览器内核不划算。
/// </summary>
public static class ReleaseNotes
{
    public abstract record Block;

    public sealed record Heading(int Level, string Text) : Block;

    public sealed record Paragraph(string Text) : Block;

    public sealed record ListBlock(bool Ordered, IReadOnlyList<string> Items) : Block
    {
        public bool Equals(ListBlock? other) =>
            other is not null && Ordered == other.Ordered && Items.SequenceEqual(other.Items);

        public override int GetHashCode() => HashCode.Combine(Ordered, Items.Count);
    }

    public sealed record Quote(IReadOnlyList<Block> Inner) : Block
    {
        public bool Equals(Quote? other) => other is not null && Inner.SequenceEqual(other.Inner);

        public override int GetHashCode() => Inner.Count;
    }

    public sealed record Code(string Text) : Block;

    public sealed record Rule : Block;

    public sealed record Table(IReadOnlyList<string> Header, IReadOnlyList<IReadOnlyList<string>> Rows) : Block
    {
        public bool Equals(Table? other) =>
            other is not null && Header.SequenceEqual(other.Header) && Rows.Count == other.Rows.Count &&
            Rows.Zip(other.Rows).All(p => p.First.SequenceEqual(p.Second));

        public override int GetHashCode() => HashCode.Combine(Header.Count, Rows.Count);
    }

    /// <summary>应用内不显示末尾的“下载”一节：三端安装包的表格在这里没有意义，设置程序自己会下载 Windows 安装包。</summary>
    public static string TrimmedForApp(string markdown)
    {
        List<string> lines = SplitLines(markdown);
        int cut = lines.FindIndex(line =>
        {
            string t = line.Trim();
            return t.StartsWith('#') && t.TrimStart('#').Trim() == "下载";
        });
        if (cut >= 0) lines.RemoveRange(cut, lines.Count - cut);
        while (lines.Count > 0 && (IsRule(lines[^1]) || lines[^1].Trim().Length == 0)) lines.RemoveAt(lines.Count - 1);
        return string.Join("\n", lines);
    }

    public static IReadOnlyList<Block> Parse(string markdown) => ParseLines(SplitLines(markdown));

    private static List<string> SplitLines(string s) => s.Replace("\r\n", "\n").Split('\n').ToList();

    private static List<Block> ParseLines(IReadOnlyList<string> lines)
    {
        var blocks = new List<Block>();
        var para = new List<string>();
        void Flush()
        {
            if (para.Count > 0) blocks.Add(new Paragraph(string.Join("\n", para)));
            para.Clear();
        }

        int i = 0;
        while (i < lines.Count)
        {
            string raw = lines[i];
            string t = raw.Trim();
            if (t.Length == 0) { Flush(); i++; continue; }
            if (t.StartsWith("```", StringComparison.Ordinal))
            {
                Flush();
                var body = new List<string>();
                i++;
                while (i < lines.Count && !lines[i].Trim().StartsWith("```", StringComparison.Ordinal)) body.Add(lines[i++]);
                i++;
                blocks.Add(new Code(string.Join("\n", body)));
                continue;
            }
            if (HeadingOf(t) is { } h) { Flush(); blocks.Add(h); i++; continue; }
            if (IsRule(t)) { Flush(); blocks.Add(new Rule()); i++; continue; }
            if (t.StartsWith('>'))
            {
                Flush();
                var inner = new List<string>();
                while (i < lines.Count)
                {
                    string q = lines[i].Trim();
                    if (!q.StartsWith('>')) break;
                    string rest = q[1..];
                    if (rest.StartsWith(' ')) rest = rest[1..];
                    inner.Add(rest);
                    i++;
                }
                blocks.Add(new Quote(ParseLines(inner)));
                continue;
            }
            if (t.StartsWith('|') && i + 1 < lines.Count && IsTableSeparator(lines[i + 1]))
            {
                Flush();
                List<string> header = Cells(t);
                var rows = new List<IReadOnlyList<string>>();
                i += 2;
                while (i < lines.Count)
                {
                    string r = lines[i].Trim();
                    if (!r.StartsWith('|')) break;
                    List<string> c = Cells(r);
                    while (c.Count < header.Count) c.Add("");
                    rows.Add(c.Take(header.Count).ToList());
                    i++;
                }
                blocks.Add(new Table(header, rows));
                continue;
            }
            if (ListItem(t) is var (ordered, first))
            {
                Flush();
                var items = new List<string> { first };
                i++;
                while (i < lines.Count)
                {
                    string l = lines[i];
                    string lt = l.Trim();
                    if (lt.Length == 0)
                    {
                        // 空行后紧跟同类列表项时仍算同一个列表
                        if (i + 1 < lines.Count && ListItem(lines[i + 1].Trim()) is var (o2, _) && o2 == ordered)
                        {
                            i++;
                            continue;
                        }
                        break;
                    }
                    if (ListItem(lt) is var (o, text) && o == ordered) { items.Add(text); i++; continue; }
                    // 缩进的续行并入上一项
                    if (l.StartsWith("  ", StringComparison.Ordinal) || l.StartsWith('\t')) { items[^1] += " " + lt; i++; continue; }
                    break;
                }
                blocks.Add(new ListBlock(ordered, items));
                continue;
            }
            para.Add(t);
            i++;
        }
        Flush();
        return blocks;
    }

    private static Heading? HeadingOf(string t)
    {
        int hashes = 0;
        while (hashes < t.Length && t[hashes] == '#') hashes++;
        if (hashes is < 1 or > 6 || t.Length <= hashes || t[hashes] != ' ') return null;
        return new Heading(hashes, t[hashes..].Trim());
    }

    private static bool IsRule(string line)
    {
        string t = line.Replace(" ", "");
        if (t.Length < 3 || "-*_".IndexOf(t[0]) < 0) return false;
        return t.All(ch => ch == t[0]);
    }

    private static bool IsTableSeparator(string line)
    {
        string t = line.Trim();
        if (!t.StartsWith('|') || !t.Contains('-')) return false;
        return t.All(ch => "|-: ".IndexOf(ch) >= 0);
    }

    private static List<string> Cells(string row)
    {
        string t = row.Trim();
        if (t.StartsWith('|')) t = t[1..];
        if (t.EndsWith('|')) t = t[..^1];
        return t.Split('|').Select(c => c.Trim()).ToList();
    }

    private static (bool Ordered, string Text)? ListItem(string t)
    {
        foreach (string m in new[] { "- ", "* ", "+ " })
        {
            if (t.StartsWith(m, StringComparison.Ordinal)) return (false, t[2..]);
        }
        int digits = 0;
        while (digits < t.Length && char.IsAsciiDigit(t[digits])) digits++;
        if (digits > 0 && t.AsSpan(digits).StartsWith(". ")) return (true, t[(digits + 2)..]);
        return null;
    }

    // ---------------------------------------------------------------- 行内格式

    /// <summary>一段行内文字：样式相同的连续文字合成一段。Link 只收 http/https。</summary>
    public sealed record Span(string Text, bool Bold = false, bool Italic = false, bool Code = false, string? Link = null);

    private readonly record struct Style(bool Bold, bool Italic, string? Link);

    private const string EscapableChars = "\\`*_{}[]()#+-.!|>~";

    /// <summary>行内格式。图片只留说明文字，不加载；反斜杠转义按字面显示。</summary>
    public static IReadOnlyList<Span> Inline(string s)
    {
        var spans = new List<Span>();
        ParseInline(s, new Style(false, false, null), spans);
        return spans;
    }

    private static void ParseInline(string s, Style style, List<Span> spans)
    {
        var text = new StringBuilder();
        void Emit(string value, Style st, bool code = false)
        {
            if (value.Length == 0) return;
            if (spans.Count > 0 && spans[^1] is var last && last.Bold == st.Bold && last.Italic == st.Italic &&
                last.Code == code && last.Link == st.Link)
            {
                spans[^1] = last with { Text = last.Text + value };
            }
            else
            {
                spans.Add(new Span(value, st.Bold, st.Italic, code, st.Link));
            }
        }
        void FlushText()
        {
            Emit(text.ToString(), style);
            text.Clear();
        }

        int i = 0;
        while (i < s.Length)
        {
            char c = s[i];
            if (c == '\\' && i + 1 < s.Length && EscapableChars.Contains(s[i + 1]))
            {
                text.Append(s[i + 1]);
                i += 2;
                continue;
            }
            if (c == '`')
            {
                int end = s.IndexOf('`', i + 1);
                if (end > i + 1)
                {
                    FlushText();
                    Emit(s[(i + 1)..end], style, code: true);
                    i = end + 1;
                    continue;
                }
            }
            if (c == '!' && i + 1 < s.Length && s[i + 1] == '[' && LinkAt(s, i + 1) is var (alt, _, imgEnd))
            {
                FlushText();
                ParseInline(alt, style, spans);
                i = imgEnd;
                continue;
            }
            if (c == '[' && LinkAt(s, i) is var (label, url, linkEnd))
            {
                FlushText();
                bool web = url.StartsWith("https://", StringComparison.OrdinalIgnoreCase) ||
                           url.StartsWith("http://", StringComparison.OrdinalIgnoreCase);
                ParseInline(label, web ? style with { Link = url } : style, spans);
                i = linkEnd;
                continue;
            }
            if ((c == '*' || c == '_') && i + 1 < s.Length && s[i + 1] == c)
            {
                string marker = new(c, 2);
                int end = s.IndexOf(marker, i + 2, StringComparison.Ordinal);
                if (end > i + 2 && (c == '*' || IsWordBoundary(s, i, end + 2)))
                {
                    FlushText();
                    ParseInline(s[(i + 2)..end], style with { Bold = true }, spans);
                    i = end + 2;
                    continue;
                }
            }
            else if (c == '*' || c == '_')
            {
                int end = ClosingSingle(s, i + 1, c);
                if (end > i + 1 && !char.IsWhiteSpace(s[i + 1]) && (c == '*' || IsWordBoundary(s, i, end + 1)))
                {
                    FlushText();
                    ParseInline(s[(i + 1)..end], style with { Italic = true }, spans);
                    i = end + 1;
                    continue;
                }
            }
            text.Append(c);
            i++;
        }
        FlushText();
    }

    /// <summary>s[open] 是 '['：找到配对的 ']' 和紧跟的 '(url)'，返回说明文字、地址和结束位置。</summary>
    private static (string Label, string Url, int End)? LinkAt(string s, int open)
    {
        int depth = 0;
        for (int j = open; j < s.Length; j++)
        {
            if (s[j] == '[') depth++;
            else if (s[j] == ']' && --depth == 0)
            {
                if (j + 1 >= s.Length || s[j + 1] != '(') return null;
                int close = s.IndexOf(')', j + 2);
                if (close < 0) return null;
                return (s[(open + 1)..j], s[(j + 2)..close].Trim(), close + 1);
            }
        }
        return null;
    }

    /// <summary>单个 * 或 _ 的收尾位置（跳过成对的双写）。</summary>
    private static int ClosingSingle(string s, int from, char c)
    {
        for (int j = from; j < s.Length; j++)
        {
            if (s[j] != c) continue;
            if (j + 1 < s.Length && s[j + 1] == c) { j++; continue; }
            if (!char.IsWhiteSpace(s[j - 1])) return j;
        }
        return -1;
    }

    // 下划线只在词边界生效，避免 snake_case 被当成斜体
    private static bool IsWordBoundary(string s, int start, int end) =>
        (start == 0 || !char.IsAsciiLetterOrDigit(s[start - 1])) && (end >= s.Length || !char.IsAsciiLetterOrDigit(s[end]));

    // ---------------------------------------------------------------- 预览数据（--preview-update）

    /// <summary>用 v1.7.0 的真实说明展示更新弹窗：版本号比当前高一个次版本，不写更新状态，不下载。</summary>
    public static ReleaseInfo PreviewRelease(SemVer? current)
    {
        SemVer cur = current ?? new SemVer(0, 3, 0);
        var next = new SemVer(cur.Major, cur.Minor + 1, 0);
        return new ReleaseInfo(
            "Suzu-ime-preview",
            next.ToString(),
            "预览数据",
            Sample,
            UpdateService.ReleasesPage,
            $"suzu-windows-v{next}-x64.exe",
            UpdateService.ReleasesPage,
            61_400_000,
            null);
    }

    /// <summary>Suzu IME v1.7.0 的发布说明原文，供预览与单测使用（与 macOS ReleaseNotes.sample 相同）。</summary>
    public const string Sample = """
Suzu 1.7.0 带来全新的 AI 键盘误触纠错功能，即使误触相邻按键，也能结合上下文找到更符合语境的候选词。同时，桌面端新增白霜词库在线更新与设置迁移功能，并进一步降低 AI 推理的资源占用与模型切换耗时。

本次更新同步覆盖 Android、macOS 与 Windows 三端。

## 新增

- **AI 键盘误触纠错**：自动识别相邻按键误触，结合上下文提供纠错候选，减少因按错键而反复删除、重新输入的情况。支持长句后台补算，两项功能均默认开启，可在设置中调整。
- **白霜词库在线更新**（macOS、Windows）：支持在线检查与一键更新白霜词库，有新版本时自动显示更新提示。
- **设置导出与导入**（macOS、Windows）：支持备份和恢复个人设置、候选映射及外观配置，方便迁移至其他设备。
- **应用专属键盘外观**（Android）：支持为不同应用单独指定键盘的浅色或深色外观，优化深浅色配色设置入口。
- **选词习惯撤回时限**：支持自定义退格撤回选词记录的有效时限，可在 0～10 秒之间调整，默认 3 秒，设为 0 可关闭撤回功能。
- **设置快捷入口**（macOS）：可直接从系统 “应用程序” 目录打开 Suzu 设置。

## 改进与性能

- **纠错资源占用**：双模型模式下，纠错功能的额外内存占用由约 113 MiB 降至 35～37 MiB，减少约 68%，冷启动耗时缩短至约 30 ms。
- **模型切换性能**：优化不同词表模型之间的切换流程，词典处理耗时由约 450 ms 降至 8 ms，减少约 98%。
- **设置体验**（macOS、Windows）：完善高级排序参数的风险提示，优化版本更新提醒。
- 更新内置白霜词库名录。

## 修复

- 修复近期使用过的短词可能抢占整句候选首位的问题，避免个人选词习惯干扰整句输入。同时调整最近用词的排序提升范围为第 2～9 位，原有首位提升配置将自动调整为第 2 位。
- 修复 Windows 版滚动设置页面时，可能意外修改数值设置的问题（#8）。
- 修复 Windows 版组字内容包含汉字时，退格可能导致光标位置异常的问题（#8）。
- 修复白霜词库更新检查偶尔获取旧版本信息的问题。

> **Windows 用户升级提示**
>
> 由于旧版本存在滚动页面时可能意外修改设置的问题，建议升级后检查 “AI 与排序” 中的参数，或恢复默认设置。

---

## 下载

| 平台 | 版本 | 安装包 |
| --- | --- | --- |
| Android | v1.7.0 | APK（arm64 / i8mm） |
| macOS | v0.4.0（预览版） | PKG（Apple Silicon） |
| Windows | v0.3.0（预览版） | EXE（x64） |

系统要求、版本选择及安装方法请参阅 [README](https://github.com/1zumiii/suzu-ime#快速开始)。
""";
}
