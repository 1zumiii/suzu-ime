using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace SuzuSettings.Services.Offline;

/// <summary>需要用户填写的一项，Kind 为 url、account、password 或 text。</summary>
public sealed record RemoteField(
    [property: JsonPropertyName("kind")] string Kind,
    [property: JsonPropertyName("key")] string Key,
    [property: JsonPropertyName("label")] string Label,
    [property: JsonPropertyName("preset")] string Preset,
    [property: JsonPropertyName("help_url")] string HelpUrl);

/// <summary>可用的一种服务，由适配器声明。</summary>
public sealed record RemoteAdapter(
    [property: JsonPropertyName("id")] string Id,
    [property: JsonPropertyName("name")] string Name,
    [property: JsonPropertyName("fields")] IReadOnlyList<RemoteField> Fields)
{
    private static readonly Lazy<IReadOnlyList<RemoteAdapter>> Loaded = new(RemoteBridge.Adapters);
    public static IReadOnlyList<RemoteAdapter> All => Loaded.Value;

    public RemoteField? Field(string kind) => Fields.FirstOrDefault(f => f.Kind == kind);
}

/// <summary>suzu_sync 目录里的小文件：写临时文件再改名。服务进程可能正在读，改名不成时等一下再试。</summary>
internal static class SyncFiles
{
    public static string Path(string userDir, string name) => System.IO.Path.Combine(userDir, "suzu_sync", name);

    public static T? Read<T>(string userDir, string name) where T : class
    {
        try
        {
            return JsonSerializer.Deserialize<T>(Retry(() => File.ReadAllText(Path(userDir, name))));
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException)
        {
            return null;
        }
    }

    public static void Write<T>(string userDir, string name, T value)
    {
        string path = Path(userDir, name), tmp = $"{path}.{Guid.NewGuid():N}.tmp";
        Directory.CreateDirectory(System.IO.Path.GetDirectoryName(path)!);
        File.WriteAllText(tmp, JsonSerializer.Serialize(value));
        try
        {
            Retry(() => { File.Move(tmp, path, overwrite: true); return 0; });
        }
        catch
        {
            File.Delete(tmp);
            throw;
        }
    }

    private static T Retry<T>(Func<T> body)
    {
        for (int i = 0; ; i++)
        {
            try
            {
                return body();
            }
            catch (Exception e) when (i < 10 && e is (IOException or UnauthorizedAccessException) and not (FileNotFoundException or DirectoryNotFoundException))
            {
                Thread.Sleep(20);
            }
        }
    }
}

/// <summary>本机用的服务，不含密码。存在 suzu_sync 里，不随设置备份和配置同步带走。</summary>
public sealed record RemoteService(
    [property: JsonPropertyName("service")] string Service,
    [property: JsonPropertyName("address")] string Address,          // 用户确认过的地址，不含同步用的文件夹
    [property: JsonPropertyName("account")] string Account,
    [property: JsonPropertyName("allows_http")] bool AllowsHttp = false)   // 允许用 http 连内网。每台设备各自确认
{
    public const string FileName = "offline_remote.json";   // 服务进程看它在不在，决定要不要自动同步

    [JsonIgnore]
    public Uri? Root => RemoteAddress.Normalize(Address) is { } b ? RemoteAddress.Root(b) : null;

    /// <summary>换了服务器或账号就不同，搬运时据此丢掉旧的下载记录。写进本机文件，所以取哈希。</summary>
    [JsonIgnore]
    public string Identity =>
        Convert.ToHexStringLower(SHA256.HashData(Encoding.UTF8.GetBytes($"{Root?.AbsoluteUri ?? Address}\n{Account}")).AsSpan(0, 16));

    /// <summary>密码按来源和账号存，换了其中一样就要重新填。</summary>
    [JsonIgnore]
    public string SecretKey => $"{(RemoteAddress.Normalize(Address) is { } b ? RemoteAddress.Origin(b) : Address)} {Account}";

    public static RemoteService? Load(string userDir) =>
        SyncFiles.Read<RemoteService>(userDir, FileName) is { Service: not null, Address: not null, Account: not null } s ? s : null;

    public void Save(string userDir) => SyncFiles.Write(userDir, FileName, this);
    public static void Remove(string userDir) => File.Delete(SyncFiles.Path(userDir, FileName));
}

/// <summary>WebDAV 密码的存放处。</summary>
public interface ISecretStore
{
    string? Read(string key);
    bool Write(string key, string value);
    void Remove(string key);
}

/// <summary>Windows 凭据管理器里的普通凭据，只对当前用户，不随漫游配置带走。</summary>
public sealed class CredentialSecrets : ISecretStore
{
    private const int Generic = 1, LocalMachine = 2;
    private static string Target(string key) => "Suzu WebDAV " + key;

    [StructLayout(LayoutKind.Sequential)]
    private struct Credential
    {
        public int Flags, Type;
        public IntPtr TargetName, Comment;
        public long LastWritten;
        public int BlobSize;
        public IntPtr Blob;
        public int Persist, AttributeCount;
        public IntPtr Attributes, TargetAlias, UserName;
    }

    [DllImport("advapi32.dll", EntryPoint = "CredReadW", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern bool CredRead(string target, int type, int flags, out IntPtr credential);
    [DllImport("advapi32.dll", EntryPoint = "CredWriteW", SetLastError = true)]
    private static extern bool CredWrite(ref Credential credential, int flags);
    [DllImport("advapi32.dll", EntryPoint = "CredDeleteW", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern bool CredDelete(string target, int type, int flags);
    [DllImport("advapi32.dll")]
    private static extern void CredFree(IntPtr buffer);

    public string? Read(string key)
    {
        if (!CredRead(Target(key), Generic, 0, out IntPtr p)) return null;
        try
        {
            var c = Marshal.PtrToStructure<Credential>(p);
            return c.BlobSize > 0 ? Marshal.PtrToStringUni(c.Blob, c.BlobSize / 2) : null;
        }
        finally
        {
            CredFree(p);
        }
    }

    public bool Write(string key, string value)
    {
        IntPtr target = Marshal.StringToHGlobalUni(Target(key)), user = Marshal.StringToHGlobalUni("Suzu"), blob = Marshal.StringToHGlobalUni(value);
        try
        {
            var c = new Credential { Type = Generic, TargetName = target, UserName = user, Blob = blob, BlobSize = value.Length * 2, Persist = LocalMachine };
            return CredWrite(ref c, 0);
        }
        finally
        {
            Marshal.FreeHGlobal(target);
            Marshal.FreeHGlobal(user);
            Marshal.ZeroFreeGlobalAllocUnicode(blob);
        }
    }

    public void Remove(string key) => CredDelete(Target(key), Generic, 0);
}
