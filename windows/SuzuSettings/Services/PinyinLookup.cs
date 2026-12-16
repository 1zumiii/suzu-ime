using System.IO;
using System.Text;

namespace SuzuSettings.Services;

/// <summary>
/// 造词工坊的自动注音（Mac 用系统的 mandarinToLatin，Windows 没有对应能力）。
/// 读安装目录里白霜方案自带的字表 cn_dicts/8105.dict.yaml 与词表 cn_dicts/base.dict.yaml：
/// 整词先查词表（区分“银行”“行走”这类多音字），再按最长词匹配，剩下的字取字表里权重最高的读音。
/// 结果是 Rime 全拼，音节间用空格分隔，ü 写作 v，与 Mac 一致。查不到的字返回空串，由用户手填读音。
/// </summary>
public sealed class PinyinLookup
{
    private const int MaxWordChars = 4;

    private readonly Dictionary<string, (string Reading, long Weight)> _chars = new(StringComparer.Ordinal);
    private readonly Dictionary<string, (string Reading, long Weight)> _words = new(StringComparer.Ordinal);

    public bool IsEmpty => _chars.Count == 0;

    public static PinyinLookup Empty { get; } = new();

    /// <summary>从字表、词表文本建立（单测用）。</summary>
    public static PinyinLookup FromText(string charDictText, string? wordDictText = null)
    {
        var lookup = new PinyinLookup();
        lookup.Load(new StringReader(charDictText), words: false);
        if (wordDictText != null) lookup.Load(new StringReader(wordDictText), words: true);
        return lookup;
    }

    /// <summary>在共享数据目录里找字表、词表；都找不到时返回 <see cref="Empty"/>。</summary>
    public static PinyinLookup LoadFrom(IEnumerable<string> sharedDirs)
    {
        foreach (string dir in sharedDirs.Where(d => !string.IsNullOrWhiteSpace(d)).Distinct(StringComparer.OrdinalIgnoreCase))
        {
            string charPath = Path.Combine(dir, "cn_dicts", "8105.dict.yaml");
            if (!File.Exists(charPath)) continue;
            var lookup = new PinyinLookup();
            try
            {
                using (var r = new StreamReader(charPath, Encoding.UTF8)) lookup.Load(r, words: false);
                string wordPath = Path.Combine(dir, "cn_dicts", "base.dict.yaml");
                if (File.Exists(wordPath))
                {
                    using var r = new StreamReader(wordPath, Encoding.UTF8);
                    lookup.Load(r, words: true);
                }
            }
            catch (IOException)
            {
                continue;
            }
            if (!lookup.IsEmpty) return lookup;
        }
        return Empty;
    }

    private void Load(TextReader reader, bool words)
    {
        bool body = false;
        string? line;
        while ((line = reader.ReadLine()) != null)
        {
            if (!body)
            {
                // Rime 词典的 YAML 头以单独一行 ... 结束；没有头的文本（单测）直接当正文
                if (line == "...") { body = true; continue; }
                if (line.Contains('\t') && !line.StartsWith('#') && !line.StartsWith(' ')) body = true;
                else continue;
            }
            if (line.Length == 0 || line[0] == '#') continue;
            string[] cols = line.Split('\t');
            if (cols.Length < 2) continue;
            string text = cols[0], reading = cols[1].Trim();
            if (text.Length == 0 || reading.Length == 0) continue;
            long weight = cols.Length >= 3 && long.TryParse(cols[2].Trim().TrimEnd('%'), out long w) ? w : 0;
            int n = Models.WorkshopRule.Chars(text).Count;
            if (words ? n < 2 || n > MaxWordChars : n != 1) continue;
            var map = words ? _words : _chars;
            if (!map.TryGetValue(text, out var cur) || weight > cur.Weight) map[text] = (reading, weight);
        }
    }

    /// <summary>把中文转成空格分隔的全拼；有字查不到时返回空串。</summary>
    public string Auto(string text)
    {
        string trimmed = text.Trim();
        if (trimmed.Length == 0 || IsEmpty) return "";
        List<string> chars = Models.WorkshopRule.Chars(trimmed);
        var syllables = new List<string>();
        int i = 0;
        while (i < chars.Count)
        {
            string c = chars[i];
            if (c.Length == 1 && c[0] < 128)
            {
                // 夹在中文里的拉丁字母、数字原样作为一个音节，空白与标点跳过
                var sb = new StringBuilder();
                while (i < chars.Count && chars[i].Length == 1 && chars[i][0] < 128)
                {
                    char ch = chars[i][0];
                    if (char.IsLetter(ch)) sb.Append(char.ToLowerInvariant(ch));
                    else if (sb.Length > 0) { syllables.Add(sb.ToString()); sb.Clear(); }
                    i++;
                }
                if (sb.Length > 0) syllables.Add(sb.ToString());
                continue;
            }
            bool matched = false;
            for (int len = Math.Min(MaxWordChars, chars.Count - i); len >= 2; len--)
            {
                string w = string.Concat(chars.Skip(i).Take(len));
                if (_words.TryGetValue(w, out var hit))
                {
                    syllables.AddRange(hit.Reading.Split(' ', StringSplitOptions.RemoveEmptyEntries));
                    i += len;
                    matched = true;
                    break;
                }
            }
            if (matched) continue;
            if (_chars.TryGetValue(c, out var ch1))
            {
                syllables.Add(ch1.Reading);
            }
            else if (char.IsPunctuation(c, 0) || char.IsWhiteSpace(c, 0) || char.IsSymbol(c, 0))
            {
                // 中文标点不发音
            }
            else
            {
                return "";
            }
            i++;
        }
        return string.Join(" ", syllables.Select(s => s.Replace("ü", "v")));
    }
}
