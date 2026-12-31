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

    private static readonly Option Theme = new("theme", "主题名", Required: true);
    private static readonly Option WordList = new("words", "示例候选，省略时用自带的一组", "array");
    private static readonly Option Background = new("background", "窗口颜色，#RRGGBB，省略时为深色");

    public static readonly IReadOnlyList<Tool> Tools = new Tool[]
    {
        new("guide", "读说明：有哪些东西能用，场景文件怎么写", new Option[]
        {
            new("topic", "features 有哪些东西、各有什么用，format 场景文件的全部字段和范围，edit 单步操作，settings 字号间距和文字发光", Required: true,
                Choices: new[] { "features", "format", "edit", "settings" }),
        }, (_, a) => new(ThemeGuide.Text(Text(a, "topic")))),
        new("list", "列出已上架的主题和能用的 3D 模型", Array.Empty<Option>(), (w, _) =>
        {
            static string Line(IReadOnlyList<string> all) => all.Count == 0 ? "无" : string.Join("、", all);
            return new($"已上架的主题：{Line(w.Library().Where(c => c.Listed).Select(c => c.Meta.Name).ToList())}\n3D 模型：{Line(SceneThemes.BundledModels())}");
        }),
        new("new", "新建主题。不给 from 时从一份空白的浅色候选框开始", new Option[]
        {
            new("theme", "起个名字", Required: true), new("from", "照着哪个主题改。已上架的见 list，用户自己的主题知道名字也能用"),
        }, (w, a) =>
        {
            ThemeDraft d = w.Create(Text(a, "theme"), Maybe(a, "from"));
            return new($"已新建“{d.Name}”。文件在 {d.Folder}\n{d.Scene.Text}");
        }),
        new("show", "看主题现在的场景文件和改过的参数", new[] { Theme }, (w, a) =>
        {
            ThemeDraft d = w.Open(Text(a, "theme"));
            return new($"{d.Scene.Text}\n\n不在场景里的参数（guide settings 有说明）：\n{ThemeGuide.Current(d.Settings)}");
        }),
        new("write", "整份换掉场景文件。有错时说明在哪一项，不会写坏原来的", new[]
        {
            Theme, new Option("scene", "完整的场景 JSON，格式见 guide format", "object", Required: true),
        }, (w, a) =>
        {
            ThemeDraft d = w.Open(Text(a, "theme"));
            JsonNode scene = a["scene"] ?? throw new ThemeFailure("缺少 scene");
            w.Replace(d, scene.GetValueKind() == JsonValueKind.String ? scene.GetValue<string>() : scene.ToJsonString(ThemeWorkshop.Pretty));
            return new("已写入，引擎检查通过");
        }),
        new("edit", "做一批单步操作，和用户在绘境里点控件相同。有一步做不了就都不改", new[]
        {
            Theme, new Option("ops", "操作列表，见 guide edit。例：[{\"op\":\"material.number\",\"slot\":\"panel\",\"key\":\"thickness\",\"value\":6}]", "array", Required: true),
        }, (w, a) =>
        {
            ThemeDraft d = w.Open(Text(a, "theme"));
            if (a["ops"] is not JsonArray { Count: > 0 } ops) throw new ThemeFailure("ops 要是一个不为空的列表");
            w.Edit(d, ops.ToList());
            return new($"已做完 {ops.Count} 步");
        }),
        new("import", "把本机的图片、动图或 .glb 模型放进主题。图片会换成像素贴图，超过 128×64 时缩小", new[]
        {
            Theme, new Option("file", "文件的完整路径。png、gif、webp、bmp、jpg 或 glb", Required: true), new Option("name", "部件名，省略时用文件名"),
            new Option("part", "换掉已有贴图的画面时，写它的序号，从 0 数。省略时新建"), new Option("state", "只给这个贴图的某个状态换画面，写状态名，要和 part 一起给"),
        }, (w, a) => new(w.Import(w.Open(Text(a, "theme")), Text(a, "file"), Maybe(a, "name"), Index(a, "part"), Maybe(a, "state")))),
        new("set", "改不在场景里的参数，如字号、间距，以及候选文字、序号、注释、AI 标记、箭头各自的颜色、字体、发光和偏移", new[]
        {
            Theme, new Option("values", "例：{\"fontSize\":18,\"highlightTextGlowSize\":4}。值为 null 即恢复默认。见 guide settings", "object", Required: true),
        }, (w, a) =>
        {
            ThemeDraft d = w.Open(Text(a, "theme"));
            if (a["values"] is not JsonObject { Count: > 0 } values) throw new ThemeFailure("values 要是一个不为空的对象");
            return new(string.Join("\n", w.Set(d, values).Notes.Prepend($"已改 {values.Count} 项")));
        }),
        new("preview", "画出来看，附带尺寸和文字对比度", new[]
        {
            Theme, new Option("view", "sheet 全部（默认），still 静止，switch 换选过程，idle 不操作时的动画，states 状态机的每个状态，detail 放大看细节", Choices: ThemePreview.Views),
            WordList, Background,
        }, (w, a) =>
        {
            ThemeDraft d = w.Open(Text(a, "theme"));
            string view = Maybe(a, "view") ?? "sheet";
            var (image, notes) = new ThemePreview(d).Picture(view, Words(a), Color(a));
            byte[] png = PngWriter.Encode(image);
            string file = Output(d, view + ".png");
            File.WriteAllBytes(file, png);
            return new(string.Join("\n", notes.Prepend($"图在 {file}")), png);
        }),
        new("animate", "导出动图给人看：候选轮流选中，每秒 50 帧", new[]
        {
            Theme, new Option("format", "gif（默认）到处能看，apng 颜色更准、文件更大，mp4 是视频", Choices: new[] { "gif", "apng", "mp4" }), WordList, Background,
        }, (w, a) =>
        {
            ThemeDraft d = w.Open(Text(a, "theme"));
            string file = Output(d, "animation" + (Maybe(a, "format") switch { "apng" => ".png", "mp4" => ".mp4", _ => ".gif" }));
            new ThemePreview(d).Animate(file, Words(a) ?? ThemePreview.ShowWords, Color(a));
            return new($"动图在 {file}");
        }),
        new("save", "存进“我的主题”。同一个主题再存时更新上次那张卡片。用户改过、改了名或正在用的卡片不动，另存一张。不替用户换上。用户满意后再存", new[]
        {
            Theme, new Option("name", "卡片名，省略时用主题名"), new Option("author", "作者"),
        }, (w, a) =>
        {
            ThemeDraft d = w.Open(Text(a, "theme"));
            string name = (Maybe(a, "name") ?? d.Name).Trim();
            if (name.Length == 0) throw new ThemeFailure("卡片名不能为空");
            bool updated = w.Save(d, name, Maybe(a, "author") ?? "").Updated;
            return new($"{(updated ? "已更新“我的主题”里的卡片" : "已存进“我的主题”")}：{name}。切回 Suzu 设置的画廊就能看到");
        }),
    };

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

    public static string Usage => "给 AI 和脚本用的主题工具。说明见 guide --topic features\n\n" +
        string.Join("\n", Tools.Select(t => $"{t.Name}  {t.About}" + string.Concat(t.Options.Select(o => $"\n    --{o.Name}{(o.Required ? "" : "（可省略）")}  {o.About}")))) +
        "\nmcp  作为 MCP 服务运行，用标准输入输出通信\n\n列表和对象写成 JSON。值写成 @文件 时从文件读，@- 从标准输入读";
}
