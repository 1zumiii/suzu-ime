using System.Text.Json;
using System.Text.Json.Nodes;

namespace SuzuSettings.Services.ThemeKit;

/// <summary>
/// MCP 的总开关，默认关闭，存在用户目录的 theme_mcp.json。关闭时各应用里的配置不动，只是工具不能用。
/// 服务每次调用都重新读，拨动后立即生效。
/// </summary>
public static class ThemeAccess
{
    private static string FileIn(string dir) => Path.Combine(dir, "theme_mcp.json");

    public static bool Allowed(string dir)
    {
        try
        {
            return File.Exists(FileIn(dir)) && JsonNode.Parse(File.ReadAllText(FileIn(dir))) is JsonObject o &&
                   o["enabled"]?.GetValueKind() == JsonValueKind.True;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or JsonException or ArgumentException)
        {
            return false;
        }
    }

    public static void Allow(bool on, string dir)
    {
        Directory.CreateDirectory(dir);
        string next = FileIn(dir) + ".tmp";
        File.WriteAllText(next, new JsonObject { ["enabled"] = on }.ToJsonString());
        File.Move(next, FileIn(dir), overwrite: true);
    }
}
