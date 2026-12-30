using System.Net;
using System.Net.Sockets;

namespace SuzuSettings.Services.Offline;

/// <summary>WebDAV 地址的规则（ime-303），照 macOS 的 RemoteAddress.swift：补全、来源、内网判断、拼网址。</summary>
public static class RemoteAddress
{
    /// <summary>用户的目录下固定用这个文件夹。</summary>
    public const string Folder = "Suzu";

    /// <summary>把用户填的地址整理成 https://主机/路径/。没写协议时补 https。写着账号密码、查询参数或不是网址时返回 null。</summary>
    public static Uri? Normalize(string text)
    {
        string s = text.Trim();
        if (!s.Contains("://")) s = "https://" + s;
        int start = s.IndexOf("://", StringComparison.Ordinal) + 3;
        // Uri 会先把 .. 和反斜杠化简掉，所以在原文上检查
        if (s.IndexOfAny(['?', '#', '\\']) >= 0) return null;
        int slash = s.IndexOf('/', start);
        string authority = slash < 0 ? s[start..] : s[start..slash];
        if (authority.Length == 0 || authority.Contains('%') || authority.Contains('@')) return null;
        if (!IsHost(SplitAuthority(authority).Host)) return null;
        if (slash >= 0 && Segments(s[slash..]) == null) return null;
        if (!s.EndsWith('/')) s += "/";
        return Uri.TryCreate(s, UriKind.Absolute, out Uri? u) && IsHttp(u) && u.Host.Length > 0 ? u : null;
    }

    /// <summary>主机名的每一段只能有文字、数字、连字符和下划线。Uri 自己不查逗号之类的符号。方括号里的 IPv6 交给 Uri 判断。</summary>
    private static bool IsHost(string host) =>
        host.StartsWith('[') || (host.EndsWith('.') ? host[..^1] : host).Split('.').All(l => l.Length > 0 && l.All(IsHostChar));

    private static bool IsHostChar(char c) => char.IsAsciiLetterOrDigit(c) || c is '-' or '_' ||
        (c > 127 && !char.IsPunctuation(c) && !char.IsSymbol(c) && !char.IsWhiteSpace(c) && !char.IsControl(c));

    /// <summary>边输入边查：主机部分第一个不能用的字符，没有时为 null。没写完的地址不算错。</summary>
    public static char? BadCharacter(string text)
    {
        string s = text.Trim();
        var (start, end) = Authority(s);
        foreach (char c in s[start..end])
            if (!IsHostChar(c) && c is not ('.' or ':' or '[' or ']')) return c;
        foreach (char c in s[end..])
            if (c is '?' or '#' or '\\') return c;
        return null;
    }

    /// <summary>界面上端口单独一格：把地址里写着的端口拿出来。没写时 Port 为空。</summary>
    public static (string Address, string Port) SplitPort(string text)
    {
        string s = text.Trim();
        var (start, end) = Authority(s);
        var (host, port) = SplitAuthority(s[start..end]);
        return port.Length > 0 && port.All(char.IsAsciiDigit) ? (s[..start] + host + s[end..], port) : (s, "");
    }

    /// <summary>把端口放回主机后面。地址里已经写着端口时以地址为准。</summary>
    public static string JoinPort(string address, string port)
    {
        string s = address.Trim();
        var (start, end) = Authority(s);
        return port.Length == 0 || start == end || SplitAuthority(s[start..end]).Port.Length > 0 ? s : $"{s[..end]}:{port}{s[end..]}";
    }

    public static bool IsPort(string text) => int.TryParse(text, out int n) && n is >= 1 and <= 65535;

    private static (int Start, int End) Authority(string s)
    {
        int at = s.IndexOf("://", StringComparison.Ordinal), start = at < 0 ? 0 : at + 3;
        int end = s.IndexOfAny(['/', '?', '#', '\\'], start);
        return (start, end < 0 ? s.Length : end);
    }

    private static (string Host, string Port) SplitAuthority(string authority)
    {
        int colon = authority.LastIndexOf(':');
        return colon > authority.LastIndexOf(']') ? (authority[..colon], authority[(colon + 1)..]) : (authority, "");
    }

    public static bool IsHttp(Uri u) => u.Scheme == Uri.UriSchemeHttps || u.Scheme == Uri.UriSchemeHttp;

    /// <summary>只写了主机和端口。</summary>
    public static bool IsBare(Uri u) => u.AbsolutePath == "/";

    /// <summary>同步目录的网址：用户的地址加上固定的文件夹。照着界面上的完整网址填的，不再多加一层。</summary>
    public static Uri Root(Uri b) => Segments(b.AbsolutePath)?.LastOrDefault() == Folder ? b : new Uri(b, Folder + "/");

    /// <summary>从根目录和未编码的路径段拼出网址，逐段编码。段不合法时返回 null。</summary>
    public static Uri? Url(Uri root, IReadOnlyList<string> path, bool directory)
    {
        string p = root.AbsoluteUri;
        if (!p.EndsWith('/')) p += "/";
        for (int i = 0; i < path.Count; i++)
        {
            string s = path[i];
            if (s is "" or "." or ".." || s.Contains('/') || s.Contains('\0')) return null;
            p += Uri.EscapeDataString(s) + (i + 1 < path.Count || directory ? "/" : "");
        }
        return new Uri(p);
    }

    /// <summary>协议、主机和端口都相同才算同一来源。</summary>
    public static string Origin(Uri u) => $"{u.Scheme}://{u.Host.ToLowerInvariant()}:{u.Port}";

    /// <summary>同一来源，而且在根目录以内。带编码过的斜杠的一律不算。</summary>
    public static bool IsInside(Uri u, Uri root)
    {
        if (Origin(u) != Origin(root)) return false;
        List<string>? a = Segments(u.AbsolutePath), r = Segments(root.AbsolutePath);
        return a != null && r != null && a.Count >= r.Count && a.Take(r.Count).SequenceEqual(r);
    }

    /// <summary>还原后的路径段，忽略多余的斜杠。</summary>
    private static List<string>? Segments(string path)
    {
        var result = new List<string>();
        foreach (string raw in path.Split('/', StringSplitOptions.RemoveEmptyEntries))
        {
            string s = Uri.UnescapeDataString(raw);
            if (s is "." or ".." || s.Contains('/') || s.Contains('\\')) return null;
            result.Add(s);
        }
        return result;
    }

    // ------------------------------------------------------------------ 内网

    /// <summary>是不是直接写成 IP 的地址。只认标准写法，三段或整个数字的写法不算。</summary>
    public static IPAddress? ParseIp(string text)
    {
        string s = text.StartsWith('[') && text.EndsWith(']') ? text[1..^1] : text;
        if (!IPAddress.TryParse(s, out IPAddress? ip)) return null;
        return ip.AddressFamily == AddressFamily.InterNetwork && ip.ToString() != s ? null : ip;
    }

    /// <summary>只有本机能连的地址，发给别的设备没有用。</summary>
    public static bool IsLoopback(Uri u) => u.Host.Equals("localhost", StringComparison.OrdinalIgnoreCase) ||
        (ParseIp(u.Host) is { } ip && IPAddress.IsLoopback(ip.IsIPv4MappedToIPv6 ? ip.MapToIPv4() : ip));

    /// <summary>本机或局域网的地址。</summary>
    public static bool IsLocal(IPAddress ip)
    {
        if (ip.IsIPv4MappedToIPv6) ip = ip.MapToIPv4();
        if (IPAddress.IsLoopback(ip)) return true;
        byte[] b = ip.GetAddressBytes();
        if (ip.AddressFamily == AddressFamily.InterNetwork)
            return b[0] == 10 || (b[0] == 192 && b[1] == 168) || (b[0] == 169 && b[1] == 254) || (b[0] == 172 && b[1] is >= 16 and <= 31);
        return (b[0] & 0xFE) == 0xFC || (b[0] == 0xFE && (b[1] & 0xC0) == 0x80);
    }

    /// <summary>
    /// 可以在用户允许后用 http 连的主机：直接写成内网 IP、本机，或 .local 名称。
    /// 其他域名可能解析到公网，密码会明文发出去。
    /// </summary>
    public static bool MayUseHttp(string host)
    {
        if (ParseIp(host) is { } ip) return IsLocal(ip);
        string h = host.ToLowerInvariant();
        return h == "localhost" || h.EndsWith(".local") || h.EndsWith(".local.");
    }

    /// <summary>查出来的地址都是内网或本机。</summary>
    public static bool AllLocal(IReadOnlyCollection<IPAddress> found) => found.Count > 0 && found.All(IsLocal);

    public static IPAddress[] Resolve(string host)
    {
        try
        {
            return Dns.GetHostAddresses(host);
        }
        catch (Exception e) when (e is SocketException or ArgumentException)
        {
            return [];
        }
    }
}
