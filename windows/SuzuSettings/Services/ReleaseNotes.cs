using System.Net;
using System.Text;
using System.Text.RegularExpressions;

namespace SuzuSettings.Services;

/// <summary>
/// 更新说明（GitHub Release 的 Markdown）。与 macOS 的 ReleaseNotes.swift、安卓的 ReleaseNotes.kt 同一套块解析：
/// 只认发布说明实际用到的写法：标题、段落、列表、引用、分隔线、表格、代码块和图片；行内认粗体、斜体、代码和链接。
/// 图片：独占一行的 Markdown 图片和 HTML 的 img 标签成为图片块，只加载 GitHub 上的 https 图片，其他地址只留说明文字。
/// 其余 HTML 标签一律去掉、不执行，不用 WebView2：设置程序为一篇说明拉起浏览器内核不划算。
/// </summary>
public static class ReleaseNotes
{
    public enum AlertKind
    {
        Note,
        Tip,
        Important,
        Warning,
        Caution,
    }

    public static AlertKind? ParseAlertKind(string line)
    {
        string trimmed = line.Trim();
        if (!trimmed.StartsWith("[!", StringComparison.Ordinal) || !trimmed.EndsWith(']')) return null;
        return trimmed[2..^1].ToLowerInvariant() switch
        {
            "note" => AlertKind.Note,
            "tip" => AlertKind.Tip,
            "important" => AlertKind.Important,
            "warning" => AlertKind.Warning,
            "caution" => AlertKind.Caution,
            _ => null,
        };
    }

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

    public sealed record Alert(AlertKind Kind, IReadOnlyList<Block> Inner) : Block
    {
        public bool Equals(Alert? other) => other is not null && Kind == other.Kind && Inner.SequenceEqual(other.Inner);

        public override int GetHashCode() => HashCode.Combine(Kind, Inner.Count);
    }

    public sealed record Code(string Text) : Block;

    public sealed record Rule : Block;

    /// <summary>
    /// 一张图（含 GIF 动图）。Width 取自 img 的 width 属性：WidthIsPercent 时是占可用宽度的百分比，否则是像素上限；
    /// 为空时按图片原始大小，不超过可用宽度。
    /// </summary>
    public sealed record Image(string Url, string Alt, double? Width = null, bool WidthIsPercent = false) : Block;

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
            if (IsHtmlLine(t))
            {
                Flush();
                foreach (Match img in ImgTag.Matches(t)) AddImage(blocks, ImageFromTag(img.Value));
                i++;
                continue;
            }
            if (StandaloneImage(t) is { } md) { Flush(); AddImage(blocks, md); i++; continue; }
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
                if (inner.Count > 0 && ParseAlertKind(inner[0]) is { } alertKind)
                    blocks.Add(new Alert(alertKind, ParseLines(inner.Skip(1).ToList())));
                else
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

    // ---------------------------------------------------------------- 图片与 HTML

    /// <summary>可以加载的图片域名：发布说明里的图都传在 GitHub 上（附件、仓库文件）。</summary>
    private static readonly string[] ImageHosts =
    [
        "github.com",
        "raw.githubusercontent.com",
        "user-images.githubusercontent.com",
        "private-user-images.githubusercontent.com",
    ];

    // 只认常见的 HTML 标签名，避免把“<5 ms”之类的正文当成标签
    private const string HtmlTagNames =
        "p|div|span|img|br|hr|a|picture|source|center|details|summary|sub|sup|b|i|em|strong|kbd|video";

    private static readonly Regex HtmlTag = new($@"</?(?:{HtmlTagNames})\b[^<>]*/?>", RegexOptions.IgnoreCase);
    private static readonly Regex ImgTag = new(@"<img\b[^<>]*>", RegexOptions.IgnoreCase);
    private static readonly Regex Attr = new(@"\b([a-zA-Z-]+)\s*=\s*(?:""([^""]*)""|'([^']*)'|([^\s""'>]+))");
    private static readonly Regex MdImage = new(@"^\[?!\[([^\]]*)\]\(\s*(\S+?)\s*(?:""[^""]*"")?\)(?:\]\([^)]*\))?$");

    /// <summary>整行只有 HTML 标签（如 GitHub 上居中图片用的 &lt;p align="center"&gt;&lt;img …&gt;&lt;/p&gt;）。</summary>
    private static bool IsHtmlLine(string t) => t.StartsWith('<') && HtmlTag.Replace(t, "").Trim().Length == 0;

    /// <summary>独占一行的 Markdown 图片，也认外面包一层链接的写法。</summary>
    private static Image? StandaloneImage(string t)
    {
        Match m = MdImage.Match(t);
        return m.Success ? new Image(m.Groups[2].Value, m.Groups[1].Value) : null;
    }

    private static Image ImageFromTag(string tag)
    {
        var attrs = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (Match a in Attr.Matches(tag))
        {
            string v = a.Groups[2].Success ? a.Groups[2].Value : a.Groups[3].Success ? a.Groups[3].Value : a.Groups[4].Value;
            attrs.TryAdd(a.Groups[1].Value, WebUtility.HtmlDecode(v));
        }
        double? width = null;
        bool percent = false;
        if (attrs.TryGetValue("width", out string? w))
        {
            w = w.Trim();
            percent = w.EndsWith('%');
            string num = (percent ? w[..^1] : w.EndsWith("px", StringComparison.OrdinalIgnoreCase) ? w[..^2] : w).Trim();
            if (double.TryParse(num, System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture,
                    out double v) && v > 0)
            {
                width = percent ? Math.Min(v, 100) : v;
            }
            else
            {
                percent = false;
            }
        }
        return new Image(attrs.GetValueOrDefault("src", ""), attrs.GetValueOrDefault("alt", ""), width, percent);
    }

    /// <summary>只加载 GitHub 上的 https 图片；其他地址退回说明文字，没有说明就不显示。</summary>
    private static void AddImage(List<Block> blocks, Image img)
    {
        if (IsAllowedImage(img.Url)) blocks.Add(img);
        else if (img.Alt.Trim().Length > 0) blocks.Add(new Paragraph(img.Alt.Trim()));
    }

    public static bool IsAllowedImage(string url) =>
        Uri.TryCreate(url, UriKind.Absolute, out Uri? uri) && uri.Scheme == Uri.UriSchemeHttps &&
        ImageHosts.Contains(uri.Host, StringComparer.OrdinalIgnoreCase);

    /// <summary>行内的 HTML 标签：img 换成说明文字，br 换行，其余去掉只留文字。</summary>
    private static string StripInlineHtml(string s) => HtmlTag.Replace(s, m =>
    {
        string tag = m.Value;
        if (tag.StartsWith("<img", StringComparison.OrdinalIgnoreCase)) return ImageFromTag(tag).Alt;
        if (tag.StartsWith("<br", StringComparison.OrdinalIgnoreCase)) return "\n";
        return "";
    });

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

    /// <summary>行内格式。段落中间的图片只留说明文字，不加载；HTML 标签去掉；反斜杠转义按字面显示。</summary>
    public static IReadOnlyList<Span> Inline(string s)
    {
        var spans = new List<Span>();
        ParseInline(StripInlineHtml(s), new Style(false, false, null), spans);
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

    /// <summary>Suzu IME v1.8.0 的发布说明原文，供预览与单测使用（与 macOS ReleaseNotes.sample 相同）。</summary>
    public const string Sample = """
Suzu 1.8.0 迎来新一轮 AI 推理性能优化，在降低输入延迟的同时进一步减少内存占用。Windows 版新增实验性 GPU 加速，桌面端完善快捷键自定义与中英混输功能，三端同步改善误触纠错、隐私保护及设置体验。

本次更新同步覆盖 Android、macOS 与 Windows 三端。

## 新增

- **GPU 加速（实验性）**（Windows）：支持使用独立显卡加速 AI 推理，进一步降低输入延迟。需要至少 1 GB 显存的独立显卡，默认关闭，可在“AI 与排序”中开启。加速效果不佳时将自动切换至 CPU。
- **中英混输模式**（macOS、Windows）：提供关闭、仅大写开头及大小写三种识别模式，兼顾英文输入体验与拼音识别准确率。
- **模糊音排序调节**：支持单独调整模糊音候选的排序优先级，进一步适应个人发音与输入习惯。
- **快捷键自定义**（macOS、Windows）：新增中英标点、简繁切换、AI 排序开关及方案菜单的快捷键设置，支持快捷键冲突检测。
- **托盘快捷操作**（Windows）：可直接通过系统托盘切换中英文、简繁体、标点及 AI 排序状态。
- **应用内更新说明**：检查到新版本时，可直接在应用内查看完整的更新内容。

## 性能优化

进一步优化三端的 CPU 推理性能与内存占用，并为 Windows 版引入 GPU 加速。

以下为 Windows 版联合推理模式的实测结果：

| 优化项目 | 优化前 | 优化后 | 降幅 |
| --- | ---: | ---: | ---: |
| CPU 末键延迟（P50） | 14.1 ms | 9.4 ms | 33% |
| CPU 末键延迟（P99） | 63 ms | 36 ms | 43% |
| CPU 私有内存占用 | 218 MB | 103 MB | 53% |
| GPU 末键延迟（P50） | 13.5 ms | 6.3 ms | 53% |
| GPU 末键延迟（P99） | 63.3 ms | 16.8 ms | 73% |

测试设备：AMD Ryzen 7 9700X、NVIDIA GeForce RTX 5070。CPU 优化与 GPU 加速采用各自的对照基线，实际提升幅度因设备而异。

## 改进

- **隐私保护**：在密码框、无痕模式等受限输入场景中暂停学习个人输入习惯，避免影响其他输入场景的候选排序。
- **误触纠错**：优化纠错候选的生成与排序策略，减少输入过程中的错误纠正。
- **设置体验**：统一三端的功能名称、说明及排序参数行为，使跨平台使用体验更加一致。
- **AI 启动体验**：优化模型预热与纠错初始化流程，提升启动阶段的稳定性。

## 修复

- 修复 Windows 版部分输入法快捷键无法正常使用的问题。
- 修复 Windows 版简繁切换无法正常使用的问题。
- 修复桌面端未安装语法模型时反复产生错误日志的问题。
- 修复自定义模糊音排序参数被意外重置及 macOS 设置显示不同步的问题。
- 修复部分模糊音候选排序异常的问题。
- 修复部分场景下英文候选错误占据中文候选首位的问题。
- 修复部分选词后退格时，候选高亮位置及组字内容异常的问题。
- 修复 macOS 版取消更新下载后出现异常提示的问题。
- 修复 macOS 版候选栏的内存泄漏问题。

## 使用与升级说明

**桌面端混输模式**

新安装默认使用“仅大写开头”模式，已有用户升级后保留原有的大小写识别行为，可在设置中自行调整。

**模型缓存**

首次运行时将生成约 100 MB 的本地推理优化缓存，用于提升后续推理性能。缓存删除后会自动重建。

---

## 下载

| 平台 | 版本 | 安装包 |
| --- | --- | --- |
| Android | v1.8.0 | APK（arm64 / i8mm） |
| macOS | v0.5.0（预览版） | PKG（Apple Silicon） |
| Windows | v0.4.0（预览版） | EXE（x64） |

系统要求、版本选择及安装方法请参阅 [README](https://github.com/1zumiii/suzu-ime#快速开始)。
""";
}
