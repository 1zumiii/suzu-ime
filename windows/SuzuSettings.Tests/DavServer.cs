using System.Net;
using System.Net.Security;
using System.Net.Sockets;
using System.Security.Cryptography.X509Certificates;
using System.Text;

namespace SuzuSettings.Tests;

/// <summary>测试用的 HTTP 服务，只监听 127.0.0.1 的随机端口，每个连接只答一次。照 macos/Tests/DavServer.swift。</summary>
internal sealed class TestServer : IDisposable
{
    public sealed record Request(string Method, string Target, Dictionary<string, string> Headers, byte[] Body)
    {
        public string? Header(string name) => Headers.GetValueOrDefault(name);
    }

    public sealed record Reply(int Status = 200, byte[]? Body = null)
    {
        public (string Name, string Value)[] Headers { get; init; } = [];
        public int? Length { get; init; }         // 声明的长度与实际不同，用来扮演中途断开
        public bool NoLength { get; init; }       // 不说长度，靠断开表示结束
        public bool Stall { get; init; }          // 不答话也不断开
        public bool HangUp { get; init; }         // 直接断开
        public static Reply With(int status, params (string, string)[] headers) => new(status) { Headers = headers };
    }

    private readonly TcpListener _listener = new(IPAddress.Loopback, 0);
    private readonly X509Certificate2? _certificate;
    private readonly List<Request> _seen = [];
    private readonly List<TcpClient> _held = [];
    private volatile Func<Request, Reply> _answer;

    public TestServer(Func<Request, Reply> answer, X509Certificate2? certificate = null)
    {
        _answer = answer;
        _certificate = certificate;
        _listener.Start();
        Port = ((IPEndPoint)_listener.LocalEndpoint).Port;
        _ = AcceptAsync();
    }

    public int Port { get; }
    public Request[] Requests { get { lock (_seen) return _seen.ToArray(); } }
    public void Reset(Func<Request, Reply> answer) { lock (_seen) _seen.Clear(); _answer = answer; }
    public Uri Url(string path) => new($"{(_certificate == null ? "http" : "https")}://127.0.0.1:{Port}{path}");

    public void Dispose()
    {
        _listener.Stop();
        lock (_held) foreach (TcpClient c in _held) c.Dispose();
    }

    private async Task AcceptAsync()
    {
        try
        {
            while (true)
            {
                TcpClient c = await _listener.AcceptTcpClientAsync();
                _ = Task.Run(() => ServeAsync(c));
            }
        }
        catch (Exception e) when (e is SocketException or ObjectDisposedException)
        {
        }
    }

    private async Task ServeAsync(TcpClient c)
    {
        bool hold = false;
        try
        {
            Stream s = c.GetStream();
            if (_certificate != null)
            {
                var tls = new SslStream(s);
                await tls.AuthenticateAsServerAsync(_certificate);
                s = tls;
            }
            var data = new MemoryStream();
            var chunk = new byte[65536];
            int head, need = 0;
            while (true)
            {
                head = data.GetBuffer().AsSpan(0, (int)data.Length).IndexOf("\r\n\r\n"u8);
                if (head >= 0) break;
                int n = await s.ReadAsync(chunk);
                if (n == 0) return;
                data.Write(chunk, 0, n);
            }
            string[] lines = Encoding.UTF8.GetString(data.GetBuffer(), 0, head).Split("\r\n");
            string[] first = lines[0].Split(' ');
            var headers = lines.Skip(1).Select(l => l.Split(':', 2)).ToDictionary(p => p[0].ToLowerInvariant(), p => p[1].Trim());
            if (headers.TryGetValue("content-length", out string? length)) need = int.Parse(length);
            while (data.Length < head + 4 + need)
            {
                int n = await s.ReadAsync(chunk);
                if (n == 0) return;
                data.Write(chunk, 0, n);
            }
            var r = new Request(first[0], first[1], headers, data.ToArray()[(head + 4)..]);
            lock (_seen) _seen.Add(r);
            Reply a = _answer(r);
            if (a.Stall)
            {
                hold = true;
                lock (_held) _held.Add(c);
                return;
            }
            if (a.HangUp) return;
            byte[] body = a.Body ?? [];
            var o = new StringBuilder($"HTTP/1.1 {a.Status} Test\r\nConnection: close\r\n");
            if (!a.NoLength) o.Append($"Content-Length: {a.Length ?? body.Length}\r\n");
            foreach ((string k, string v) in a.Headers) o.Append($"{k}: {v}\r\n");
            await s.WriteAsync(Encoding.UTF8.GetBytes(o + "\r\n"));
            await s.WriteAsync(body);
            await s.FlushAsync();
            c.Client.Shutdown(SocketShutdown.Send);
        }
        catch (Exception e) when (e is IOException or SocketException or ObjectDisposedException or System.Security.Authentication.AuthenticationException)
        {
        }
        finally
        {
            if (!hold) c.Dispose();
        }
    }
}

/// <summary>内存里的 WebDAV 目录，要登录。上级目录不存在时 PUT 返回 409。</summary>
internal sealed class DavFolder(string account, string password)
{
    private readonly string _login = "Basic " + Convert.ToBase64String(Encoding.UTF8.GetBytes($"{account}:{password}"));
    private readonly HashSet<string> _dirs = ["/dav/"];
    private readonly Dictionary<string, (byte[] Data, int Version)> _files = [];
    private int _version;

    public string[] Names { get { lock (_dirs) return _files.Keys.Select(k => k[(k.LastIndexOf('/') + 1)..]).Order().ToArray(); } }

    public TestServer.Reply Answer(TestServer.Request r)
    {
        if (r.Header("authorization") != _login) return TestServer.Reply.With(401, ("WWW-Authenticate", "Basic realm=\"test\""));
        string path = Uri.UnescapeDataString(r.Target), parent = path[..(path.TrimEnd('/').LastIndexOf('/') + 1)];
        lock (_dirs)
        {
            switch (r.Method)
            {
                case "MKCOL":
                    return new(_dirs.Contains(path) ? 405 : !_dirs.Contains(parent) ? 409 : _dirs.Add(path) ? 201 : 405);
                case "PROPFIND":
                    if (!_dirs.Contains(path)) return new(404);
                    static string Item(string href, string props) =>
                        $"<D:response><D:href>{Uri.EscapeDataString(href).Replace("%2F", "/")}</D:href><D:propstat><D:prop>{props}</D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response>";
                    string x = "<?xml version=\"1.0\"?><D:multistatus xmlns:D=\"DAV:\">" + Item(path, "<D:resourcetype><D:collection/></D:resourcetype>") +
                        string.Concat(_files.Where(f => f.Key.StartsWith(path)).Select(f => Item(f.Key, $"<D:resourcetype/><D:getetag>\"{f.Value.Version}\"</D:getetag>")));
                    return new(207, Encoding.UTF8.GetBytes(x + "</D:multistatus>")) { Headers = [("Content-Type", "application/xml")] };
                case "PUT":
                    if (!_dirs.Contains(parent)) return new(409);
                    _files[path] = (r.Body, ++_version);
                    return new(201);
                case "GET":
                    return _files.TryGetValue(path, out var f) ? new(200, f.Data) : new(404);
                case "DELETE":
                    return new(_files.Remove(path) ? 204 : 404);
                default:
                    return new(405);
            }
        }
    }
}
