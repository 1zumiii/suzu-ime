using System.Globalization;
using System.Security.Cryptography;
using System.Text;
using Org.BouncyCastle.Crypto.Parameters;
using Org.BouncyCastle.Crypto.Signers;

namespace SuzuSettings.Services;

/// <summary>
/// 官方作者验真（Mac ThemeVerification.swift）：只信内置公钥对外观包指纹的签名，不信包内自称的作者或认证字段。
/// <para>
/// 外观包指纹（v1，三端与画廊脚本共用，不依赖任何一端的 JSON 编码）：每行“包内路径 + 空格 + 该文件 SHA-256 十六进制”，
/// 文件为 appearance.json 与它引用的 skins/ 图片，按路径排序（序数比较）；第一行是 <c>suzu-theme-sig-v1</c>，
/// 各行以换行结尾，对整段 UTF-8 文本取 SHA-256。签名是官方 Ed25519 私钥对指纹十六进制串 UTF-8 字节的签名，
/// 放在包内 signature.txt（Base64），不计入指纹。
/// </para>
/// Mac 另有按 Swift JSONEncoder 输出算的旧指纹（contentDigest），只用来认出 Mac 本机升级前收入的外观，Windows 没有这类旧数据，不移植。
/// </summary>
public static class ThemeVerification
{
    public const string OfficialPublicKeyBase64 = "5IdJBExt2HtCR6Ua21qovgh4j5sNs4YjdrxnnbhMz30=";
    public const string OfficialAuthorName = "1zumiii";
    public const string SignatureFileName = "signature.txt";
    public const string DigestVersion = "suzu-theme-sig-v1";

    public static string Sha256Hex(ReadOnlySpan<byte> data) => Convert.ToHexString(SHA256.HashData(data)).ToLowerInvariant();

    /// <summary>外观包指纹。files 是包内路径（appearance.json、skins/…）到文件内容。</summary>
    public static string PackageDigest(IReadOnlyDictionary<string, byte[]> files)
    {
        var text = new StringBuilder(DigestVersion).Append('\n');
        // Swift 的 String 排序按 Unicode 标量比较；包内路径只含 ASCII（文件名校验过），序数比较结果相同
        foreach (string path in files.Keys.OrderBy(k => k, StringComparer.Ordinal))
        {
            text.Append(path).Append(' ').Append(Sha256Hex(files[path])).Append('\n');
        }
        return Sha256Hex(Encoding.UTF8.GetBytes(text.ToString()));
    }

    /// <summary>
    /// 文件夹里除 meta.json 和以点开头的文件、文件夹外全部文件的 SHA-256（相对路径用 / 分隔）。读不了时返回 null。
    /// </summary>
    public static Dictionary<string, string>? FolderHashes(string dir)
    {
        try
        {
            var outMap = new Dictionary<string, string>(StringComparer.Ordinal);
            foreach (string rel in ContentFiles(dir))
            {
                outMap[rel] = Sha256Hex(File.ReadAllBytes(Path.Combine(dir, rel.Replace('/', Path.DirectorySeparatorChar))));
            }
            return outMap;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            return null;
        }
    }

    /// <summary>文件夹里算作外观内容的文件（相对路径，/ 分隔），跳过 meta.json 与点开头的文件和文件夹（.thumbs、.verify.json）。</summary>
    public static IEnumerable<string> ContentFiles(string dir)
    {
        var stack = new Stack<string>();
        stack.Push("");
        while (stack.Count > 0)
        {
            string rel = stack.Pop();
            string full = rel.Length == 0 ? dir : Path.Combine(dir, rel.Replace('/', Path.DirectorySeparatorChar));
            foreach (string d in Directory.EnumerateDirectories(full))
            {
                string name = Path.GetFileName(d);
                if (name.StartsWith('.')) continue;
                if ((File.GetAttributes(d) & FileAttributes.ReparsePoint) != 0) continue;   // 不跟随链接
                stack.Push(rel.Length == 0 ? name : rel + "/" + name);
            }
            foreach (string f in Directory.EnumerateFiles(full))
            {
                string name = Path.GetFileName(f);
                if (name.StartsWith('.')) continue;
                string r = rel.Length == 0 ? name : rel + "/" + name;
                if (r == GalleryThemeMeta.FileName) continue;
                yield return r;
            }
        }
    }

    /// <summary>用内置公钥验证 signatureBase64 是否为 digestHex 的官方签名。</summary>
    public static bool VerifySignature(string? signatureBase64, string? digestHex)
    {
        if (string.IsNullOrWhiteSpace(signatureBase64) || string.IsNullOrEmpty(digestHex)) return false;
        try
        {
            byte[] pub = Convert.FromBase64String(OfficialPublicKeyBase64);
            byte[] sig = Convert.FromBase64String(signatureBase64.Trim());
            if (pub.Length != 32 || sig.Length != 64) return false;
            var signer = new Ed25519Signer();
            signer.Init(false, new Ed25519PublicKeyParameters(pub, 0));
            byte[] msg = Encoding.UTF8.GetBytes(digestHex);
            signer.BlockUpdate(msg, 0, msg.Length);
            return signer.VerifySignature(sig);
        }
        catch (FormatException)
        {
            return false;
        }
    }

    /// <summary>去掉控制字符与格式字符（含 U+202E 这类方向控制符），去掉首尾空白后截取前 40 个字符（按 Unicode 字形计）。</summary>
    public static string SanitizedAuthor(string? raw)
    {
        if (string.IsNullOrEmpty(raw)) return "";
        var sb = new StringBuilder(raw.Length);
        foreach (Rune r in raw.EnumerateRunes())
        {
            UnicodeCategory c = Rune.GetUnicodeCategory(r);
            if (c is UnicodeCategory.Control or UnicodeCategory.Format) continue;
            sb.Append(r.ToString());
        }
        string trimmed = sb.ToString().Trim();
        var e = StringInfo.GetTextElementEnumerator(trimmed);
        var outStr = new StringBuilder();
        int count = 0;
        while (count < 40 && e.MoveNext())
        {
            outStr.Append(e.GetTextElement());
            count++;
        }
        return outStr.ToString();
    }
}
