using System.IO;
using System.Text;

namespace SuzuSettings.Services;

/// <summary>一行候选映射：键（拼音或词）与候选（多个用空格隔开）。</summary>
public sealed record CandidateMapping(string Key, string Candidates);

/// <summary>
/// 候选映射（用户目录下的 emoji_custom.txt），与 Mac、安卓同一格式：每行“键&lt;Tab&gt;候选”。
/// 键全是字母时按拼音匹配输入（统一转成小写、去掉空格和隔音符），否则按词匹配候选。
/// 输入法的 emoji_defer_filter 按文件大小与修改时间重读，保存后几秒内生效，不用重新部署。
/// </summary>
public static class CandidateMappingStore
{
    public const string FileName = "emoji_custom.txt";

    private const string Header =
        "# 候选映射：每行“键<Tab>候选”，候选可以是表情或任意文字，多个用空格隔开。键全是小写字母时按拼音匹配输入，否则按词匹配候选。\n";

    /// <summary>规范化键；空、含 Tab 或换行时返回 null。</summary>
    public static string? NormalizeKey(string? raw)
    {
        string s = (raw ?? "").Trim();
        if (s.Length == 0 || s.IndexOfAny(new[] { '\t', '\n', '\r' }) >= 0) return null;
        string letters = s.Replace("'", "").Replace(" ", "");
        if (letters.Length > 0 && letters.All(c => c is >= 'A' and <= 'Z' or >= 'a' and <= 'z'))
            return letters.ToLowerInvariant();
        return s;
    }

    /// <summary>规范化候选：按空白拆开再用单个空格连起来；没有候选或含 Tab 时返回 null。</summary>
    public static string? NormalizeCandidates(string? raw)
    {
        string s = raw ?? "";
        if (s.Contains('\t')) return null;
        string[] parts = s.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries);
        return parts.Length == 0 ? null : string.Join(' ', parts);
    }

    public static string PathIn(string userDir) => Path.Combine(userDir, FileName);

    /// <summary>
    /// 在文件现有内容上只改一条：old 为 null 表示新增，next 为 null 表示删除。
    /// 先按键和候选找原条目，找不到（期间被同步改过）再只按键找；编辑时都找不到就新增。
    /// 保存时以文件为准，页面打开期间同步进来的条目不会被旧列表覆盖，也就不会在下次同步时被当成删除。
    /// </summary>
    public static List<CandidateMapping> Apply(IReadOnlyList<CandidateMapping> current, CandidateMapping? old, CandidateMapping? next)
    {
        var list = current.ToList();
        int i = old == null ? -1 : list.IndexOf(old);
        if (i >= 0 || old == null)
        {
            if (next == null)
            {
                if (i >= 0) list.RemoveAt(i);
            }
            else if (i >= 0)
            {
                list[i] = next;
            }
            else
            {
                list.Add(next);
            }
            return list;
        }
        // 页面打开期间同步改过这一行：只撤掉页面上原有的候选，同步新加进来的候选留着
        i = list.FindIndex(m => m.Key == old.Key);
        if (i < 0)
        {
            if (next != null) list.Add(next);
            return list;
        }
        static string[] Split(string s) => s.Split(' ', StringSplitOptions.RemoveEmptyEntries);
        var gone = new HashSet<string>(Split(old.Candidates));
        string[] wanted = next != null && next.Key == old.Key ? Split(next.Candidates) : Array.Empty<string>();
        var kept = Split(list[i].Candidates).Where(c => !gone.Contains(c) && !wanted.Contains(c)).ToList();
        var merged = wanted.Concat(kept).ToList();
        if (merged.Count == 0) list.RemoveAt(i);
        else list[i] = new CandidateMapping(old.Key, string.Join(" ", merged));
        if (next != null && next.Key != old.Key) list.Add(next);
        return list;
    }

    /// <summary>读出全部映射；文件不存在时为空表。跳过注释、空行和格式不对的行。</summary>
    public static List<CandidateMapping> Load(string userDir)
    {
        var list = new List<CandidateMapping>();
        string path = PathIn(userDir);
        if (!File.Exists(path)) return list;
        foreach (string rawLine in File.ReadAllLines(path, Encoding.UTF8))
        {
            string trimmed = rawLine.Trim();
            if (trimmed.Length == 0 || trimmed.StartsWith('#')) continue;
            int tab = rawLine.IndexOf('\t');
            if (tab < 0) continue;
            string k = rawLine[..tab].Trim();
            string v = rawLine[(tab + 1)..].Trim();
            if (k.Length > 0 && v.Length > 0) list.Add(new CandidateMapping(k, v));
        }
        return list;
    }

    /// <summary>
    /// 写回全部映射（键和候选都为空的行忽略），返回写入的行数。
    /// 有一行只填了一半或含 Tab、换行时抛 <see cref="ArgumentException"/>，文件不动。
    /// </summary>
    public static int Save(string userDir, IEnumerable<CandidateMapping> entries)
    {
        var sb = new StringBuilder(Header);
        int n = 0;
        foreach (CandidateMapping e in entries)
        {
            if (string.IsNullOrWhiteSpace(e.Key) && string.IsNullOrWhiteSpace(e.Candidates)) continue;
            string? k = NormalizeKey(e.Key);
            string? v = NormalizeCandidates(e.Candidates);
            if (k == null || v == null) throw new ArgumentException("每一行都要有键和候选，且不能含 Tab 或换行");
            sb.Append(k).Append('\t').Append(v).Append('\n');
            n++;
        }
        Directory.CreateDirectory(userDir);
        string path = PathIn(userDir);
        string tmp = path + ".tmp";
        File.WriteAllText(tmp, sb.ToString(), new UTF8Encoding(false));
        File.Move(tmp, path, overwrite: true);
        return n;
    }
}
