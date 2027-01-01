using System.Text.Json;
using System.Text.Json.Nodes;

namespace SuzuSettings.Services.ThemeKit;

/// <summary>MCP 服务：标准输入输出，一行一条 JSON-RPC。AI 应用连的是 SuzuMcp.exe，由它转过来，见 windows/SuzuMcp。</summary>
public sealed class ThemeMcp(ThemeWorkshop shop)
{
    private static readonly string[] Versions = { "2025-06-18", "2025-03-26", "2024-11-05" };

    private static string Version => UpdateService.InstalledVersion() is { } v ? $"{v.Major}.{v.Minor}.{v.Patch}" : "0";

    /// <summary>relay 为真时每收一行必回一行，没有话要回时回空行，转发程序靠它知道轮到下一行了。</summary>
    public int Run(TextReader input, TextWriter output, bool relay)
    {
        while (input.ReadLine() is { } line)
        {
            JsonObject? reply = string.IsNullOrWhiteSpace(line) ? null : Reply(line);
            if (reply == null && !relay) continue;
            output.Write((reply?.ToJsonString(ThemeWorkshop.Plain) ?? "") + "\n");
            output.Flush();
        }
        return 0;
    }

    /// <summary>通知不用回，返回 null。</summary>
    public JsonObject? Reply(string line)
    {
        static JsonObject Fail(JsonNode? id, int code, string text) =>
            new() { ["jsonrpc"] = "2.0", ["id"] = id?.DeepClone(), ["error"] = new JsonObject { ["code"] = code, ["message"] = text } };
        JsonObject? message;
        JsonNode? id;
        string? method;
        try
        {
            message = JsonNode.Parse(line) as JsonObject;
            id = message?["id"];
            method = message?["method"] is JsonValue v && v.TryGetValue(out string? s) ? s : null;
        }
        catch (Exception ex) when (ex is JsonException or ArgumentException)   // 后者是有重复的键
        {
            return Fail(null, -32700, "Parse error");
        }
        if (message == null) return Fail(null, -32600, "Invalid Request");
        if (method == null) return id == null ? null : Fail(id, -32600, "Invalid Request");
        if (id == null) return null;
        var p = message["params"] as JsonObject ?? new JsonObject();
        JsonObject result;
        switch (method)
        {
            case "initialize":
                string asked = p["protocolVersion"] is JsonValue pv && pv.TryGetValue(out string? wanted) ? wanted : "";
                result = new()
                {
                    ["protocolVersion"] = Versions.Contains(asked) ? asked : Versions[0],
                    ["capabilities"] = new JsonObject { ["tools"] = new JsonObject { ["listChanged"] = true } },
                    ["serverInfo"] = new JsonObject { ["name"] = "suzu-theme", ["version"] = Version },
                    ["instructions"] = "方寸绘境用于设计 Suzu 输入法的候选框主题。根据用户需求选择题材和风格。用 guide 查询渲染能力和配置格式。用 new 创建草稿，续改时先用 show 查看现有配置。write 替换完整场景，edit 局部编辑，set 调整外观参数，import 导入素材。用 history 查看、撤销或重做修改。用 preview 检查布局、文字对比度和指定时间点的动画，用 animate 展示动效。用户确认后再用 save 保存到“我的主题”，保存后不会自动启用。",
                };
                break;
            case "ping":
                result = new();
                break;
            case "tools/list":
                result = new() { ["tools"] = new JsonArray(ThemeCommand.Tools.Select(t => (JsonNode)Describe(t)).ToArray()) };
                break;
            case "tools/call":
                if (p["name"] is not JsonValue nv || !nv.TryGetValue(out string? name)) return Fail(id, -32602, "Missing tool name");
                result = Call(name, p["arguments"] as JsonObject ?? new JsonObject());
                break;
            default:
                return Fail(id, -32601, "Method not found");
        }
        return new() { ["jsonrpc"] = "2.0", ["id"] = id.DeepClone(), ["result"] = result };
    }

    private JsonObject Call(string name, JsonObject args)
    {
        static JsonObject Text(string text) => new() { ["type"] = "text", ["text"] = text };
        try
        {
            if (!ThemeAccess.Allowed(shop.UserDir))
                throw new ThemeFailure("用户没有打开 MCP 服务。请用户在 Suzu 设置的“方寸绘境”右上角点“MCP”，打开“启用 MCP 服务”，然后重试。不用重新添加，也不用新开对话");
            ThemeCommand.Reply reply = ThemeCommand.Call(name, args, shop);
            var content = new JsonArray(Text(reply.Text));
            if (reply.Image != null) content.Add(new JsonObject { ["type"] = "image", ["data"] = Convert.ToBase64String(reply.Image), ["mimeType"] = "image/png" });
            return new() { ["content"] = content };
        }
        catch (Exception ex)
        {
            // 一次调用出错不能断开整个服务。没料到的错误另记日志，标准输出只写协议内容
            if (ex is not ThemeFailure) Console.Error.WriteLine(ex);
            return new() { ["content"] = new JsonArray(Text(ex.Message)), ["isError"] = true };
        }
    }

    private static JsonObject Describe(ThemeCommand.Tool t)
    {
        var props = new JsonObject();
        foreach (ThemeCommand.Option o in t.Options)
        {
            var v = new JsonObject { ["type"] = o.Kind, ["description"] = o.About };
            if (o.Kind == "array") v["items"] = new JsonObject { ["type"] = o.Name == "ops" ? "object" : o.Name == "timesMs" ? "integer" : "string" };
            if (o.Choices != null) v["enum"] = new JsonArray(o.Choices.Select(c => (JsonNode)c).ToArray());
            props[o.Name] = v;
        }
        return new()
        {
            ["name"] = t.Name, ["description"] = t.About,
            ["inputSchema"] = new JsonObject
            {
                ["type"] = "object", ["properties"] = props,
                ["required"] = new JsonArray(t.Options.Where(o => o.Required).Select(o => (JsonNode)o.Name).ToArray()), ["additionalProperties"] = false,
            },
        };
    }
}
