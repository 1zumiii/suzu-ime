using System.Net;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace SuzuSettings.Services.Offline;

/// <summary>经蓝牙发给已配对设备的 WebDAV 设置（ime-303）。各平台的字段名相同。含密码和同步码，只在内存里经过。</summary>
public sealed record OfflineOffer(
    [property: JsonPropertyName("service")] string Service,
    [property: JsonPropertyName("address")] string Address,
    [property: JsonPropertyName("account")] string Account,
    [property: JsonPropertyName("password")] string Password,
    [property: JsonPropertyName("code")] string Code,
    [property: JsonPropertyName("allows_http")] bool AllowsHttp = false)
{
    [JsonIgnore]
    public string Text => JsonSerializer.Serialize(this);

    [JsonIgnore]
    public OfflineDraft Draft => new(Service, Address, Account, Password, AllowsHttp);

    /// <summary>内容不全时返回 null。</summary>
    public static OfflineOffer? Parse(string text)
    {
        try
        {
            return JsonSerializer.Deserialize<OfflineOffer>(text) is { Service: not null, Address: not null, Account: not null, Password: not null, Code.Length: > 0 } v &&
                RemoteAddress.Normalize(v.Address) != null ? v : null;
        }
        catch (JsonException)
        {
            return null;
        }
    }

    public override string ToString() => nameof(OfflineOffer);   // 不让内容进日志
}
