using System.Text.Encodings.Web;
using System.Text.Json;

namespace SuzuSettings.Services;

/// <summary>动态个人词汇的一次请求结果。失败时 Error 是可以直接显示的原因，没有就为 null。</summary>
public sealed record LearnedReply(bool Ok, string Json, string? Error);

public interface ILearnedWordsService
{
    /// <summary>发送 user_dict.phrases.* 请求，参数名与 Mac 相同。</summary>
    Task<LearnedReply> SendAsync(string action, IReadOnlyDictionary<string, object> args);
}

public sealed class LearnedWordsService : ILearnedWordsService
{
    // 全选删除要重写词汇文件，给足时间
    private const uint TimeoutMs = 30000;

    // 汉字不转成 \uXXXX：一次请求最多 1 MiB，转了会大一倍
    private static readonly JsonSerializerOptions Options = new() { Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping };

    private readonly string? _pipeName;

    public LearnedWordsService(string? pipeName) => _pipeName = pipeName;

    public async Task<LearnedReply> SendAsync(string action, IReadOnlyDictionary<string, object> args)
    {
        ControlInvokeReply reply = await ControlClient.InvokeAsync(_pipeName, action, JsonSerializer.Serialize(args, Options), TimeoutMs);
        string json = reply.ResultJson ?? "";
        if (reply.Status == ControlStatus.Ok && reply.ActionStatus == 0) return new LearnedReply(true, json, null);
        return new LearnedReply(false, json, reply.Status == ControlStatus.Ok ? ErrorOf(json) : null);
    }

    private static string? ErrorOf(string json)
    {
        try
        {
            using JsonDocument doc = JsonDocument.Parse(json);
            return doc.RootElement.TryGetProperty("error", out JsonElement e) ? e.GetString() : null;
        }
        catch (Exception ex) when (ex is JsonException or InvalidOperationException)
        {
            return null;
        }
    }
}
