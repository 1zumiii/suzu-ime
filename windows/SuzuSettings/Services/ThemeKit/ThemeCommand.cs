using System.Globalization;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace SuzuSettings.Services.ThemeKit;

/// <summary>主题工具：一张表，命令行（SuzuSettings.exe theme …）和 MCP（theme mcp）共用。名称、参数和说明与 Mac 的 ThemeCommand.swift 相同。</summary>
public static class ThemeCommand
{
    public sealed record Reply(string Text, byte[]? Image = null);
    public sealed record Option(string Name, string About, string Kind = "string", bool Required = false, IReadOnlyList<string>? Choices = null);
    public sealed record Tool(string Name, string About, IReadOnlyList<Option> Options, Func<ThemeWorkshop, JsonObject, Reply> Run);

    private static readonly Option Theme = new("theme", "草稿名", Required: true);
    private static readonly Option WordList = new("words", "示例候选，1 至 9 个，每个最多 40 个字符。省略时使用默认示例", "array");
    private static readonly Option Background = new("background", "窗口颜色，#RRGGBB，省略时为深色");

    public static readonly IReadOnlyList<Tool> Tools = new Tool[]
    {
        new("guide", "查阅方寸绘境的渲染能力和配置说明", new Option[]
        {
            new("topic", "features 渲染能力，format 场景格式与示例，edit 编辑操作，settings 外观参数及默认值", Required: true,
                Choices: new[] { "features", "format", "edit", "settings" }),
            new("filter", "仅用于 settings。按参数名筛选，忽略大小写，如 glow、font 或 highlightLabel"),
        }, (_, a) => new(ThemeGuide.Text(Text(a, "topic"), Maybe(a, "filter")))),
        new("list", "查询可用资源或本机草稿", new Option[]
        {
            new("scope", "默认 resources 列出本机已上架的场景主题和内置模型。仅在用户要求查找草稿时使用 drafts，会列出其他对话的草稿名", Choices: new[] { "resources", "drafts" }),
        }, (w, a) =>
        {
            if (Maybe(a, "scope") == "drafts") return new(JsonSerializer.Serialize(w.DraftNames(), ThemeWorkshop.Plain));
            static string Line(IReadOnlyList<string> all) => all.Count == 0 ? "无" : string.Join("、", all);
            return new($"已上架的主题：{Line(w.Library().Where(c => c.Listed).Select(c => c.Meta.Name).ToList())}\n3D 模型：{Line(SceneThemes.BundledModels())}");
        }),
        new("new", "创建草稿。默认使用空白浅色主题，也可从已有主题或草稿复制", new Option[]
        {
            new("theme", "新草稿名，最多 40 个字符，不能与已有草稿重名", Required: true),
            new("from", "“我的主题”中的场景主题名或卡片 ID。与 fromDraft 互斥"),
            new("fromDraft", "复制指定草稿的场景、外观参数和引用的模型。副本独立保存"),
        }, (w, a) =>
        {
            ThemeDraft d = w.Create(Text(a, "theme"), Maybe(a, "from"), Maybe(a, "fromDraft"));
            return new($"已新建“{d.Name}”。文件在 {d.Folder}\n{d.Scene.Text}");
        }),
        new("show", "查看草稿的场景配置、外观参数或图层顺序", new[] {
            Theme, new Option("view", "默认 scene 返回完整场景和非默认参数。layers 返回图层顺序和部件编号，供 edit 使用", Choices: new[] { "scene", "layers" })
        }, (w, a) =>
        {
            ThemeDraft d = w.Open(Text(a, "theme"));
            if (Maybe(a, "view") == "layers") return new(d.Scene.LayerView().ToJsonString(ThemeWorkshop.Plain));
            return new($"{d.Scene.Text}\n\n非默认外观参数（见 guide settings）：\n{ThemeGuide.Current(d.Settings)}");
        }),
        new("write", "替换草稿的完整场景。校验失败时返回错误，保留原场景", new[]
        {
            Theme, new Option("scene", "完整的场景 JSON，格式见 guide format", "object", Required: true),
        }, (w, a) =>
        {
            ThemeDraft d = w.Open(Text(a, "theme"));
            JsonNode scene = a["scene"] ?? throw new ThemeFailure("缺少 scene");
            w.Replace(d, scene.GetValueKind() == JsonValueKind.String ? scene.GetValue<string>() : scene.ToJsonString(ThemeWorkshop.Pretty));
            return new("已写入，引擎检查通过");
        }),
        new("edit", "按顺序批量编辑场景。任一步骤失败，整批操作均不生效", new[]
        {
            Theme, new Option("ops", "操作列表，见 guide edit。例：[{\"op\":\"material.number\",\"slot\":\"panel\",\"key\":\"thickness\",\"value\":6}]", "array", Required: true),
        }, (w, a) =>
        {
            ThemeDraft d = w.Open(Text(a, "theme"));
            if (a["ops"] is not JsonArray { Count: > 0 } ops) throw new ThemeFailure("ops 要是一个不为空的列表");
            w.Edit(d, ops.ToList());
            return new($"已做完 {ops.Count} 步");
        }),
        new("import", "导入本机图片、动图或 .glb 模型。图片转为像素贴图，最大 128 × 64 像素。模型可带底色、法线、粗糙度和金属度贴图", new[]
        {
            Theme, new Option("file", "文件的完整路径。png、gif、webp、bmp、jpg 或 glb", Required: true), new Option("name", "部件名，省略时用文件名"),
            new Option("part", "要替换的贴图索引，以字符串传入，从 0 开始。省略时新建贴图"), new Option("state", "指定要替换画面的状态名，须同时提供 part"),
            new Option("slot", "把 .glb 里的贴图铺到这块底板（如 panel），不新增模型"),
        }, (w, a) => new(w.Import(w.Open(Text(a, "theme")), Text(a, "file"), Maybe(a, "name"), Index(a, "part"), Maybe(a, "state"), Maybe(a, "slot")))),
        new("set", "调整字号、间距和文字样式。候选文字、序号、注释、AI 标记和翻页箭头可分别设置", new[]
        {
            Theme, new Option("values", "例：{\"fontSize\":18,\"highlightTextGlowSize\":4}。值为 null 即恢复默认。见 guide settings", "object", Required: true),
        }, (w, a) =>
        {
            ThemeDraft d = w.Open(Text(a, "theme"));
            if (a["values"] is not JsonObject { Count: > 0 } values) throw new ThemeFailure("values 要是一个不为空的对象");
            return new(string.Join("\n", w.Set(d, values).Notes.Prepend($"已改 {values.Count} 项")));
        }),
        new("preview", "渲染预览图。sheet 和 still 同时报告尺寸和文字对比度", new[]
        {
            Theme, new Option("view", "sheet 综合预览（默认，不含逐状态预览），still 静态对照，switch 换选过程（至少两个候选），idle 待机动画，states 各状态，detail 局部放大，event 事件预览（需指定 event）", Choices: ThemePreview.Views),
            new Option("event", "触发一次 appear 弹出、type 打字、select 换选或 page 翻页。指定后可省略 view，候选保持不变", Choices: ThemePreview.Events.Keys.ToArray()),
            WordList, Background, new Option("timesMs", "用于 idle、switch 和 event。指定 1 至 8 个递增的整数毫秒数，范围 0 至 10000，如 [0,85,240]", "array"),
        }, (w, a) =>
        {
            ThemeDraft d = w.Open(Text(a, "theme"));
            string? cue = Maybe(a, "event");
            string view = Maybe(a, "view") ?? (cue == null ? "sheet" : "event");
            var (image, notes) = new ThemePreview(d).Picture(view, Words(a), Color(a), Times(a, view), cue);
            byte[] png = PngWriter.Encode(image);
            string file = Output(d, (cue == null ? view : "event-" + cue) + ".png");
            File.WriteAllBytes(file, png);
            return new(string.Join("\n", notes.Prepend($"图在 {file}")), png);
        }),
        new("animate", "导出动画预览，每秒 50 帧，依次选中各候选。多个动画周期可能无法同步循环", new[]
        {
            Theme, new Option("format", "gif（默认）、apng（保留更多颜色）或 mp4（视频）", Choices: new[] { "gif", "apng", "mp4" }), WordList, Background,
        }, (w, a) =>
        {
            ThemeDraft d = w.Open(Text(a, "theme"));
            string file = Output(d, "animation" + (Maybe(a, "format") switch { "apng" => ".png", "mp4" => ".mp4", _ => ".gif" }));
            new ThemePreview(d).Animate(file, Words(a) ?? ThemePreview.ShowWords, Color(a));
            return new($"动图在 {file}");
        }),
        new("save", "用户确认后，将草稿保存到“我的主题”，不会自动启用。再次保存会更新原卡片。如果用户已修改、重命名或正在使用原卡片，则另存为新卡片", new[]
        {
            Theme, new Option("name", "卡片名，默认为草稿名"), new Option("author", "作者"),
        }, (w, a) =>
        {
            ThemeDraft d = w.Open(Text(a, "theme"));
            string name = (Maybe(a, "name") ?? d.Name).Trim();
            if (name.Length == 0) throw new ThemeFailure("卡片名不能为空");
            bool updated = w.Save(d, name, Maybe(a, "author") ?? "").Updated;
            return new($"{(updated ? "已更新“我的主题”里的卡片" : "已存进“我的主题”")}：{name}。切回 Suzu 设置的画廊就能看到");
        }),
        new("history", "查看草稿历史，撤销或重做最近 100 步修改。每次 write、edit、set 或 import 算一步。不会修改已保存的卡片", new[]
        {
            Theme, new Option("action", "list 查看历史（默认），undo 撤销，redo 重做。撤销后有新修改会清除重做记录", Choices: new[] { "list", "undo", "redo" }),
            new Option("steps", "撤销或重做的步数，1 至 100，默认为 1", "integer"),
        }, (w, a) =>
        {
            string action = Maybe(a, "action") ?? "list";
            int steps = 1;
            if (a.ContainsKey("steps") && (action == "list" || a["steps"] is not JsonValue v ||
                v.GetValueKind() != JsonValueKind.Number || !v.TryGetValue(out steps) || steps is < 1 or > 100))
                throw new ThemeFailure("steps 仅用于 undo 和 redo，范围为 1 至 100 的整数");
            return new(w.History(Text(a, "theme"), action, steps));
        }),
    };

    private static int[]? Times(JsonObject args, string view)
    {
        if (!args.ContainsKey("timesMs")) return null;
        if (view is not ("idle" or "switch" or "event")) throw new ThemeFailure("timesMs 仅用于 idle、switch 和 event");
        const string message = "timesMs 需要 1 至 8 个严格递增的整数，范围为 0 至 10000 毫秒";
        if (args["timesMs"] is not JsonArray { Count: >= 1 and <= 8 } input) throw new ThemeFailure(message);
        var values = new int[input.Count];
        for (int i = 0; i < values.Length; i++)
        {
            if (input[i] is not JsonValue v || v.GetValueKind() != JsonValueKind.Number || !v.TryGetValue(out values[i]) ||
                values[i] is < 0 or > 10000 || (i > 0 && values[i] <= values[i - 1])) throw new ThemeFailure(message);
        }
        return values;
    }

    private static string? Maybe(JsonObject a, string key) =>
        a[key] is not { } v ? null : v.GetValueKind() == JsonValueKind.String ? v.GetValue<string>() : throw new ThemeFailure($"{key} 要是文字");

    private static string Text(JsonObject a, string key) => Maybe(a, key) is { Length: > 0 } s ? s : throw new ThemeFailure($"缺少 {key}");

    /// <summary>命令行给的是文字，MCP 给的可能是数。</summary>
    private static int? Index(JsonObject a, string key) => a[key] switch
    {
        null => null,
        JsonValue v when v.TryGetValue(out string? s) && int.TryParse(s, NumberStyles.None, CultureInfo.InvariantCulture, out int n) => n,
        JsonValue v when v.GetValueKind() == JsonValueKind.Number && v.GetValue<double>() is var d && d >= 0 && d < int.MaxValue && d == Math.Floor(d) => (int)d,
        _ => throw new ThemeFailure($"{key} 要是一个整数"),
    };

    private static IReadOnlyList<string>? Words(JsonObject a)
    {
        if (a["words"] is not { } v) return null;
        List<string> words = (v as JsonArray)?.Where(w => w?.GetValueKind() == JsonValueKind.String).Select(w => w!.GetValue<string>()).Where(w => w.Length > 0).ToList() ?? new();
        if (words.Count is < 1 or > 9 || words.Any(w => new StringInfo(w).LengthInTextElements > 40)) throw new ThemeFailure("words 要 1 到 9 个，每个不超过 40 个字");
        return words;
    }

    private static (byte, byte, byte)? Color(JsonObject a)
    {
        if (Maybe(a, "background") is not { } s) return null;
        if (s.Length != 7 || s[0] != '#' || !int.TryParse(s.AsSpan(1), NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out int rgb))
            throw new ThemeFailure("background 要写成 #RRGGBB");
        return ((byte)(rgb >> 16), (byte)(rgb >> 8), (byte)rgb);
    }

    private static string Output(ThemeDraft d, string name) => Path.Combine(Directory.CreateDirectory(Path.Combine(d.Folder, "preview")).FullName, name);

    public static Reply Call(string name, JsonObject args, ThemeWorkshop shop)
    {
        Tool tool = Tools.FirstOrDefault(t => t.Name == name) ?? throw new ThemeFailure($"没有 {name} 这个命令");
        foreach (var (key, value) in args)
        {
            Option o = tool.Options.FirstOrDefault(o => o.Name == key) ??
                       throw new ThemeFailure($"{name} 没有 {key} 这个参数，可用：{string.Join("、", tool.Options.Select(o => o.Name))}");
            if (o.Choices != null && value != null && !(value.GetValueKind() == JsonValueKind.String && o.Choices.Contains(value.GetValue<string>())))
                throw new ThemeFailure($"{key} 只能是 {string.Join("、", o.Choices)}");
        }
        try
        {
            if (name is "write" or "edit" or "set" or "import" or "history")
            {
                string draft = Text(args, "theme");
                using var held = shop.LockDraft(draft);
                return name == "history" ? tool.Run(shop, args) : shop.Record(draft, name, args, () => tool.Run(shop, args));
            }
            return tool.Run(shop, args);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or AppearanceArchive.InvalidArchiveException or JsonException)
        {
            throw new ThemeFailure(ex.Message);
        }
    }

    // ---------------------------------------------------------------- 命令行

    /// <summary>
    /// SuzuSettings.exe theme &lt;命令&gt; [--参数 值]…。列表和对象写成 JSON，值以 @ 开头时从文件读，@- 从标准输入读。
    /// --data 换一个用户目录。
    /// </summary>
    public static int RunCli(IEnumerable<string> arguments, TextReader input, TextWriter output, TextWriter error)
    {
        List<string> words = arguments.ToList();
        string dir = ThemeWorkshop.DefaultUserDir;
        if (words.IndexOf("--data") is >= 0 and var at && at + 1 < words.Count)
        {
            dir = Path.GetFullPath(words[at + 1]);
            words.RemoveRange(at, 2);
        }
        var shop = new ThemeWorkshop(dir);
        try
        {
            if (words.Count == 0 || words[0] is "help" or "--help")
            {
                output.WriteLine(Usage);
                return 0;
            }
            if (words[0] == "mcp") return new ThemeMcp(shop).Run(input, output, relay: words.Contains("--relay"));
            Tool tool = Tools.FirstOrDefault(t => t.Name == words[0]) ?? throw new ThemeFailure($"没有 {words[0]} 这个命令\n\n{Usage}");
            var args = new JsonObject();
            for (int i = 1; i < words.Count; i += 2)
            {
                if (!words[i].StartsWith("--", StringComparison.Ordinal) || i + 1 == words.Count) throw new ThemeFailure($"参数要写成 --名称 值：{words[i]}");
                string key = words[i][2..], raw = words[i + 1];
                string text = raw == "@-" ? input.ReadToEnd() : raw.StartsWith('@') ? File.ReadAllText(raw[1..]) : raw;
                args[key] = tool.Options.FirstOrDefault(o => o.Name == key)?.Kind is null or "string" ? text : Parse(text) ?? throw new ThemeFailure($"--{key} 不是有效的 JSON");
            }
            output.WriteLine(Call(words[0], args, shop).Text);
            return 0;
        }
        catch (Exception ex) when (ex is ThemeFailure or IOException or UnauthorizedAccessException)
        {
            error.WriteLine(ex.Message);
            return 1;
        }
        finally
        {
            output.Flush();
            ThemeEngine.Release();
        }
    }

    private static JsonNode? Parse(string text)
    {
        try
        {
            return JsonNode.Parse(text);
        }
        catch (JsonException)
        {
            return null;
        }
    }

    public static string Usage => "方寸绘境主题工具。运行 guide --topic features 查看渲染能力\n\n" +
        string.Join("\n", Tools.Select(t => $"{t.Name}  {t.About}" + string.Concat(t.Options.Select(o => $"\n    --{o.Name}{(o.Required ? "" : "（可省略）")}  {o.About}")))) +
        "\nmcp  作为 MCP 服务运行，用标准输入输出通信\n\n列表和对象写成 JSON。值写成 @文件 时从文件读，@- 从标准输入读";
}
