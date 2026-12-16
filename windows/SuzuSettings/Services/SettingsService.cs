using System.Diagnostics;
using System.Text.Json;
using SuzuSettings.Models;

namespace SuzuSettings.Services;

public sealed class SettingsService : ISettingsService
{
    private readonly string? _pipeName;

    public SettingsService(string? pipeName)
    {
        _pipeName = pipeName;
    }

    public async Task<(ControlStatus Status, ServerStatusInfo? Info)> GetStatusAsync()
    {
        ControlInvokeReply reply = await ControlClient.InvokeAsync(_pipeName, "status.get");
        if (reply.Status == ControlStatus.ConnectFailed && string.IsNullOrEmpty(_pipeName))
        {
            if (TryLaunchSiblingServer())
            {
                await Task.Delay(700);
                reply = await ControlClient.InvokeAsync(_pipeName, "status.get");
            }
        }
        if (reply.Status != ControlStatus.Ok || string.IsNullOrEmpty(reply.ResultJson))
        {
            return (reply.Status, null);
        }

        try
        {
            using JsonDocument doc = JsonDocument.Parse(reply.ResultJson);
            JsonElement root = doc.RootElement;
            var info = new ServerStatusInfo(
                InstanceId: root.TryGetProperty("instance_id", out var v1) ? v1.GetString() ?? "—" : "—",
                Role: root.TryGetProperty("role", out var v2) ? v2.GetString() ?? "writer" : "writer",
                CoreReady: root.TryGetProperty("core_ready", out var v3) && v3.GetBoolean(),
                DeployState: root.TryGetProperty("deploy_state", out var v4) ? v4.GetInt32() : -1,
                AiState: root.TryGetProperty("ai_state", out var v5) ? v5.GetInt32() : 0,
                SharedDir: root.TryGetProperty("shared_dir", out var vs) ? vs.GetString() ?? "" : "",
                UserDir: root.TryGetProperty("user_dir", out var vu) ? vu.GetString() ?? "" : "",
                ModelsDir: root.TryGetProperty("models_dir", out var vm) ? vm.GetString() ?? "" : "",
                LogsDir: root.TryGetProperty("logs_dir", out var vl) ? vl.GetString() ?? "" : "");
            return (ControlStatus.Ok, info);
        }
        catch
        {
            return (ControlStatus.ProtocolError, null);
        }
    }

    public async Task<AppearanceSettings?> ReadAppearanceAsync()
    {
        ControlInvokeReply reply = await ControlClient.InvokeAsync(_pipeName, "appearance.read");
        if (reply.Status != ControlStatus.Ok || string.IsNullOrEmpty(reply.ResultJson)) return null;

        try
        {
            using JsonDocument doc = JsonDocument.Parse(reply.ResultJson);
            return ParseAppearance(doc.RootElement);
        }
        catch
        {
            return null;
        }
    }

    /// <summary>读外观 JSON。旧版文件缺的项取默认值，越界的数值收进范围。</summary>
    internal static AppearanceSettings ParseAppearance(JsonElement root)
    {
        string Str(string key, string fallback) =>
            root.TryGetProperty(key, out var v) && v.ValueKind == JsonValueKind.String ? v.GetString() ?? fallback : fallback;
        int Num(string key, int fallback, int min, int max) =>
            (int)Math.Clamp(root.TryGetProperty(key, out var v) && v.ValueKind == JsonValueKind.Number ? v.GetDouble() : fallback, min, max);
        bool Flag(string key, bool fallback) =>
            root.TryGetProperty(key, out var v) && v.ValueKind is JsonValueKind.True or JsonValueKind.False ? v.GetBoolean() : fallback;
        string Color(string key, string fallback) => AppearanceHex.Normalize(Str(key, fallback)) ?? fallback;

        AppearanceColors d = AppearanceColors.Light;
        string theme = Str("theme", "system");
        if (theme is not ("system" or "light" or "dark" or "custom")) theme = "system";
        string layout = Str("layout", "horizontal") == "vertical" ? "vertical" : "horizontal";
        return new AppearanceSettings(
            Layout: layout,
            FontSize: Num("font_size", 16, 12, 24),
            PageSize: Num("page_size", 5, 3, 9),
            ShowComment: Flag("show_comment", true),
            Theme: theme)
        {
            FontFamily = Str("font_family", ""),
            LabelFontSize = Num("label_font_size", 16, 9, 24),
            BoldHighlight = Flag("bold_highlight", false),
            Colors = new AppearanceColors(
                Color("color_panel_bg", d.PanelBackground),
                Color("color_highlight_bg", d.HighlightBackground),
                Color("color_text", d.Text),
                Color("color_highlight_text", d.HighlightText),
                Color("color_label", d.Label),
                Color("color_comment", d.Comment)),
            CornerRadius = Num("corner_radius", 6, 0, 16),
            ItemHeight = Num("item_height", 24, 18, 44),
            ItemPaddingX = Num("item_padding_x", 8, 0, 28),
            ItemSpacing = Num("item_spacing", 6, 0, 16),
            PanelPaddingX = Num("panel_padding_x", 8, 0, 16),
            PanelPaddingY = Num("panel_padding_y", 7, 0, 14),
            ShowPagination = Flag("show_pagination", true),
        };
    }

    /// <summary>外观保存载荷：全部键都发，服务端缺键会补默认值。</summary>
    internal static string SerializeAppearance(AppearanceSettings s) => JsonSerializer.Serialize(new Dictionary<string, object>
    {
        ["layout"] = s.Layout,
        ["font_size"] = s.FontSize,
        ["page_size"] = s.PageSize,
        ["show_comment"] = s.ShowComment,
        ["theme"] = s.Theme,
        ["font_family"] = s.FontFamily,
        ["label_font_size"] = s.LabelFontSize,
        ["bold_highlight"] = s.BoldHighlight,
        ["corner_radius"] = s.CornerRadius,
        ["item_height"] = s.ItemHeight,
        ["item_padding_x"] = s.ItemPaddingX,
        ["item_spacing"] = s.ItemSpacing,
        ["panel_padding_x"] = s.PanelPaddingX,
        ["panel_padding_y"] = s.PanelPaddingY,
        ["show_pagination"] = s.ShowPagination,
        ["color_panel_bg"] = s.Colors.PanelBackground,
        ["color_highlight_bg"] = s.Colors.HighlightBackground,
        ["color_text"] = s.Colors.Text,
        ["color_highlight_text"] = s.Colors.HighlightText,
        ["color_label"] = s.Colors.Label,
        ["color_comment"] = s.Colors.Comment,
    }, new JsonSerializerOptions { Encoder = System.Text.Encodings.Web.JavaScriptEncoder.UnsafeRelaxedJsonEscaping });

    public async Task<(bool Ok, string? Error)> SaveAppearanceAsync(AppearanceSettings s)
    {
        string payload = SerializeAppearance(s);
        ControlInvokeReply reply = await ControlClient.InvokeAsync(_pipeName, "appearance.write", payload);
        if (reply.Status == ControlStatus.Ok && reply.ActionStatus == 0) return (true, null);
        return (false, reply.ResultJson ?? reply.ErrorDetail ?? reply.Status.ToString());
    }

    public async Task<(List<SettingFieldMeta> Fields, Dictionary<string, JsonElement> Values)> LoadSettingsAsync()
    {
        var fields = new List<SettingFieldMeta>();
        var values = new Dictionary<string, JsonElement>();

        ControlInvokeReply descReply = await ControlClient.InvokeAsync(_pipeName, "settings.describe");
        ControlInvokeReply valReply = await ControlClient.InvokeAsync(_pipeName, "settings.read");

        if (valReply.Status == ControlStatus.Ok && valReply.ActionStatus == 0 && !string.IsNullOrEmpty(valReply.ResultJson))
        {
            try
            {
                using JsonDocument vdoc = JsonDocument.Parse(valReply.ResultJson);
                foreach (JsonProperty prop in vdoc.RootElement.EnumerateObject())
                {
                    values[prop.Name] = prop.Value.Clone();
                }
            }
            catch (Exception ex) { Trace.TraceWarning("settings.read 响应解析失败：" + ex.Message); }
        }

        if (descReply.Status != ControlStatus.Ok || descReply.ActionStatus != 0 || string.IsNullOrEmpty(descReply.ResultJson))
        {
            return (fields, values);
        }

        try
        {
            fields.AddRange(ParseFieldsJson(descReply.ResultJson));
        }
        catch (Exception ex) { Trace.TraceWarning("settings.describe 响应解析失败：" + ex.Message); }

        return (fields, values);
    }

    /// <summary>
    /// 解析核心 settings.describe 的结果（input-core settings.cpp 的 describe_json）。
    /// 字段名在 "key" 里；早期版本的设置程序读的是 "path"，结果所有字段名都是空串，
    /// 读不到当前值、保存时核心报“未知设置”。
    /// </summary>
    public static List<SettingFieldMeta> ParseFieldsJson(string json)
    {
        var fields = new List<SettingFieldMeta>();
        using JsonDocument ddoc = JsonDocument.Parse(json);
        JsonElement arr = ddoc.RootElement.ValueKind == JsonValueKind.Array
            ? ddoc.RootElement
            : ddoc.RootElement.TryGetProperty("fields", out var f) ? f : default;
        if (arr.ValueKind != JsonValueKind.Array) return fields;
        foreach (JsonElement item in arr.EnumerateArray())
        {
            string key = item.TryGetProperty("key", out var k) ? k.GetString() ?? "" : "";
            if (key.Length == 0) continue;
            string type = item.TryGetProperty("type", out var t) ? t.GetString() ?? "bool" : "bool";
            double def = 0;
            string defText = "";
            if (item.TryGetProperty("default", out var d))
            {
                if (d.ValueKind == JsonValueKind.String) defText = d.GetString() ?? "";
                def = d.ValueKind switch
                {
                    JsonValueKind.True => 1,
                    JsonValueKind.False => 0,
                    JsonValueKind.Number => d.GetDouble(),
                    _ => 0,
                };
            }
            fields.Add(new SettingFieldMeta(
                Group: item.TryGetProperty("group", out var g) ? g.GetString() ?? "" : "",
                Path: key,
                Type: type,
                Min: item.TryGetProperty("min", out var mn) ? mn.GetDouble() : 0,
                Max: item.TryGetProperty("max", out var mx) ? mx.GetDouble() : 100,
                Step: item.TryGetProperty("step", out var st) ? st.GetDouble() : 1,
                Label: item.TryGetProperty("label", out var lb) ? lb.GetString() ?? "" : "",
                Help: item.TryGetProperty("help", out var hp) ? hp.GetString() ?? "" : "",
                Safe: item.TryGetProperty("safe", out var sf) && sf.ValueKind == JsonValueKind.True,
                Default: def,
                DefaultText: defText,
                // 核心检测到设备不满足要求（目前只有硬件加速）：开关置灰，说明已换成原因
                Available: !(item.TryGetProperty("available", out var av) && av.ValueKind == JsonValueKind.False),
                Experimental: item.TryGetProperty("experimental", out var ex) && ex.ValueKind == JsonValueKind.True,
                // 下拉框（type 为 choice）的选项文字，值是选项下标
                Options: Strings(item, "options"),
                // 各选项的说明，设置页按当前选项显示
                OptionHelp: Strings(item, "option_help"),
                Device: item.TryGetProperty("device", out var dv) && dv.ValueKind == JsonValueKind.True));
        }
        return fields;
    }

    private static List<string>? Strings(JsonElement item, string name) =>
        item.TryGetProperty(name, out var a) && a.ValueKind == JsonValueKind.Array
            ? a.EnumerateArray().Select(o => o.GetString() ?? "").ToList()
            : null;

    public async Task<SaveResult> SaveSettingsAsync(Dictionary<string, object?> changes)
    {
        string payload = JsonSerializer.Serialize(changes);
        ControlInvokeReply reply = await ControlClient.InvokeAsync(_pipeName, "settings.write", payload);
        if (reply.Status == ControlStatus.Ok && reply.ActionStatus == 0)
        {
            return new SaveResult(true, null, new Dictionary<string, string>());
        }

        var fieldErrors = new Dictionary<string, string>();
        if (!string.IsNullOrEmpty(reply.ResultJson))
        {
            try
            {
                using JsonDocument edoc = JsonDocument.Parse(reply.ResultJson);
                if (edoc.RootElement.ValueKind == JsonValueKind.Object)
                {
                    foreach (JsonProperty prop in edoc.RootElement.EnumerateObject())
                    {
                        fieldErrors[prop.Name] = prop.Value.GetString() ?? "校验未通过";
                    }
                }
            }
            catch (Exception ex) { Trace.TraceWarning("settings.write 错误明细解析失败：" + ex.Message); }
        }
        return new SaveResult(false, reply.ErrorDetail ?? reply.Status.ToString(), fieldErrors);
    }

    public async Task<(bool Ok, string? Error)> SetAiEnabledAsync(bool enabled)
    {
        string payload = JsonSerializer.Serialize(new { enabled });
        ControlInvokeReply reply = await ControlClient.InvokeAsync(_pipeName, "ai.set_enabled", payload);
        return reply.Status == ControlStatus.Ok && reply.ActionStatus == 0
            ? (true, null)
            : (false, reply.ResultJson ?? reply.Status.ToString());
    }

    public async Task<(bool Ok, string? Error)> ResetAiBreakerAsync()
    {
        ControlInvokeReply reply = await ControlClient.InvokeAsync(_pipeName, "ai.reset_breaker");
        return reply.Status == ControlStatus.Ok && reply.ActionStatus == 0
            ? (true, null)
            : (false, reply.ResultJson ?? reply.Status.ToString());
    }

    public async Task<List<ModelCatalogItem>?> ListModelsAsync()
    {
        ControlInvokeReply reply = await ControlClient.InvokeAsync(_pipeName, "models.list");
        if (reply.Status != ControlStatus.Ok || reply.ActionStatus != 0 || string.IsNullOrEmpty(reply.ResultJson))
        {
            return null;
        }
        try
        {
            var list = new List<ModelCatalogItem>();
            using JsonDocument doc = JsonDocument.Parse(reply.ResultJson);
            if (!doc.RootElement.TryGetProperty("models", out var arr) || arr.ValueKind != JsonValueKind.Array)
            {
                return list;
            }
            foreach (JsonElement item in arr.EnumerateArray())
            {
                list.Add(new ModelCatalogItem(
                    Id: item.GetProperty("id").GetString() ?? "",
                    Title: item.GetProperty("title").GetString() ?? "",
                    File: item.GetProperty("file").GetString() ?? "",
                    SizeBytes: item.TryGetProperty("size", out var sz) ? sz.GetInt64() : 0,
                    Installed: item.TryGetProperty("installed", out var ins) && ins.GetBoolean(),
                    Active: item.TryGetProperty("active", out var act) && act.GetBoolean(),
                    Repo: item.TryGetProperty("repo", out var rp) ? rp.GetString() ?? "" : "",
                    Revision: item.TryGetProperty("revision", out var rv) ? rv.GetString() ?? "" : "",
                    VocabSizeBytes: item.TryGetProperty("vocab_size", out var vs) ? vs.GetInt64() : 0,
                    VocabInstalled: item.TryGetProperty("vocab_installed", out var vi) && vi.GetBoolean()));
            }
            return list;
        }
        catch
        {
            return null;
        }
    }

    public async Task<(bool Ok, string? Error)> InstallStagedModelAsync(string modelId, string stagedPath, string? stagedVocabPath = null)
    {
        string payload = JsonSerializer.Serialize(new
        {
            model_id = modelId,
            staged_model_path = stagedPath,
            staged_vocab_path = stagedVocabPath ?? "",
        });
        ControlInvokeReply reply = await ControlClient.InvokeAsync(_pipeName, "models.install_staged", payload, 30000);
        return reply.Status == ControlStatus.Ok && reply.ActionStatus == 0
            ? (true, null)
            : (false, reply.ResultJson ?? reply.Status.ToString());
    }

    public async Task<(bool Ok, string? Error)> ActivateModelAsync(string modelId)
    {
        string payload = JsonSerializer.Serialize(new { model_id = modelId });
        ControlInvokeReply reply = await ControlClient.InvokeAsync(_pipeName, "models.activate", payload);
        return reply.Status == ControlStatus.Ok && reply.ActionStatus == 0
            ? (true, null)
            : (false, reply.ResultJson ?? reply.Status.ToString());
    }

    public async Task<(bool Ok, string? Error)> RemoveModelAsync(string modelId)
    {
        string payload = JsonSerializer.Serialize(new { model_id = modelId });
        ControlInvokeReply reply = await ControlClient.InvokeAsync(_pipeName, "models.remove", payload);
        if (reply.Status != ControlStatus.Ok) return (false, "没有连上输入法服务");
        if (reply.ActionStatus == 0) return (true, null);
        // 核心给 {"code":…,"message":原因}，服务给 {"error":原因}
        string? message = null;
        try
        {
            using JsonDocument doc = JsonDocument.Parse(reply.ResultJson ?? "");
            JsonElement root = doc.RootElement;
            if (root.ValueKind == JsonValueKind.Object)
            {
                if (root.TryGetProperty("message", out JsonElement m) && m.ValueKind == JsonValueKind.String) message = m.GetString();
                else if (root.TryGetProperty("error", out JsonElement e) && e.ValueKind == JsonValueKind.String) message = e.GetString();
            }
        }
        catch (JsonException)
        {
        }
        return (false, string.IsNullOrEmpty(message) ? "删除失败" : message);
    }

    public async Task<MigrationPreviewInfo?> PreviewMigrationAsync(string sourceDir)
    {
        string payload = JsonSerializer.Serialize(new { source_dir = sourceDir });
        ControlInvokeReply reply = await ControlClient.InvokeAsync(_pipeName, "migration.preview", payload, 15000);
        if (reply.Status != ControlStatus.Ok || reply.ActionStatus != 0 || string.IsNullOrEmpty(reply.ResultJson))
        {
            return null;
        }
        try
        {
            using JsonDocument doc = JsonDocument.Parse(reply.ResultJson);
            JsonElement root = doc.RootElement;
            return new MigrationPreviewInfo(
                TotalFiles: root.GetProperty("total_files").GetInt32(),
                ConflictFiles: root.GetProperty("conflict_files").GetInt32(),
                LiveUserdbDirs: root.TryGetProperty("live_userdb_dirs", out var ld) ? ld.GetInt32() : 0,
                NeedsSyncExport: root.TryGetProperty("needs_sync_export", out var ne) && ne.GetBoolean(),
                TotalBytes: root.GetProperty("total_bytes").GetInt64());
        }
        catch
        {
            return null;
        }
    }

    public async Task<MigrationExecuteResult> ExecuteMigrationAsync(string sourceDir, bool overwriteExisting)
    {
        string payload = JsonSerializer.Serialize(new
        {
            source_dir = sourceDir,
            overwrite_existing = overwriteExisting,
        });
        ControlInvokeReply reply = await ControlClient.InvokeAsync(_pipeName, "migration.execute", payload, 30000);
        if (reply.Status == ControlStatus.Ok && reply.ActionStatus == 0 && !string.IsNullOrEmpty(reply.ResultJson))
        {
            try
            {
                using JsonDocument doc = JsonDocument.Parse(reply.ResultJson);
                return new MigrationExecuteResult(
                    Ok: true,
                    CopiedFiles: doc.RootElement.GetProperty("copied_files").GetInt32(),
                    SkippedFiles: doc.RootElement.GetProperty("skipped_files").GetInt32(),
                    ErrorMessage: null);
            }
            catch (Exception ex) { Trace.TraceWarning("migration.execute 响应解析失败：" + ex.Message); }
        }
        return new MigrationExecuteResult(false, 0, 0, reply.ResultJson ?? reply.Status.ToString());
    }

    public async Task<(bool Ok, string? Error)> TriggerDeployAsync()
    {
        ControlInvokeReply reply = await ControlClient.InvokeAsync(_pipeName, "core.deploy");
        return reply.Status == ControlStatus.Ok && reply.ActionStatus == 0
            ? (true, null)
            : (false, reply.ResultJson ?? reply.Status.ToString());
    }

    public async Task<(bool Ok, string? Error)> TriggerSyncAsync()
    {
        ControlInvokeReply reply = await ControlClient.InvokeAsync(_pipeName, "core.sync");
        return reply.Status == ControlStatus.Ok && reply.ActionStatus == 0
            ? (true, null)
            : (false, reply.ResultJson ?? reply.Status.ToString());
    }

    private static bool IsProcessElevated()
    {
        if (!OperatingSystem.IsWindows()) return false;
        try
        {
            using var id = System.Security.Principal.WindowsIdentity.GetCurrent();
            return new System.Security.Principal.WindowsPrincipal(id)
                .IsInRole(System.Security.Principal.WindowsBuiltInRole.Administrator);
        }
        catch
        {
            return false;
        }
    }

    private static bool TryLaunchSiblingServer()
    {
        try
        {
            string baseDir = AppContext.BaseDirectory;
            string? parentDir = Directory.GetParent(baseDir.TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar))?.FullName;
            string[] candidates =
            {
                parentDir != null ? Path.Combine(parentDir, "SuzuServer.exe") : "",
                Path.Combine(baseDir, "SuzuServer.exe"),
            };
            foreach (string exe in candidates)
            {
                if (!string.IsNullOrEmpty(exe) && File.Exists(exe))
                {
                    if (IsProcessElevated())
                    {
                        // 设置程序以管理员身份运行时，直接启动的服务会继承管理员令牌，
                        // 普通权限的程序就都连不上输入管道，全局打不了字。经 explorer.exe
                        // 启动，用当前登录用户的普通令牌（与安装器的做法一致）。
                        Process.Start(new ProcessStartInfo
                        {
                            FileName = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Windows), "explorer.exe"),
                            Arguments = "\"" + exe + "\"",
                            UseShellExecute = false,
                        });
                        return true;
                    }
                    Process.Start(new ProcessStartInfo
                    {
                        FileName = exe,
                        WorkingDirectory = Path.GetDirectoryName(exe) ?? baseDir,
                        UseShellExecute = false,
                        CreateNoWindow = true,
                    });
                    return true;
                }
            }
        }
        catch (Exception ex)
        {
            Trace.TraceWarning("自动启动 SuzuServer 失败：" + ex.Message);
        }
        return false;
    }
}
