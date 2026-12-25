using System.IO.Compression;
using System.Text;
using System.Text.Json.Nodes;
using SuzuSettings.Services;
using SuzuSettings.Services.ThemeKit;
using Windows.Graphics.Imaging;
using Xunit;

namespace SuzuSettings.Tests;

/// <summary>主题工具，走 MCP 的入口，和 AI 用的是同一条路。与 Mac 的 ThemeKitSelfCheck.swift 对应。</summary>
public sealed class ThemeKitTests : IDisposable
{
    private readonly string _dir = Path.Combine(Path.GetTempPath(), "suzu-theme-kit-" + Guid.NewGuid().ToString("N"));
    private readonly ThemeWorkshop _shop;
    private readonly ThemeMcp _mcp;

    public ThemeKitTests() => _mcp = new(_shop = new(_dir));

    public void Dispose()
    {
        ThemeEngine.Release();
        if (Directory.Exists(_dir)) Directory.Delete(_dir, true);
    }

    private JsonObject Ask(string method, JsonObject args)
    {
        JsonObject reply = _mcp.Reply(new JsonObject { ["jsonrpc"] = "2.0", ["id"] = 7, ["method"] = method, ["params"] = args }.ToJsonString())!;
        Assert.Equal(7, reply["id"]!.GetValue<int>());
        return (JsonObject)reply["result"]!;
    }

    private (string Text, bool Failed, byte[]? Image) Call(string name, string args)
    {
        JsonObject r = Ask("tools/call", new() { ["name"] = name, ["arguments"] = JsonNode.Parse(args) });
        var parts = (JsonArray)r["content"]!;
        return (parts[0]!["text"]!.GetValue<string>(), r["isError"]?.GetValue<bool>() == true,
            parts.Count > 1 ? Convert.FromBase64String(parts[1]!["data"]!.GetValue<string>()) : null);
    }

    private string Ok(string name, string args)
    {
        var (text, failed, _) = Call(name, args);
        Assert.False(failed, text);
        return text;
    }

    private string Refused(string name, string args)
    {
        var (text, failed, _) = Call(name, args);
        Assert.True(failed, text);
        return text;
    }

    private const string Thick = """{"theme":"自检","ops":[{"op":"material.number","slot":"panel","key":"thickness","value":6}]}""";

    [Fact]
    public void Tools_are_listed_but_refuse_to_work_until_the_switch_is_on()
    {
        Assert.Equal("2025-03-26", Ask("initialize", new() { ["protocolVersion"] = "2025-03-26" })["protocolVersion"]!.GetValue<string>());
        Assert.Null(_mcp.Reply("""{"jsonrpc":"2.0","method":"notifications/initialized"}"""));
        Assert.Equal(-32700, _mcp.Reply("{")!["error"]!["code"]!.GetValue<int>());
        Assert.Equal(-32700, _mcp.Reply("""{"id":1,"id":2,"method":"ping"}""")!["error"]!["code"]!.GetValue<int>());
        Assert.Equal(-32601, _mcp.Reply("""{"id":"a","method":"x"}""")!["error"]!["code"]!.GetValue<int>());
        var tools = (JsonArray)Ask("tools/list", new())["tools"]!;
        Assert.Equal(new[] { "guide", "list", "new", "show", "write", "edit", "set", "preview", "animate", "save" }, tools.Select(t => t!["name"]!.GetValue<string>()));

        Assert.Contains("启用 MCP 服务", Refused("new", """{"theme":"不该有"}"""));
        Assert.False(Directory.Exists(_dir));
        ThemeAccess.Allow(true, _dir);
        Ok("list", "{}");
        ThemeAccess.Allow(false, _dir);
        Refused("list", "{}");
        File.WriteAllText(Path.Combine(_dir, "theme_mcp.json"), "{\"enabled\":1}");
        Refused("list", "{}");
    }

    [Fact]
    public void The_relay_gets_exactly_one_line_back_for_every_line()
    {
        var output = new StringWriter();
        string lines = "{\"id\":1,\"method\":\"ping\"}\n{\"method\":\"notifications/initialized\"}\n{\n{\"id\":2,\"method\":\"ping\"}";
        _mcp.Run(new StringReader(lines), output, relay: true);
        string[] got = output.ToString().Split('\n');
        Assert.Equal(5, got.Length);
        Assert.Equal("", got[1]);
        Assert.Contains("\"id\":2", got[3]);
        output = new StringWriter();
        _mcp.Run(new StringReader(lines), output, relay: false);
        Assert.Equal(4, output.ToString().Split('\n').Length);
    }

    [Fact]
    public void Guides_come_from_the_shared_documents()
    {
        ThemeAccess.Allow(true, _dir);
        foreach (string topic in new[] { "features", "format", "edit", "settings" }) Assert.True(Ok("guide", $"{{\"topic\":\"{topic}\"}}").Length > 400, topic);
        Assert.DoesNotContain("## 安装位置", Ok("guide", """{"topic":"format"}"""));
        Assert.StartsWith("### 操作", Ok("guide", """{"topic":"edit"}"""));
        string settings = Ok("guide", """{"topic":"settings"}""");
        Assert.Contains("fontSize：12 到 24，默认 16", settings);
        Assert.Contains("不设时跟随 textGlowColorHex，none 为关闭", settings);
        Assert.DoesNotContain("panelBackgroundHex", settings);
        Refused("guide", """{"topic":"x"}""");
        Refused("guide", """{"topic":"format","more":1}""");
    }

    [Fact]
    public void A_theme_is_edited_step_by_step_or_not_at_all()
    {
        ThemeAccess.Allow(true, _dir);
        Ok("new", """{"theme":"自检"}""");
        Refused("new", """{"theme":"自检"}""");
        foreach (string bad in new[] { "../外面", ".隐藏", "a/b", " ", "a\\b", "CON:", "尾.", "" }) Refused("new", new JsonObject { ["theme"] = bad }.ToJsonString());
        string before = Ok("show", """{"theme":"自检"}""");
        Assert.Contains("第 2 步", Refused("edit", Thick.Replace("}]}", "},{\"op\":\"nothing\"}]}")));
        Assert.Equal(before, Ok("show", """{"theme":"自检"}"""));
        Ok("edit", Thick);
        Assert.Equal(6, _shop.Open("自检").Scene.Text is var t ? Thickness(t) : 0);
        Assert.Contains("glare", Refused("write", """{"theme":"自检","scene":{"version":1,"name":"x","glare":9}}"""));
        Refused("write", """{"theme":"自检","scene":"不是 JSON"}""");
        Assert.Equal(6, Thickness(_shop.Open("自检").Scene.Text));

        Assert.Contains("24", Ok("set", """{"theme":"自检","values":{"fontSize":99,"highlightTextGlowColorHex":"#FF8800","labelGlowColorHex":"none"}}"""));
        Ok("set", """{"theme":"自检","values":{"highlightLabelColorHex":"#112233","highlightLabelGlowStrength":0,"pagerGlowColorHex":"#FFAA00","boldHighlight":true}}""");
        string shown = Ok("show", """{"theme":"自检"}""");
        foreach (string part in new[] { "fontSize：24", "highlightTextGlowColorHex：\"#FF8800\"", "labelGlowColorHex：\"none\"", "highlightLabelColorHex", "highlightLabelGlowStrength：0", "pagerGlowColorHex", "boldHighlight：true" })
            Assert.Contains(part, shown);
        Ok("set", """{"theme":"自检","values":{"fontSize":null}}""");
        Assert.DoesNotContain("fontSize：", Ok("show", """{"theme":"自检"}"""));
        foreach (string bad in new[] { "\"sceneTheme\":\"x\"", "\"fontSize\":\"大\"", "\"textColorHex\":\"红\"", "\"boldHighlight\":3" })
            Refused("set", $"{{\"theme\":\"自检\",\"values\":{{{bad}}}}}");
        Assert.DoesNotContain("自检", Ok("list", "{}"));   // 草稿不列给别的对话
    }

    private static double Thickness(string scene) => JsonNode.Parse(scene)!["materials"]!.AsObject().Max(m => m.Value!["thickness"]?.GetValue<double>() ?? 0);

    /// <summary>先改文字颜色、再写底板颜色，两种都要生效。</summary>
    [Fact]
    public void A_panel_color_written_after_a_text_color_still_counts()
    {
        ThemeAccess.Allow(true, _dir);
        Ok("new", """{"theme":"自检"}""");
        Ok("set", """{"theme":"自检","values":{"textColorHex":"#C0D0E0"}}""");
        Ok("edit", """{"theme":"自检","ops":[{"op":"material.color","slot":"panel","color":"#101418"}]}""");
        var colors = _shop.Open("自检").Settings.Colors;
        Assert.StartsWith("#101418", colors.PanelBackground);
        Assert.Equal("#C0D0E0", colors.Text);
        Assert.Equal("#1D4ED8", colors.HighlightText);
        ThemeFrame f = ThemeEngine.Draw(_shop.Open("自检").Settings, _shop.Open("自检").Scene, _shop.Open("自检").Folder, 192, new[] { "一", "二" }, 0, "", 8, true);
        int at = ((f.Y + 3 + f.PanelHeight / 2) * f.Width + f.X + f.PanelWidth - 4) * 4;
        Assert.InRange(f.Pixels[at + 2], 0x08, 0x20);   // 画出来的底板确实是深色
    }

    [Fact]
    public async Task Previews_are_readable_and_repeatable()
    {
        ThemeAccess.Allow(true, _dir);
        Ok("new", """{"theme":"自检"}""");
        Ok("edit", """{"theme":"自检","ops":[{"op":"select.style","style":"slide"},{"op":"part.add","kind":3},{"op":"part.set","part":[3,0],"key":"speed","value":90}]}""");
        var (text, failed, png) = Call("preview", """{"theme":"自检"}""");
        Assert.False(failed, text);
        Assert.Contains("对比度", text);
        Assert.Contains("一帧平均", text);
        Assert.DoesNotContain("看不清", text);
        Assert.Equal(png, Call("preview", """{"theme":"自检"}""").Image);
        BitmapDecoder image = await Decode(png!);
        Assert.InRange((int)image.PixelWidth, 600, 2000);
        Assert.True(image.PixelHeight > 600);
        // 设了 SUZU_KEEP_PREVIEW 就留一份出来看
        if (Environment.GetEnvironmentVariable("SUZU_KEEP_PREVIEW") is { Length: > 0 } keep) File.WriteAllBytes(Path.Combine(keep, "sheet.png"), png!);

        // 换选要有过程，不能一步到位
        ThemeDraft d = _shop.Open("自检");
        byte[] At(int selected, double time, bool restart) => ThemeEngine.Draw(d.Settings, d.Scene, d.Folder, 192, ThemePreview.Words, selected, "", time, restart).Pixels;
        At(0, 8, true);
        byte[] moving = At(2, 8.04, false), arrived = At(2, 8.04, true);
        Assert.NotEqual(arrived, moving);
        ThemeEngine.Release();

        // 白字放在白底板上要能量出来
        Ok("set", """{"theme":"自检","values":{"textColorHex":"#F4F4F6"}}""");
        Assert.Contains("看不清", Ok("preview", """{"theme":"自检","view":"still"}"""));
        Refused("preview", """{"theme":"自检","view":"switch","words":["一"]}""");
        Refused("preview", """{"theme":"自检","background":"red"}""");
    }

    [Theory]
    [InlineData("gif", "animation.gif")]
    [InlineData("apng", "animation.png")]
    public async Task Animations_can_be_opened_and_have_every_frame(string format, string file)
    {
        ThemeAccess.Allow(true, _dir);
        Ok("new", """{"theme":"自检"}""");
        Ok("animate", $$"""{"theme":"自检","format":"{{format}}","words":["一","二"]}""");
        byte[] bytes = File.ReadAllBytes(Path.Combine(_dir, "theme-drafts", "自检", "preview", file));
        BitmapDecoder image = await Decode(bytes);
        if (format == "gif") Assert.Equal(80u, image.FrameCount);
        else Assert.Equal(80, Count(bytes, "fcTL"));
        BitmapFrame first = await image.GetFrameAsync(0), last = await image.GetFrameAsync(image.FrameCount - 1);
        byte[] a = (await first.GetPixelDataAsync(BitmapPixelFormat.Bgra8, BitmapAlphaMode.Ignore, new(), ExifOrientationMode.IgnoreExifOrientation, ColorManagementMode.DoNotColorManage)).DetachPixelData();
        byte[] b = (await last.GetPixelDataAsync(BitmapPixelFormat.Bgra8, BitmapAlphaMode.Ignore, new(), ExifOrientationMode.IgnoreExifOrientation, ColorManagementMode.DoNotColorManage)).DetachPixelData();
        Assert.True(a[2] is > 10 and < 40, "左上角是深色窗口");
        if (format == "gif") Assert.NotEqual(a, b);

        static int Count(byte[] all, string word)
        {
            byte[] w = Encoding.ASCII.GetBytes(word);
            int n = 0;
            for (int i = 0; (i = all.AsSpan(i).IndexOf(w) is var at && at >= 0 ? i + at : -1) >= 0; i += 4) ++n;
            return n;
        }
    }

    private static async Task<BitmapDecoder> Decode(byte[] bytes) => await BitmapDecoder.CreateAsync(new MemoryStream(bytes).AsRandomAccessStream());

    [Fact]
    public void Saving_again_updates_the_same_card_unless_the_user_changed_it()
    {
        ThemeAccess.Allow(true, _dir);
        Ok("new", """{"theme":"自检"}""");
        Ok("edit", Thick);
        Ok("save", """{"theme":"自检","name":"成品"}""");
        Ok("save", """{"theme":"自检"}""");
        Assert.Equal(new[] { "成品", "自检" }.Order(), _shop.Library().Select(c => c.Meta.Name).Order());
        Assert.False(File.Exists(Path.Combine(_dir, "suzu_appearance.json")));       // 不换用户的外观
        Assert.False(File.Exists(Path.Combine(_dir, "gallery", "custom-order.json")));
        Ok("edit", Thick.Replace("6}", "7}"));
        Assert.Contains("已更新", Ok("save", """{"theme":"自检"}"""));
        Assert.Equal(2, _shop.Library().Count);
        Ok("new", """{"theme":"看更新","from":"自检"}""");
        Assert.Equal(7, Thickness(_shop.Open("看更新").Scene.Text));
        Ok("new", """{"theme":"照着改","from":"成品"}""");
        Assert.Equal(6, Thickness(_shop.Open("照着改").Scene.Text));

        // 画廊读得出来，能套用
        var library = new ThemeLibrary(_dir);
        GalleryThemeItem item = library.Items.Single(i => i.Meta.Name == "自检");
        Assert.NotNull(AppearanceArchive.ReadFolder(item.Folder).Scene);
        Assert.DoesNotContain("自检", Ok("list", "{}"));

        // 用户改过、改了名、正在用的都不能盖掉
        GalleryThemeMeta meta = item.Meta.Clone();
        meta.PackageDigest = new string('0', 64);
        meta.Write(item.Folder);
        Assert.DoesNotContain("已更新", Ok("save", """{"theme":"自检"}"""));
        Assert.Equal(3, _shop.Library().Count);
        library.Refresh();
        library.Rename(library.Items.First(i => i.Meta.Name == "自检" && i.Id != item.Id), "我的");
        Assert.DoesNotContain("已更新", Ok("save", """{"theme":"自检"}"""));
        string saved = JsonNode.Parse(File.ReadAllText(Path.Combine(_dir, "theme-drafts", "自检", "saved.json")))!["id"]!.GetValue<string>();
        library.ActiveThemeId = saved;
        Assert.DoesNotContain("已更新", Ok("save", """{"theme":"自检"}"""));
        Assert.Equal(5, _shop.Library().Count);
    }

    [Fact]
    public void The_command_line_does_not_need_the_switch()
    {
        var (output, error) = (new StringWriter(), new StringWriter());
        int Run(string input, params string[] args) => ThemeCommand.RunCli(args.Append("--data").Append(_dir), new StringReader(input), output, error);
        Assert.Equal(0, Run("", "new", "--theme", "命令行"));
        Assert.Equal(0, Run("""[{"op":"material.number","slot":"panel","key":"thickness","value":6}]""", "edit", "--theme", "命令行", "--ops", "@-"));
        Assert.Contains("已做完 1 步", output.ToString());
        Assert.Equal(1, Run("", "edit", "--theme", "命令行", "--ops", "["));
        Assert.Contains("不是有效的 JSON", error.ToString());
        Assert.False(File.Exists(Path.Combine(_dir, "theme_mcp.json")));
    }

    // ---------------------------------------------------------------- 接入别的应用，都在临时目录里

    private const string Program = @"C:\某人\Input Methods\it's\SuzuMcp.exe";

    [Fact]
    public void Antigravity_keeps_everything_that_is_not_ours()
    {
        var c = new AIConnect(Program, _dir, null);
        string file = c.AntigravityFile, backup = file + ".suzu-backup";
        Assert.Equal(AIConnectState.Absent, c.AntigravityState());
        c.SetAntigravity(false);
        Assert.False(File.Exists(file));
        Directory.CreateDirectory(Path.GetDirectoryName(file)!);
        File.WriteAllText(file, "");                                  // Antigravity 自己建的空文件
        c.SetAntigravity(true);
        Assert.Equal(AIConnectState.Added, c.AntigravityState());
        string old = "{\n  \"theme\": 1.50,\n  \"mcpServers\": {\n    \"mine\": {\n      \"serverUrl\": \"http://x/\"\n    }\n  }\n}\n";
        File.WriteAllText(file, old);
        c.SetAntigravity(true);
        c.SetAntigravity(true);
        Assert.Equal(old, File.ReadAllText(backup));
        Assert.Equal(2, ((JsonObject)JsonNode.Parse(File.ReadAllText(file))!["mcpServers"]!).Count);
        Assert.Equal(AIConnectState.Outdated, new AIConnect(@"D:\别处\SuzuMcp.exe", _dir, null).AntigravityState());
        c.SetAntigravity(false);
        Assert.Equal(old, File.ReadAllText(file).ReplaceLineEndings("\n"));
        foreach (string odd in new[] { "{ // 注释\n}", "{\"mcpServers\":[]}", "[]", "{\"a\":1,\"a\":2}" })
        {
            File.WriteAllText(file, odd);
            Assert.Throws<ThemeFailure>(() => c.SetAntigravity(true));
            Assert.Equal(odd, File.ReadAllText(file));
        }
    }

    [Fact]
    public void Links_and_the_claude_package_carry_the_program()
    {
        var c = new AIConnect(Program, _dir, null);
        string config = Uri.UnescapeDataString(c.Link(AIClient.Cursor)!.Split("config=")[1]);
        Assert.Equal(Program, JsonNode.Parse(Convert.FromBase64String(config))!["command"]!.GetValue<string>());
        JsonNode code = JsonNode.Parse(Uri.UnescapeDataString(c.Link(AIClient.VSCode)!.Split("install?")[1]))!;
        Assert.Equal((AIConnect.ServerName, Program), (code["name"]!.GetValue<string>(), code["command"]!.GetValue<string>()));
        Assert.Contains($"-- \"{Program}\"", c.ClaudeCodeCommand);

        using ZipArchive zip = ZipFile.OpenRead(c.ClaudePackage(_dir, "3.3.0", new byte[] { 1 }));
        using var reader = new StreamReader(zip.GetEntry("manifest.json")!.Open());
        JsonNode manifest = JsonNode.Parse(reader.ReadToEnd())!;
        Assert.Equal("方寸绘境", manifest["display_name"]!.GetValue<string>());
        Assert.Equal(Program, manifest["server"]!["mcp_config"]!["command"]!.GetValue<string>());
        Assert.Equal(10, manifest["tools"]!.AsArray().Count);
        Assert.NotNull(zip.GetEntry(manifest["server"]!["entry_point"]!.GetValue<string>()));
    }

    /// <summary>用真的 Codex 命令行，写进临时目录；没装就跳过。</summary>
    [Fact]
    public void Codex_adds_one_entry_and_removes_it()
    {
        if (AIApp.Installed().FirstOrDefault(a => a.Client == AIClient.Codex)?.Tool is not { } tool) return;
        var c = new AIConnect(Program, _dir, tool);
        string toml = Path.Combine(_dir, ".codex", "config.toml"), mine = "# 我的\nmodel = \"x\"\n";
        Assert.Equal(AIConnectState.Absent, c.CodexState());
        Directory.CreateDirectory(Path.GetDirectoryName(toml)!);
        File.WriteAllText(toml, mine);
        new AIConnect(@"D:\旧的\SuzuMcp.exe", _dir, tool).SetCodex(true);
        Assert.Equal(AIConnectState.Outdated, c.CodexState());
        for (int i = 0; i < 2; ++i) c.SetCodex(true);
        Assert.Equal(AIConnectState.Added, c.CodexState());
        string text = File.ReadAllText(toml);
        Assert.StartsWith(mine, text);
        Assert.Equal(2, text.Split(AIConnect.ServerName).Length);
        c.SetCodex(false);
        Assert.Equal(AIConnectState.Absent, c.CodexState());
        Assert.StartsWith(mine, File.ReadAllText(toml));
        Assert.True(File.Exists(toml + ".suzu-backup"));
    }
}
