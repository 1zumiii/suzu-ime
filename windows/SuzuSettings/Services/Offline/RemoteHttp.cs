using System.Net;
using System.Net.Security;
using System.Net.Sockets;
using System.Text;

namespace SuzuSettings.Services.Offline;

public sealed record RemoteRequest(string Method, IReadOnlyList<string> Path, bool Directory = false,
    IReadOnlyList<(string Name, string Value)>? Headers = null, byte[]? Body = null);

/// <summary>Error 为 remote::Error 的代号，收到响应时为空。</summary>
public sealed record RemoteResponse(int Status, string Error, IReadOnlyList<(string Name, string Value)> Headers, byte[] Body)
{
    public static RemoteResponse Fail(string error) => new(0, error, [], []);
    public string? Header(string name) => Headers.Where(h => h.Name.Equals(name, StringComparison.OrdinalIgnoreCase)).Select(h => h.Value).FirstOrDefault();
}

public sealed record RemoteHttpOptions
{
    /// <summary>多久没有收发就算断开。</summary>
    public TimeSpan IdleTimeout { get; init; } = TimeSpan.FromSeconds(30);
    public TimeSpan TotalTimeout { get; init; } = TimeSpan.FromSeconds(600);
    public int FileLimit { get; init; } = 64 << 20;
    public int ListLimit { get; init; } = 8 << 20;
    /// <summary>为 null 时用系统的代理设置。只用于测试。</summary>
    public IWebProxy? Proxy { get; init; }
    public Func<string, IPAddress[]> Resolve { get; init; } = RemoteAddress.Resolve;
}

/// <summary>
/// 搬运用的 HTTP（ime-303），照 macOS 的 RemoteHTTP.swift。适配器只给出方法和路径，网址、账号和跳转都由这里处理，
/// 规则见 docs/design/webdav-sync.md 第 4 节。不写缓存和 Cookie，不自动重试，也不记日志。
/// Send 会阻塞，在后台线程调用，一次只发一个请求。
/// </summary>
public sealed class RemoteHttp : IDisposable
{
    private const int MaxRedirects = 5;

    private readonly Uri _root;
    private readonly string? _login;
    private readonly bool _allowsHttp;
    private readonly RemoteHttpOptions _options;
    private readonly HttpMessageInvoker _secure;
    private readonly HttpMessageInvoker _plain;      // 不走代理。明文的内网请求不能经过别的机器
    private readonly CancellationTokenSource _stop = new();
    private volatile bool _badCertificate;

    private sealed class UntrustedException : Exception;

    /// <param name="root">同步目录。</param>
    /// <param name="account">为 null 时不登录。</param>
    /// <param name="allowsHttp">用户允许了用 http 连内网。</param>
    public RemoteHttp(Uri root, string? account, string password, bool allowsHttp, RemoteHttpOptions? options = null)
    {
        _root = root;
        _allowsHttp = allowsHttp;
        _options = options ?? new RemoteHttpOptions();
        _login = account == null ? null : "Basic " + Convert.ToBase64String(Encoding.UTF8.GetBytes($"{account}:{password}"));
        SocketsHttpHandler secure = Handler();
        if (_options.Proxy != null) secure.Proxy = _options.Proxy;
        // 证书按系统是否信任处理，这里只记下是不是因为它没连上
        secure.SslOptions.RemoteCertificateValidationCallback = (_, _, _, errors) =>
        {
            if (errors != SslPolicyErrors.None) _badCertificate = true;
            return errors == SslPolicyErrors.None;
        };
        _secure = new HttpMessageInvoker(secure);
        SocketsHttpHandler plain = Handler();
        plain.UseProxy = false;
        plain.ConnectCallback = ConnectLocalAsync;
        _plain = new HttpMessageInvoker(plain);
    }

    private static SocketsHttpHandler Handler() => new()
    {
        AllowAutoRedirect = false,
        UseCookies = false,
        AutomaticDecompression = DecompressionMethods.None,
        ResponseHeaderEncodingSelector = (_, _) => Encoding.UTF8,
    };

    /// <summary>名称先查成地址，核对过再连这个地址，免得密码明文发到外面。Host 仍是原来的名称。</summary>
    private async ValueTask<Stream> ConnectLocalAsync(SocketsHttpConnectionContext context, CancellationToken cancel)
    {
        string host = context.DnsEndPoint.Host;
        IPAddress[] found = RemoteAddress.ParseIp(host) is { } ip ? [ip] : await Task.Run(() => _options.Resolve(host), cancel);
        if (found.Length == 0) throw new SocketException((int)SocketError.HostNotFound);
        if (!RemoteAddress.AllLocal(found)) throw new UntrustedException();
        var socket = new Socket(SocketType.Stream, ProtocolType.Tcp) { NoDelay = true };
        try
        {
            await socket.ConnectAsync(found, context.DnsEndPoint.Port, cancel);
            return new NetworkStream(socket, ownsSocket: true);
        }
        catch
        {
            socket.Dispose();
            throw;
        }
    }

    public bool IsCancelled => _stop.IsCancellationRequested;

    /// <summary>正在发的请求立刻结束，之后的也不再发。</summary>
    public void Cancel() => _stop.Cancel();

    public void Dispose()
    {
        _secure.Dispose();
        _plain.Dispose();
    }

    public RemoteResponse Send(RemoteRequest r)
    {
        if (RemoteAddress.Url(_root, r.Path, r.Directory) is not { } url) return RemoteResponse.Fail("bad_address");
        bool own = true;   // 还在自己的目录里。离开过就不再带账号，跳回来也不带
        for (int i = 0; i <= MaxRedirects; i++)
        {
            RemoteResponse o = Task.Run(() => FetchAsync(url, r, own)).GetAwaiter().GetResult();
            if (o.Status is not (301 or 302 or 303 or 307 or 308) || o.Header("Location") is not { } to) return o;
            if (Redirect(to, url, r.Method, o.Status, own, _root, _options.Resolve) is not { } next) return RemoteResponse.Fail("untrusted");
            (url, own) = next;
        }
        return RemoteResponse.Fail("untrusted");
    }

    /// <summary>
    /// 能不能跟着跳转，跳过去还带不带账号。不允许时返回 null。
    /// 离开自己的目录只限 GET；不能从 https 降到 http；用户填的是公网地址时，不能被带到本机或内网去。
    /// </summary>
    public static (Uri Url, bool Own)? Redirect(string location, Uri from, string method, int status, bool own, Uri root,
        Func<string, IPAddress[]> resolve)
    {
        if (!Uri.TryCreate(from, location, out Uri? next) || !RemoteAddress.IsHttp(next) || next.Host.Length == 0 || next.UserInfo.Length > 0 ||
            (from.Scheme == Uri.UriSchemeHttps && next.Scheme == Uri.UriSchemeHttp)) return null;
        if (own && RemoteAddress.IsInside(next, root))
            return method == "GET" || status is 307 or 308 ? (next, true) : null;
        bool Local(Uri u)
        {
            if (RemoteAddress.MayUseHttp(u.Host)) return true;
            return RemoteAddress.ParseIp(u.Host) == null && resolve(u.Host).Any(RemoteAddress.IsLocal);
        }
        return method == "GET" && (RemoteAddress.Origin(next) == RemoteAddress.Origin(root) || !Local(next) || Local(root)) ? (next, false) : null;
    }

    private async Task<RemoteResponse> FetchAsync(Uri url, RemoteRequest r, bool own)
    {
        bool plain = url.Scheme == Uri.UriSchemeHttp;
        if (plain && (!_allowsHttp || !RemoteAddress.MayUseHttp(url.Host))) return RemoteResponse.Fail("untrusted");
        if (IsCancelled) return RemoteResponse.Fail("cancelled");
        using var total = new CancellationTokenSource(_options.TotalTimeout);
        using var idle = CancellationTokenSource.CreateLinkedTokenSource(_stop.Token, total.Token);
        void Alive() => idle.CancelAfter(_options.IdleTimeout);
        Alive();
        _badCertificate = false;
        try
        {
            using var q = new HttpRequestMessage(new HttpMethod(r.Method), url);
            if (r.Body is { Length: > 0 } || r.Method == "PUT") q.Content = new WatchedContent(r.Body ?? [], Alive);
            foreach ((string name, string value) in r.Headers ?? [])
            {
                if (name.ToLowerInvariant() is "authorization" or "cookie" or "host") continue;
                if (!q.Headers.TryAddWithoutValidation(name, value)) q.Content?.Headers.TryAddWithoutValidation(name, value);
            }
            q.Headers.TryAddWithoutValidation("User-Agent", "Suzu");
            if (own && _login != null) q.Headers.TryAddWithoutValidation("Authorization", _login);

            using HttpResponseMessage a = await (plain ? _plain : _secure).SendAsync(q, idle.Token);
            Alive();
            int limit = r.Method == "GET" ? _options.FileLimit : _options.ListLimit;
            if (a.Content.Headers.ContentLength > limit) return RemoteResponse.Fail("other");
            var body = new MemoryStream();
            await using (Stream s = await a.Content.ReadAsStreamAsync(idle.Token))
            {
                var chunk = new byte[65536];
                int n;
                while ((n = await s.ReadAsync(chunk, idle.Token)) > 0)
                {
                    Alive();
                    if (body.Length + n > limit) return RemoteResponse.Fail("other");
                    body.Write(chunk, 0, n);
                }
            }
            var headers = a.Headers.NonValidated.Concat(a.Content.Headers.NonValidated).Select(h => (h.Key, h.Value.ToString())).ToList();
            return IsCancelled ? RemoteResponse.Fail("cancelled") : new RemoteResponse((int)a.StatusCode, "", headers, body.ToArray());
        }
        catch (Exception e) when (e is OperationCanceledException or HttpRequestException or IOException or SocketException or UntrustedException)
        {
            if (IsCancelled) return RemoteResponse.Fail("cancelled");
            for (Exception? x = e; x != null; x = x.InnerException)
                if (x is UntrustedException) return RemoteResponse.Fail("untrusted");
            return RemoteResponse.Fail(_badCertificate ? "untrusted" : "network");
        }
    }

    /// <summary>分段发出，每段都算有动静：上传大文件时不会因为等答复太久而算断开。</summary>
    private sealed class WatchedContent(byte[] data, Action alive) : HttpContent
    {
        protected override Task SerializeToStreamAsync(Stream stream, TransportContext? context) => SerializeToStreamAsync(stream, context, default);

        protected override async Task SerializeToStreamAsync(Stream stream, TransportContext? context, CancellationToken cancel)
        {
            for (int at = 0; at < data.Length; at += 65536)
            {
                await stream.WriteAsync(data.AsMemory(at, Math.Min(65536, data.Length - at)), cancel);
                alive();
            }
        }

        protected override bool TryComputeLength(out long length)
        {
            length = data.Length;
            return true;
        }
    }
}

/// <summary>用户只写了主机时，不带账号试几个常见的位置。</summary>
public static class RemoteFinder
{
    private static readonly RemoteHttpOptions Quick = new() { IdleTimeout = TimeSpan.FromSeconds(8) };

    /// <summary>只写了主机，或没写协议而主机在内网时才需要找。其余的照用户写的来。</summary>
    public static bool Needed(string text) =>
        RemoteAddress.Normalize(text) is { } url && (RemoteAddress.IsBare(url) || (!text.Contains("://") && RemoteAddress.MayUseHttp(url.Host)));

    /// <summary>找到时 Url 不为 null，否则 Error 是 remote::Error 的代号。要试好几个，所以每个只等一小会儿。</summary>
    public static (Uri? Url, string Error) Find(string text, RemoteHttpOptions? options = null)
    {
        if (RemoteAddress.Normalize(text) is not { } url) return (null, "bad_address");
        var tries = new List<Uri> { url };
        // 只有 http 能连上时，界面再问用户允不允许
        if (!text.Contains("://") && RemoteAddress.MayUseHttp(url.Host) && RemoteAddress.Normalize("http://" + text.Trim()) is { } plain) tries.Add(plain);
        string why = "network";
        foreach (Uri b in tries)
        {
            using var http = new RemoteHttp(b, null, "", allowsHttp: true, options ?? Quick);
            string[][] places = RemoteAddress.IsBare(b) ? [[], ["dav"], ["webdav"], ["remote.php", "webdav"]] : [[]];
            foreach (string[] path in places)
            {
                RemoteResponse r = http.Send(new RemoteRequest("PROPFIND", path, true, [("Depth", "0")]));
                if (r.Status == 0)
                {
                    why = r.Error;
                    break;
                }
                if (r.Status is 207 or 401) return (RemoteAddress.Url(b, path, true), "");
                why = "bad_address";
            }
            if (why == "untrusted") break;
        }
        return (null, why);
    }
}
