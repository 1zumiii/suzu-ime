using System.Diagnostics;
using System.IO.Compression;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace SuzuSettings.Services.ThemeKit;

public enum AIClient { Antigravity, Claude, Codex, Cursor, VSCode }

public enum AIConnectState { Absent, Outdated, Added }

/// <summary>
/// 把主题工具接进别的 AI 应用，与 Mac 的 AIConnect.swift 对应。各家的办法不同：Cursor 和 VS Code 有专用链接，
/// Claude 桌面版认安装包，Codex 用它自带的命令，Antigravity 只能写它的配置文件。
/// </summary>
/// <param name="program">AI 应用要启动的程序，即 SuzuMcp.exe。</param>
/// <param name="home">用户的主目录。</param>
/// <param name="codexTool">Codex 自带的命令行，没装时为 null。</param>
public sealed class AIConnect(string program, string home, string? codexTool)
{
    public const string ServerName = "suzu-theme";
    public const string About = "让 AI 助手通过 MCP 设计主题。";
    private const string Repository = "https://github.com/1zumiii/suzu-ime";

    public static string DefaultProgram => Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "..", "SuzuMcp.exe"));

    public static string Title(AIClient c) => c == AIClient.VSCode ? "VS Code" : c.ToString();

    private JsonObject Server => new() { ["command"] = program, ["args"] = new JsonArray() };

    private bool IsServer(JsonNode? have) =>
        have is JsonObject o && o["command"] is JsonValue c && c.TryGetValue(out string? path) && path.Equals(program, StringComparison.OrdinalIgnoreCase) &&
        o["args"] is null or JsonArray { Count: 0 };

    // ---------------------------------------------------------------- 复制

    public string ConfigText => new JsonObject { ["mcpServers"] = new JsonObject { [ServerName] = Server } }.ToJsonString(ThemeWorkshop.Pretty);
    public string ClaudeCodeCommand => $"claude mcp add --scope user {ServerName} -- \"{program}\"";
    public string CodexCommand => $"codex mcp add {ServerName} -- \"{program}\"";

    // ---------------------------------------------------------------- 专用链接

    public string? Link(AIClient client)
    {
        switch (client)
        {
            case AIClient.Cursor:
                string config = Convert.ToBase64String(Encoding.UTF8.GetBytes(Server.ToJsonString(ThemeWorkshop.Plain)));
                return $"cursor://anysphere.cursor-deeplink/mcp/install?name={ServerName}&config={Uri.EscapeDataString(config)}";
            case AIClient.VSCode:
                JsonObject named = Server;
                named["name"] = ServerName;
                return "vscode:mcp/install?" + Uri.EscapeDataString(named.ToJsonString(ThemeWorkshop.Plain));
            default:
                return null;
        }
    }

    // ---------------------------------------------------------------- Claude 安装包

    private const string Details = """
        说出想要的样子，Agent 就能在方寸绘境里做出 Suzu 输入法的候选框主题。

        - **设计**：材质、描边、灯光、光晕、3D 模型、文字发光和切换动画，和你在绘境里能调的一样。
        - **预览**：每改一轮都会自己看效果，包括静止、切换过程和细节，也能导出动图。
        - **保存**：做好后存进“我的主题”，不会替换正在使用的主题。

        可以这样说：“做一套雨夜霓虹的主题，选中的候选像刚通电的灯牌。”
        """;

    /// <summary>做一个 .mcpb，由 Claude 自己弹窗确认安装。</summary>
    public string ClaudePackage(string dir, string version, byte[] icon)
    {
        var manifest = new JsonObject
        {
            ["manifest_version"] = "0.3", ["name"] = ServerName, ["display_name"] = "方寸绘境", ["version"] = version,
            ["description"] = About, ["long_description"] = Details.Replace("\r\n", "\n"), ["icon"] = "icon.png",
            ["author"] = new JsonObject { ["name"] = "Suzu", ["url"] = Repository },
            ["homepage"] = Repository,
            ["tools"] = new JsonArray(ThemeCommand.Tools.Select(t => (JsonNode)new JsonObject { ["name"] = t.Name, ["description"] = t.About }).ToArray()),
            ["server"] = new JsonObject { ["type"] = "binary", ["entry_point"] = "server/suzu-theme.cmd", ["mcp_config"] = Server },
            ["compatibility"] = new JsonObject { ["platforms"] = new JsonArray("win32") },
        };
        Directory.CreateDirectory(dir);
        string file = Path.Combine(dir, ServerName + ".mcpb");
        using var zip = new ZipArchive(File.Create(file), ZipArchiveMode.Create);
        void Put(string name, byte[] bytes)
        {
            using Stream s = zip.CreateEntry(name).Open();
            s.Write(bytes);
        }
        Put("manifest.json", Encoding.UTF8.GetBytes(manifest.ToJsonString(ThemeWorkshop.Pretty)));
        Put("icon.png", icon);
        Put("server/suzu-theme.cmd", Encoding.UTF8.GetBytes($"@\"{program}\"\r\n"));
        return file;
    }

    // ---------------------------------------------------------------- Codex

    private string CodexHome => Path.Combine(home, ".codex");
    private string CodexConfig => Path.Combine(CodexHome, "config.toml");

    /// <summary>由 Codex 自己读配置，写法再怎么变也认得。</summary>
    public AIConnectState CodexState()
    {
        if (!File.Exists(CodexConfig)) return AIConnectState.Absent;
        try
        {
            JsonNode? have = JsonNode.Parse(Codex("mcp", "get", ServerName, "--json"))?["transport"];
            return IsServer(have) ? AIConnectState.Added : AIConnectState.Outdated;
        }
        catch (Exception ex) when (ex is ThemeFailure or JsonException)
        {
            return AIConnectState.Absent;
        }
    }

    /// <summary>同名的会被换掉，不会越加越多。其余配置和注释由 Codex 原样保留。</summary>
    public void SetCodex(bool on)
    {
        if (on ? CodexState() == AIConnectState.Added : !File.Exists(CodexConfig)) return;
        Directory.CreateDirectory(CodexHome);
        if (File.Exists(CodexConfig)) File.Copy(CodexConfig, CodexConfig + Backup, overwrite: true);
        if (on) Codex("mcp", "add", ServerName, "--", program);
        else Codex("mcp", "remove", ServerName);
    }

    private const string Backup = ".suzu-backup";

    private string Codex(params string[] arguments)
    {
        if (codexTool == null || !File.Exists(codexTool)) throw new ThemeFailure("未找到 Codex 命令行工具。可在“更多”中复制命令并手动添加。");
        var start = new ProcessStartInfo(codexTool, arguments)
        {
            CreateNoWindow = true, UseShellExecute = false, RedirectStandardInput = true, RedirectStandardOutput = true, RedirectStandardError = true,
            StandardOutputEncoding = new UTF8Encoding(false),
        };
        start.Environment["CODEX_HOME"] = CodexHome;
        try
        {
            using Process run = Process.Start(start)!;
            run.StandardInput.Close();
            run.ErrorDataReceived += (_, _) => { };
            run.BeginErrorReadLine();
            Task<string> text = run.StandardOutput.ReadToEndAsync();
            if (!run.WaitForExit(30_000))
            {
                run.Kill();
                throw new ThemeFailure("Codex 没有响应。可在“更多”中复制命令并手动添加。");
            }
            return run.ExitCode == 0 ? text.GetAwaiter().GetResult() : throw new ThemeFailure("Codex 未能应用更改。可在“更多”中复制命令并手动添加。");
        }
        catch (System.ComponentModel.Win32Exception)
        {
            throw new ThemeFailure("无法运行 Codex 命令行工具。可在“更多”中复制命令并手动添加。");
        }
    }

    // ---------------------------------------------------------------- Antigravity 的配置文件

    public string AntigravityFile => Path.Combine(home, ".gemini", "config", "mcp_config.json");

    public AIConnectState AntigravityState()
    {
        try
        {
            JsonNode? have = (Read(AntigravityFile)["mcpServers"] as JsonObject)?[ServerName];
            return have == null ? AIConnectState.Absent : IsServer(have) ? AIConnectState.Added : AIConnectState.Outdated;
        }
        catch (Exception ex) when (ex is ThemeFailure or IOException or UnauthorizedAccessException)
        {
            return AIConnectState.Absent;
        }
    }

    /// <summary>只加或去掉自己这一条，其余原样保留。动手前把原文件备份在旁边。</summary>
    public void SetAntigravity(bool on)
    {
        var given = new FileInfo(AntigravityFile);
        string file = (given.Exists ? given.ResolveLinkTarget(returnFinalTarget: true)?.FullName : null) ?? given.FullName;
        JsonObject root = Read(file);
        if (root["mcpServers"] is not (null or JsonObject)) throw Unreadable(file);
        var servers = root["mcpServers"] as JsonObject;
        if (on ? IsServer(servers?[ServerName]) : servers?.ContainsKey(ServerName) != true) return;   // 已经是想要的样子就不写
        if (servers == null) root["mcpServers"] = servers = new JsonObject();
        if (on) servers[ServerName] = Server;
        else servers.Remove(ServerName);
        Directory.CreateDirectory(Path.GetDirectoryName(file)!);
        string next = $"{file}.{Guid.NewGuid():N}.tmp";
        try
        {
            File.WriteAllText(next, root.ToJsonString(ThemeWorkshop.Pretty) + "\n");
            // 里面可能有别的服务的令牌：File.Replace 让新文件沿用原来的权限，原文件成为备份
            if (File.Exists(file)) File.Replace(next, file, file + Backup);
            else File.Move(next, file);
        }
        finally
        {
            File.Delete(next);
        }
    }

    /// <summary>没有文件或是空文件时当作空配置；读不懂就不动它。</summary>
    private static JsonObject Read(string file)
    {
        if (!File.Exists(file)) return new();
        string text = File.ReadAllText(file);
        if (string.IsNullOrWhiteSpace(text)) return new();
        try
        {
            if (JsonNode.Parse(text) is JsonObject root && root.Count >= 0) return root;
        }
        catch (Exception ex) when (ex is JsonException or ArgumentException)
        {
        }
        throw Unreadable(file);
    }

    private static ThemeFailure Unreadable(string file) => new($"无法解析 {file}，原配置未修改。可在“更多”中复制配置并手动添加。");
}
